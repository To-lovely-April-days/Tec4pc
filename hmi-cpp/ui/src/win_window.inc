// Windows 上的窗口：自己开一个普通的 Win32 窗口，把 LVGL 画好的画面**一个像素对一个像素**贴上去。只在 Windows 上编。
//
// 一开始用的是 LVGL 自带的 Windows 驱动，用户 2026-11-24 上机一看「发虚、很卡」。原因有三个，都出在那个驱动上：
//   1. 它把窗口当成可以随便拉大小的，LVGL 的分辨率跟着窗口客户区走，不是我们设计的 1280×720；
//   2. 它每刷一次都把整幅画面用「高质量缩放」贴一遍，不管实际只变了几个字——又慢又糊；
//   3. 程序没告诉系统「我自己管高分屏」，系统缩放 125 % / 150 % 时 Windows 会把整个窗口当图片再放大一次，更糊。
// 所以换成这里的做法：告诉系统不要替我们放大；窗口客户区正好 1280×720（不能拉大小）；只把变了的那一小块原样贴上去。
//
// 放大（--zoom 或全屏时屏幕比 1280×720 大）：整数倍（200 %）用「一个点变四个点」，边缘是清楚的；
// 不是整数倍（比如 150 %）只能插值，会软一些——屏幕分辨率高的机器要清楚，应该用按 2 倍画的那一版界面。

#include <windowsx.h>

namespace win {

static HWND hwnd = nullptr;
static HCURSOR arrow_cur = nullptr;
static HDC mem = nullptr;                 // 内存里的那张画布（LVGL 往它上面写，窗口从它上面拷）
static uint32_t* bits = nullptr;
static HDC big = nullptr;                 // 放大以后的那张（只有不是整数倍放大时才有，见 blit）
static uint32_t* big_bits = nullptr;
static ScaleBlit scaler;
static int zoom = 100, ox = 0, oy = 0;    // 放大百分比；全屏时画面居中，左边和上边空出多少
static bool closed = false;
static ULONGLONG last_input_ms = 0;       // 最近一次收到鼠标 / 触摸的时刻，免得人正动鼠标时后台去画预热页卡住窗口

static void blit(HDC dc, int x1, int y1, int x2, int y2) {
    if (zoom == 100) { BitBlt(dc, ox + x1, oy + y1, x2 - x1 + 1, y2 - y1 + 1, mem, x1, y1, SRCCOPY); return; }
    // 整数倍（200 % 之类）：一个点变成整整齐齐的几个像素，系统直接拉就是准的
    if (zoom % 100 == 0) {
        const int k = zoom / 100;
        SetStretchBltMode(dc, COLORONCOLOR);
        StretchBlt(dc, ox + x1 * k, oy + y1 * k, (x2 - x1 + 1) * k, (y2 - y1 + 1) * k, mem, x1, y1, x2 - x1 + 1, y2 - y1 + 1, SRCCOPY);
        return;
    }
    // 不是整数倍（1280×720 铺到 1920×1080 是 150 %）：自己算好放大以后的那一块，再原样贴上去。
    // 原来是让系统「柔和放大」（HALFTONE）每次变了的那一小块，同一处画面每次贴出来差一点，
    // 开着弹窗时两边压暗的地方又抖又忽明忽暗（现场 2026-12-02、12-03）。为什么、怎么算的见 scale_blit.hpp
    if (!big) return;
    int dx1, dy1, dx2, dy2;
    scaler.run(bits, big_bits, x1, y1, x2, y2, dx1, dy1, dx2, dy2);
    BitBlt(dc, ox + dx1, oy + dy1, dx2 - dx1 + 1, dy2 - dy1 + 1, big, dx1, dy1, SRCCOPY);
}

// LVGL 画完一块就叫它：把这一块贴到窗口上
static void present(int x1, int y1, int x2, int y2) {
    if (!hwnd) return;
    if (HDC dc = GetDC(hwnd)) { blit(dc, x1, y1, x2, y2); ReleaseDC(hwnd, dc); }
}

// 鼠标 / 手指的位置（屏幕坐标）换成界面上的坐标，记给 LVGL 去读
static void pointer(LPARAM lp, bool screen_coords, int down) {
    last_input_ms = GetTickCount64();
    POINT p{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
    if (screen_coords) ScreenToClient(hwnd, &p);
    g_finger.x = (p.x - ox) * 100 / zoom;
    g_finger.y = (p.y - oy) * 100 / zoom;
    if (down >= 0) finger_down(down != 0);      // 按下要留记号：快点一下别在 LVGL 来读之前就没了（见 main.cpp 的 g_finger.unseen）
}

// 一根手指的消息：换算成界面坐标，交给 touch_set 记着（那一半在 main.cpp 里，开发机上也编得到）
static void contact(WPARAM wp, LPARAM lp, bool down) {
    last_input_ms = GetTickCount64();
    POINT p{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
    ScreenToClient(hwnd, &p);
    touch_set(static_cast<int>(GET_POINTERID_WPARAM(wp)), (p.x - ox) * 100 / zoom, (p.y - oy) * 100 / zoom, down);
}

static LRESULT CALLBACK proc(HWND h, UINT m, WPARAM wp, LPARAM lp) {
    switch (m) {
    case WM_ERASEBKGND: return 1;                 // 不让系统先刷一遍底色：会闪
    case WM_SETCURSOR:
        if (LOWORD(lp) == HTCLIENT && arrow_cur) { SetCursor(arrow_cur); return TRUE; }
        break;
    case WM_PAINT: {
        PAINTSTRUCT ps; HDC dc = BeginPaint(h, &ps);
        // 全屏时画面四周空出来的黑边：只涂边，不碰中间的画面。
        // 原来是先把整块涂黑再贴画面，系统每叫重画一次，整屏就先黑一下
        if (ox > 0 || oy > 0) {
            RECT c; GetClientRect(h, &c);
            const int iw = W * zoom / 100, ih = H * zoom / 100;
            const HBRUSH black = static_cast<HBRUSH>(GetStockObject(BLACK_BRUSH));
            const RECT bars[4] = {{0, 0, c.right, oy}, {0, oy + ih, c.right, c.bottom}, {0, oy, ox, oy + ih}, {ox + iw, oy, c.right, oy + ih}};
            for (const RECT& b : bars) if (b.right > b.left && b.bottom > b.top) FillRect(dc, &b, black);
        }
        if (mem) blit(dc, 0, 0, W - 1, H - 1);
        EndPaint(h, &ps);
        return 0;
    }
    // 真触摸屏（和手写笔）走 WM_POINTER*，系统原生就会发。千万别开 EnableMouseInPointer：
    // 那会把鼠标也塞进「指针」这条同步队列里，画面一忙系统就跟着卡住光标——鼠标移进窗口偶尔
    // 消失、按不动，过几秒才回来（用户 2026-11-25 看到的）。不开它，鼠标进不了这几条消息，
    // 所以这里也不用再挑一遍是不是鼠标
    // 每根手指单独记（WM_POINTER 每根都带自己的 id）：LVGL 还是只认第一根，第二根留给两指手势
    case WM_POINTERDOWN:   contact(wp, lp, true); return 0;
    case WM_POINTERUP:     contact(wp, lp, false); return 0;
    case WM_POINTERUPDATE: contact(wp, lp, IS_POINTER_INCONTACT_WPARAM(wp) != 0); return 0;
    case WM_POINTERCAPTURECHANGED: g_touch_n = 0; g_finger.down = false; g_finger.unseen = false; return 0;   // 这一下被系统收走了，不算点按
    // 鼠标和触控板走标准鼠标消息：内核异步移动光标，绝不会冻住，光标形状也由 WM_SETCURSOR 正常维护
    case WM_LBUTTONDOWN: SetCapture(h); pointer(lp, false, 1); return 0;
    case WM_LBUTTONUP:   ReleaseCapture(); pointer(lp, false, 0); return 0;
    case WM_MOUSEMOVE:   pointer(lp, false, -1); return 0;
    case WM_CAPTURECHANGED: g_finger.down = false; g_finger.unseen = false; return 0;
    case WM_CLOSE: closed = true; DestroyWindow(h); return 0;
    case WM_DESTROY: closed = true; hwnd = nullptr; return 0;
    }
    return DefWindowProcW(h, m, wp, lp);
}

// 告诉系统「高分屏我自己管」：不这样的话系统缩放不是 100 % 时会把整个窗口当图片放大，字就糊了。
// 要在问屏幕多大之前先说：说了以后问到的才是真实的像素数（2560×1600），不然是按缩放折算过的（1707×1067）
static void own_dpi() {
    static bool done = false;
    if (done) return;
    done = true;
    if (!SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2)) SetProcessDPIAware();
}

// 主屏幕上能用的地方有多大（真实像素）。全屏时是整块屏；开窗口时要扣掉任务栏
static void usable(bool fullscreen, int& w, int& h, int& left, int& top) {
    own_dpi();
    left = top = 0; w = GetSystemMetrics(SM_CXSCREEN); h = GetSystemMetrics(SM_CYSCREEN);
    RECT r;
    if (!fullscreen && SystemParametersInfoW(SPI_GETWORKAREA, 0, &r, 0)) { left = r.left; top = r.top; w = r.right - r.left; h = r.bottom - r.top; }
}

// 自适应屏幕（用户 2026-11-24：2560×1600、缩放 150 % 的电脑上要能自己适应）：
// 界面有两份，tec_hmi 按 1280×720 画，tec_hmi_2x 按 2560×1440 画（字和线是按大尺寸现画的，不是放大出来的）。
// 这里是 1 倍那一份启动时做的事：屏幕放得下 2 倍那一份、它又在旁边，就改成启动它（参数原样带过去），自己等它退出再退——
// 这样不管是双击还是工作站启动，用的都是同一个 tec_hmi.exe，不用人去挑。返回 true = 已经交给 2 倍那一份跑完了
#if UI_SCALE == 1          // 只有 1 倍那一份会往 2 倍转交，2 倍自己用不着
static bool hand_over_to_2x(bool fullscreen) {
    int w, h, l, t; usable(fullscreen, w, h, l, t);
    if (w < 2 * W || h < 2 * H) return false;
    wchar_t path[MAX_PATH];
    const DWORD n = GetModuleFileNameW(nullptr, path, MAX_PATH);
    if (n == 0 || n >= MAX_PATH) return false;
    std::wstring exe(path);
    const size_t cut = exe.find_last_of(L"\\/");
    exe = (cut == std::wstring::npos ? L"" : exe.substr(0, cut + 1)) + L"tec_hmi_2x.exe";
    if (GetFileAttributesW(exe.c_str()) == INVALID_FILE_ATTRIBUTES) return false;       // 旁边没有 2 倍那一份：就用自己
    std::wstring cmd = GetCommandLineW();
    STARTUPINFOW si{}; si.cb = sizeof si;
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(exe.c_str(), cmd.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi)) return false;
    WaitForSingleObject(pi.hProcess, INFINITE);       // 等它退出再退：启动我们的人（工作站）是盯着这个进程判断「界面还开着没有」的
    CloseHandle(pi.hThread); CloseHandle(pi.hProcess);
    return true;
}
#endif

// 把 Windows 的桌面叫出来。只在界面被设成「系统外壳」时用（带 --shell 启动，见 apps/windows/autostart.ps1）：
// 那种装法登录后没有桌面，界面一退屏幕就是黑的，要维护的人什么都干不了。
//
// 不能只是启动一下 explorer.exe：注册表里写着「这个账号的外壳是 tec_hmi」的时候，资源管理器认为自己不是外壳，
// 只开一个文件夹窗口，不画桌面和任务栏。所以先把那一项临时改成 explorer.exe，等它起来、看过那一项了，再改回去
//（改回去是为了下次登录还是直接进界面）。等的这几秒里要是进程被杀了，那一项就停在 explorer.exe 上：
// 下次登录是普通桌面，重新双击一次 install-autostart.bat 就恢复。
// 这一段还没在 Windows 上实际跑过。
static void start_desktop() {
    const wchar_t* key = L"Software\\Microsoft\\Windows NT\\CurrentVersion\\Winlogon";
    HKEY h = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, key, 0, KEY_QUERY_VALUE | KEY_SET_VALUE, &h) != ERROR_SUCCESS) h = nullptr;
    wchar_t old[1024]; DWORD n = sizeof old, type = 0;
    const bool had = h && RegQueryValueExW(h, L"Shell", nullptr, &type, reinterpret_cast<BYTE*>(old), &n) == ERROR_SUCCESS && type == REG_SZ;
    const wchar_t ex[] = L"explorer.exe";
    if (had) RegSetValueExW(h, L"Shell", 0, REG_SZ, reinterpret_cast<const BYTE*>(ex), sizeof ex);
    wchar_t cmd[] = L"explorer.exe";
    STARTUPINFOW si{}; si.cb = sizeof si;
    PROCESS_INFORMATION pi{};
    if (CreateProcessW(nullptr, cmd, nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi)) { CloseHandle(pi.hThread); CloseHandle(pi.hProcess); }
    if (had) {
        Sleep(5000);
        RegSetValueExW(h, L"Shell", 0, REG_SZ, reinterpret_cast<const BYTE*>(old), n);
    }
    if (h) RegCloseKey(h);
}

// 开窗口。want_zoom：0 = 自己定（窗口时 100 %，全屏时放大到屏幕放得下的最大）；frame：要不要系统的标题栏和边框
static bool open(int want_zoom, bool fullscreen, bool frame) {
    own_dpi();

    BITMAPINFO bi{};
    bi.bmiHeader.biSize = sizeof bi.bmiHeader;
    bi.bmiHeader.biWidth = W; bi.bmiHeader.biHeight = -H;      // 负数 = 第一行在最上面，和 LVGL 的画面方向一致
    bi.bmiHeader.biPlanes = 1; bi.bmiHeader.biBitCount = 32; bi.bmiHeader.biCompression = BI_RGB;
    mem = CreateCompatibleDC(nullptr);
    void* p = nullptr;
    HBITMAP bmp = CreateDIBSection(mem, &bi, DIB_RGB_COLORS, &p, nullptr, 0);
    if (!mem || !bmp || !p) return false;
    SelectObject(mem, bmp);
    bits = static_cast<uint32_t*>(p);

    arrow_cur = LoadCursorW(nullptr, MAKEINTRESOURCEW(32512));       // 32512 = 普通箭头（IDC_ARROW；那个名字在没开 UNICODE 时是窄字符的，这里直接写编号）
    WNDCLASSW wc{};
    wc.lpfnWndProc = proc; wc.hInstance = GetModuleHandleW(nullptr); wc.lpszClassName = L"TecHmiWindow";
    wc.hCursor = arrow_cur;
    RegisterClassW(&wc);

    int sw, sh, sl, st; usable(fullscreen, sw, sh, sl, st);
    const wchar_t* title = L"HTLAB 多工位反应平台";
    if (fullscreen) {
        zoom = want_zoom > 0 ? want_zoom : std::max(100, std::min(sw * 100 / W, sh * 100 / H));
        ox = std::max(0, (sw - W * zoom / 100) / 2); oy = std::max(0, (sh - H * zoom / 100) / 2);
        // 全屏要压在任务栏上面（WS_EX_TOPMOST）。不加的话，开机自启动那一下界面不是「正在用的那个窗口」
        //（是任务计划在后台把它拉起来的），Windows 就不替它把任务栏收起来，屏幕底下还露着一条（现场 2026-12-02）
        hwnd = CreateWindowExW(WS_EX_TOPMOST, wc.lpszClassName, title, WS_POPUP, 0, 0, sw, sh, nullptr, nullptr, wc.hInstance, nullptr);
    } else {
        zoom = want_zoom > 0 ? want_zoom : 100;
        // 缺省不要系统的标题栏和边框（用户 2026-11-24：自带的窗口不要显示），只有界面本身，摆在屏幕中间；
        // 任务栏上有它，Alt+F4 或者在任务栏上右键能关。加 --frame 才带标题栏（能拖动、有关闭键）。
        // 不管哪种都不能拉大小：画面是按固定尺寸画的
        const DWORD style = frame ? WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX : WS_POPUP | WS_SYSMENU | WS_MINIMIZEBOX;
        RECT r{0, 0, W * zoom / 100, H * zoom / 100};
        AdjustWindowRectEx(&r, style, FALSE, 0);
        const int ww = r.right - r.left, wh = r.bottom - r.top;
        hwnd = CreateWindowExW(0, wc.lpszClassName, title, style, sl + std::max(0, (sw - ww) / 2), st + std::max(0, (sh - wh) / 2), ww, wh,
                               nullptr, nullptr, wc.hInstance, nullptr);
    }
    if (!hwnd) return false;
    // 不是整数倍放大：再备一张放大以后那么大的画布，自己把画面算上去（见 blit）。
    // 备不出来就算了——blit 里看到没有这张就不贴，总比贴出抖的强；实际上这点内存不会要不到
    if (zoom % 100 != 0) {
        scaler.init(W, H, zoom);
        BITMAPINFO b2{};
        b2.bmiHeader.biSize = sizeof b2.bmiHeader;
        b2.bmiHeader.biWidth = scaler.dw; b2.bmiHeader.biHeight = -scaler.dh;
        b2.bmiHeader.biPlanes = 1; b2.bmiHeader.biBitCount = 32; b2.bmiHeader.biCompression = BI_RGB;
        HDC dc2 = CreateCompatibleDC(nullptr);
        void* p2 = nullptr;
        HBITMAP bmp2 = dc2 ? CreateDIBSection(dc2, &b2, DIB_RGB_COLORS, &p2, nullptr, 0) : nullptr;
        if (dc2 && bmp2 && p2) { SelectObject(dc2, bmp2); big = dc2; big_bits = static_cast<uint32_t*>(p2); }
    }
    ShowWindow(hwnd, SW_SHOW);
    if (fullscreen) SetForegroundWindow(hwnd);      // 顺手要一下焦点：要得到最好，要不到也不要紧，上面那个「最上层」已经够盖住任务栏
    return true;
}

// 把攒着的窗口消息处理掉。窗口被关了返回 false
static bool pump() {
    MSG msg;
    while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) { TranslateMessage(&msg); DispatchMessageW(&msg); }
    return !closed;
}

// 歇一小会儿；有鼠标 / 触摸消息来就马上醒，点下去不用等
static void idle(uint32_t ms) { MsgWaitForMultipleObjects(0, nullptr, FALSE, ms, QS_ALLINPUT); }

// 刚刚动过鼠标 / 手指，或者消息队列里还有输入没取走：这时别去跑预热渲染
static bool input_recent(ULONGLONG within_ms = 400) {
    return g_finger.down || HIWORD(GetQueueStatus(QS_INPUT)) != 0 || GetTickCount64() - last_input_ms < within_ms;
}

}  // namespace win
