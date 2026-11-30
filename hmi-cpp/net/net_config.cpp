#include "net_config.hpp"

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <thread>

namespace tec {
namespace {

// ── 地址算不算合法：和系统无关，哪台机器上都一样 ──
bool parse_ipv4(const std::string& s, unsigned char out[4]) {
    int part = 0, digits = 0, v = 0;
    for (size_t i = 0; i <= s.size(); i++) {
        const char c = i < s.size() ? s[i] : '.';
        if (c == '.') {
            if (digits == 0 || digits > 3 || part > 3) return false;
            // 「01」「00」这种带前导零的不收：192.168.01.1 在有些地方会被当成八进制
            if (digits > 1 && s[i - digits] == '0') return false;
            if (v > 255) return false;
            out[part++] = static_cast<unsigned char>(v);
            if (i == s.size()) return part == 4;
            digits = 0; v = 0;
        } else if (c >= '0' && c <= '9') {
            v = v * 10 + (c - '0');
            if (++digits > 3) return false;
        } else {
            return false;
        }
    }
    return false;
}

unsigned u32_of(const unsigned char b[4]) {
    return (static_cast<unsigned>(b[0]) << 24) | (static_cast<unsigned>(b[1]) << 16) |
           (static_cast<unsigned>(b[2]) << 8) | static_cast<unsigned>(b[3]);
}

[[maybe_unused]] int level_of(int quality) {      // 信号 0-100 分成四挡：屏上亮几道弧
    if (quality >= 75) return 3;
    if (quality >= 50) return 2;
    if (quality >= 25) return 1;
    return 0;
}

}  // namespace

bool valid_ipv4(const std::string& s) {
    unsigned char b[4];
    if (!parse_ipv4(s, b)) return false;
    if (b[0] == 0 || b[0] == 127 || b[0] >= 224) return false;     // 0.x、本机回环、组播和保留段都不是能写在网口上的地址
    return true;
}

bool valid_mask(const std::string& s) {
    unsigned char b[4];
    if (!parse_ipv4(s, b)) return false;
    const unsigned m = u32_of(b);
    if (m == 0 || m == 0xFFFFFFFFu) return false;
    // 必须是前面一串 1、后面一串 0。取反以后是 0…01…1，再加一正好是一个 2 的幂；
    // 中间断开的（255.0.255.0）加一以后不是 2 的幂，就这么认出来
    const unsigned x = (~m) + 1;
    return (x & (x - 1)) == 0;
}

bool same_subnet(const std::string& ip, const std::string& gw, const std::string& mask) {
    if (gw.empty()) return true;                 // 不设网关：直连 PC 的时候本来就不需要
    unsigned char a[4], g[4], m[4];
    if (!parse_ipv4(ip, a) || !parse_ipv4(gw, g) || !parse_ipv4(mask, m)) return false;
    return (u32_of(a) & u32_of(m)) == (u32_of(g) & u32_of(m));
}

// ─────────────────────────── Windows ───────────────────────────
#ifdef _WIN32

}  // namespace tec

#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <iphlpapi.h>
#include <wlanapi.h>

// 这几个常量在 ipifcons.h 里，不同的 SDK 是经由不同的头文件带进来的；自己兜一道底，省得换一台机器就编不过
#ifndef IF_TYPE_ETHERNET_CSMACD
#define IF_TYPE_ETHERNET_CSMACD 6
#endif
#ifndef IF_TYPE_SOFTWARE_LOOPBACK
#define IF_TYPE_SOFTWARE_LOOPBACK 24
#endif
#ifndef IF_TYPE_TUNNEL
#define IF_TYPE_TUNNEL 131
#endif
#ifndef IF_TYPE_IEEE80211
#define IF_TYPE_IEEE80211 71
#endif

namespace tec {
namespace {

std::wstring wide_of(const std::string& s) {
    if (s.empty()) return std::wstring();
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), static_cast<int>(s.size()), nullptr, 0);
    std::wstring w(n > 0 ? n : 0, L'\0');
    if (n > 0) MultiByteToWideChar(CP_UTF8, 0, s.c_str(), static_cast<int>(s.size()), &w[0], n);
    return w;
}

std::string utf8_of(const wchar_t* s, int len = -1) {
    if (!s || !*s) return std::string();
    const int n = WideCharToMultiByte(CP_UTF8, 0, s, len, nullptr, 0, nullptr, nullptr);
    if (n <= 0) return std::string();
    std::string o(static_cast<size_t>(n), '\0');
    WideCharToMultiByte(CP_UTF8, 0, s, len, &o[0], n, nullptr, nullptr);
    if (len < 0 && !o.empty() && o.back() == '\0') o.pop_back();
    return o;
}

// netsh 打出来的字是控制台编码（中文系统上是 GBK），原样塞进 json 就是乱码
std::string utf8_of_oem(const std::string& s) {
    if (s.empty()) return s;
    const int n = MultiByteToWideChar(CP_OEMCP, 0, s.c_str(), static_cast<int>(s.size()), nullptr, 0);
    if (n <= 0) return std::string();
    std::wstring w(static_cast<size_t>(n), L'\0');
    MultiByteToWideChar(CP_OEMCP, 0, s.c_str(), static_cast<int>(s.size()), &w[0], n);
    return utf8_of(w.c_str(), n);
}

std::string trim(const std::string& s) {
    size_t a = 0, b = s.size();
    while (a < b && (s[a] == ' ' || s[a] == '\r' || s[a] == '\n' || s[a] == '\t')) a++;
    while (b > a && (s[b - 1] == ' ' || s[b - 1] == '\r' || s[b - 1] == '\n' || s[b - 1] == '\t')) b--;
    return s.substr(a, b - a);
}

// 跑一条 netsh。从系统目录取绝对路径，不靠 PATH——PATH 上放一个同名的 netsh.exe 就能顶替掉，
// 而这个进程是管理员身份跑的
bool run_netsh(const std::wstring& args, std::string* error) {
    wchar_t sysdir[MAX_PATH] = {0};
    const UINT n = GetSystemDirectoryW(sysdir, MAX_PATH);
    if (n == 0 || n >= MAX_PATH) { if (error) *error = "改不了网络设置：找不到系统目录"; return false; }
    const std::wstring exe = std::wstring(sysdir) + L"\\netsh.exe";
    std::wstring cmd = L"\"" + exe + L"\" " + args;

    SECURITY_ATTRIBUTES sa{}; sa.nLength = sizeof sa; sa.bInheritHandle = TRUE;
    HANDLE rd = nullptr, wr = nullptr;
    if (!CreatePipe(&rd, &wr, &sa, 0)) { if (error) *error = "改不了网络设置：开不了管道"; return false; }
    SetHandleInformation(rd, HANDLE_FLAG_INHERIT, 0);

    STARTUPINFOW si{}; si.cb = sizeof si;
    si.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    si.hStdOutput = wr; si.hStdError = wr; si.hStdInput = nullptr;
    PROCESS_INFORMATION pi{};
    std::vector<wchar_t> buf(cmd.begin(), cmd.end());
    buf.push_back(L'\0');
    if (!CreateProcessW(exe.c_str(), buf.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi)) {
        const DWORD e = GetLastError();
        CloseHandle(rd); CloseHandle(wr);
        std::printf("网络设置：起不了 netsh，系统错误 %lu\n", static_cast<unsigned long>(e));
        std::fflush(stdout);
        if (error) *error = "改不了网络设置：系统不让这个程序改（要以管理员身份启动）";
        return false;
    }
    CloseHandle(wr);        // 写的那头留在自己手上的话，下面读到死也等不到结尾

    std::string out;
    char tmp[512];
    DWORD got = 0;
    while (ReadFile(rd, tmp, sizeof tmp, &got, nullptr) && got > 0) {
        if (out.size() < 8192) out.append(tmp, got);
    }
    CloseHandle(rd);
    // 20 秒还没完就当它卡住了。改地址正常一两秒
    const DWORD w = WaitForSingleObject(pi.hProcess, 20000);
    DWORD code = 1;
    if (w == WAIT_OBJECT_0) GetExitCodeProcess(pi.hProcess, &code);
    else TerminateProcess(pi.hProcess, 1);
    CloseHandle(pi.hProcess); CloseHandle(pi.hThread);

    if (w != WAIT_OBJECT_0) { if (error) *error = "改不了网络设置：系统二十秒没有回应"; return false; }
    const std::string why = trim(utf8_of_oem(out));
    if (code != 0) {
        // 系统原话是本地编码的一长串，还跟着界面语言走，摆到屏上翻不了；打到日志里，屏上给一句完整的话
        std::printf("网络设置：netsh 返回 %lu%s%s\n", static_cast<unsigned long>(code),
                    why.empty() ? "" : "，", why.c_str());
        std::fflush(stdout);
        if (error) *error = "改不了网络设置：系统没有接受";
        return false;
    }
    // netsh 有几条做不成也返回 0，只把原因打出来（比如「请求的操作需要提升」）。
    // 两种语言的关键词都找一遍：现场是中文 Windows，开发和出口机器上可能是英文
    if (!why.empty() && (why.find("需要") != std::string::npos || why.find("拒绝") != std::string::npos ||
                         why.find("elevation") != std::string::npos || why.find("denied") != std::string::npos ||
                         why.find("失败") != std::string::npos || why.find("failed") != std::string::npos)) {
        std::printf("网络设置：netsh 说「%s」\n", why.c_str());
        std::fflush(stdout);
        if (error) *error = "改不了网络设置：系统不让这个程序改（要以管理员身份启动）";
        return false;
    }
    return true;
}

// ── 网卡清单：有线网口和无线网卡各挑一个 ──
struct Adapter {
    bool found = false;
    std::wstring name;           // 系统里的名字（「以太网」），netsh 要用它
    std::string name_utf8;
    bool up = false, dhcp = true;
    std::string ip, mask, gw;
};

std::string dotted_of(unsigned v) {
    char b[20];
    std::snprintf(b, sizeof b, "%u.%u.%u.%u", (v >> 24) & 0xFF, (v >> 16) & 0xFF, (v >> 8) & 0xFF, v & 0xFF);
    return b;
}

std::string ipv4_of(const SOCKET_ADDRESS& sa) {
    if (!sa.lpSockaddr || sa.lpSockaddr->sa_family != AF_INET) return std::string();
    const sockaddr_in* s = reinterpret_cast<const sockaddr_in*>(sa.lpSockaddr);
    return dotted_of(ntohl(s->sin_addr.s_addr));
}

void read_adapters(Adapter& lan, Adapter& wifi) {
    ULONG size = 16 * 1024;
    std::vector<char> buf;
    IP_ADAPTER_ADDRESSES* head = nullptr;
    for (int tries = 0; tries < 4; tries++) {
        buf.assign(size, 0);
        head = reinterpret_cast<IP_ADAPTER_ADDRESSES*>(buf.data());
        // INCLUDE_ALL_INTERFACES：把没绑 IP 的（被停用的）网卡也列出来。
        // 不加的话，人在这一页上把无线网卡关掉，它就从清单里消失了，屏上变成「没有无线网卡」，那个开关再也打不开
        const ULONG r = GetAdaptersAddresses(AF_INET,
                                             GAA_FLAG_INCLUDE_GATEWAYS | GAA_FLAG_SKIP_ANYCAST |
                                                 GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_INCLUDE_ALL_INTERFACES,
                                             nullptr, head, &size);
        if (r == NO_ERROR) break;
        if (r != ERROR_BUFFER_OVERFLOW) return;
        head = nullptr;
    }
    if (!head) return;

    for (IP_ADAPTER_ADDRESSES* a = head; a; a = a->Next) {
        if (a->IfType == IF_TYPE_SOFTWARE_LOOPBACK || a->IfType == IF_TYPE_TUNNEL) continue;
        const bool is_wifi = a->IfType == IF_TYPE_IEEE80211;
        const bool is_lan = a->IfType == IF_TYPE_ETHERNET_CSMACD;
        if (!is_wifi && !is_lan) continue;
        if (a->PhysicalAddressLength == 0) continue;        // 虚拟网卡（VPN、虚拟机）没有物理地址，不是我们要找的口

        Adapter one;
        one.found = true;
        one.name = a->FriendlyName ? a->FriendlyName : L"";
        one.name_utf8 = utf8_of(a->FriendlyName);
        one.up = a->OperStatus == IfOperStatusUp;
        one.dhcp = a->Dhcpv4Enabled != 0;
        for (IP_ADAPTER_UNICAST_ADDRESS* u = a->FirstUnicastAddress; u; u = u->Next) {
            const std::string ip = ipv4_of(u->Address);
            if (ip.empty()) continue;
            one.ip = ip;
            const unsigned len = u->OnLinkPrefixLength;
            one.mask = dotted_of(len >= 32 ? 0xFFFFFFFFu : len == 0 ? 0u : ~((1u << (32 - len)) - 1u));
            break;
        }
        for (IP_ADAPTER_GATEWAY_ADDRESS* g = a->FirstGatewayAddress; g; g = g->Next) {
            const std::string ip = ipv4_of(g->Address);
            if (!ip.empty()) { one.gw = ip; break; }
        }
        Adapter& slot = is_wifi ? wifi : lan;
        // 有好几块同类网卡时，优先用已经起来的那块
        if (!slot.found || (one.up && !slot.up)) slot = one;
    }
}

// ── WiFi：走 wlanapi，不去解析 netsh 打出来的字（中文系统上那些标题就全变了） ──
struct Wlan {
    HANDLE h = nullptr;
    GUID guid{};
    bool ok = false;
    bool ready = false;         // 网卡开着（not_ready = 停用了，或者收发关了）
    Wlan() {
        DWORD ver = 0;
        if (WlanOpenHandle(2, nullptr, &ver, &h) != ERROR_SUCCESS) { h = nullptr; return; }
        PWLAN_INTERFACE_INFO_LIST il = nullptr;
        if (WlanEnumInterfaces(h, nullptr, &il) == ERROR_SUCCESS && il) {
            if (il->dwNumberOfItems > 0) {
                guid = il->InterfaceInfo[0].InterfaceGuid;
                ok = true;
                ready = il->InterfaceInfo[0].isState != wlan_interface_state_not_ready;
            }
            WlanFreeMemory(il);
        }
    }
    ~Wlan() { if (h) WlanCloseHandle(h, nullptr); }
};

std::string ssid_of(const DOT11_SSID& s) {
    return std::string(reinterpret_cast<const char*>(s.ucSSID),
                       std::min<size_t>(s.uSSIDLength, sizeof s.ucSSID));
}

bool wlan_current(const Wlan& w, std::string& ssid, int& quality) {
    if (!w.ok) return false;
    PWLAN_CONNECTION_ATTRIBUTES ca = nullptr;
    DWORD sz = 0;
    WLAN_OPCODE_VALUE_TYPE ot = wlan_opcode_value_type_invalid;
    if (WlanQueryInterface(w.h, &w.guid, wlan_intf_opcode_current_connection, nullptr, &sz,
                           reinterpret_cast<PVOID*>(&ca), &ot) != ERROR_SUCCESS || !ca) return false;
    bool connected = ca->isState == wlan_interface_state_connected;
    if (connected) {
        ssid = ssid_of(ca->wlanAssociationAttributes.dot11Ssid);
        quality = static_cast<int>(ca->wlanAssociationAttributes.wlanSignalQuality);
    }
    WlanFreeMemory(ca);
    return connected;
}

// xml 里 & < > " 要转义，否则密码里带一个 & 就把整份配置弄坏了
std::string xml_escape(const std::string& s) {
    std::string o;
    for (char c : s) {
        if (c == '&') o += "&amp;";
        else if (c == '<') o += "&lt;";
        else if (c == '>') o += "&gt;";
        else if (c == '"') o += "&quot;";
        else if (c == '\'') o += "&apos;";
        else o += c;
    }
    return o;
}

std::string profile_xml(const std::string& ssid, const std::string& password) {
    const std::string n = xml_escape(ssid);
    std::string x =
        "<?xml version=\"1.0\"?>\r\n"
        "<WLANProfile xmlns=\"http://www.microsoft.com/networking/WLAN/profile/v1\">\r\n"
        "  <name>" + n + "</name>\r\n"
        "  <SSIDConfig><SSID><name>" + n + "</name></SSID></SSIDConfig>\r\n"
        "  <connectionType>ESS</connectionType>\r\n"
        "  <connectionMode>auto</connectionMode>\r\n"      // 记住它：下次开机自己连
        "  <MSM><security>\r\n";
    if (password.empty()) {
        x += "    <authEncryption><authentication>open</authentication><encryption>none</encryption>"
             "<useOneX>false</useOneX></authEncryption>\r\n";
    } else {
        // WPA2-PSK/AES：现在的路由器基本都是这个。连不上的话人会收到「密码不对，或者这个网络不是 WPA2」
        x += "    <authEncryption><authentication>WPA2PSK</authentication><encryption>AES</encryption>"
             "<useOneX>false</useOneX></authEncryption>\r\n"
             "    <sharedKey><keyType>passPhrase</keyType><protected>false</protected>"
             "<keyMaterial>" + xml_escape(password) + "</keyMaterial></sharedKey>\r\n";
    }
    x += "  </security></MSM>\r\n</WLANProfile>\r\n";
    return x;
}

bool plat_supported() { return true; }

NetStatus plat_status() {
    NetStatus s;
    Adapter lan, wifi;
    read_adapters(lan, wifi);
    s.lan_present = lan.found;
    s.lan_plugged = lan.up;
    s.lan_dhcp = lan.dhcp;
    s.lan_ip = lan.ip; s.lan_mask = lan.mask; s.lan_gw = lan.gw;
    s.lan_name = lan.name_utf8;

    Wlan w;
    s.wifi_present = w.ok || wifi.found;
    // 开着没有：看无线那一套报的接口状态。没连上网络的时候网口的 OperStatus 也是 down，
    // 按 OperStatus 判会把「开着、只是还没连」说成「网卡关着」
    s.wifi_on = w.ok && w.ready;
    if (w.ok) {
        std::string ssid; int q = 0;
        if (wlan_current(w, ssid, q)) {
            s.wifi_connected = true;
            s.wifi_ssid = ssid;
            s.wifi_quality = q;
            s.wifi_level = level_of(q);
            s.wifi_on = true;
            s.wifi_ip = wifi.ip;
        }
    }
    return s;
}

bool plat_scan(std::vector<WifiAp>& out, std::string* error) {
    Wlan w;
    if (!w.ok) { if (error) *error = "这台机器上没找到无线网卡"; return false; }
    WlanScan(w.h, &w.guid, nullptr, nullptr, nullptr);     // 结果不等它的返回值：扫不动时下面照样能把已知的列出来
    // 驱动扫一圈要三四秒。这里是在自己的线程里等，界面不受影响
    std::this_thread::sleep_for(std::chrono::seconds(4));

    PWLAN_AVAILABLE_NETWORK_LIST nl = nullptr;
    if (WlanGetAvailableNetworkList(w.h, &w.guid, WLAN_AVAILABLE_NETWORK_INCLUDE_ALL_MANUAL_HIDDEN_PROFILES,
                                    nullptr, &nl) != ERROR_SUCCESS || !nl) {
        if (error) *error = "搜不到网络（无线网卡可能是关着的）";
        return false;
    }
    std::vector<WifiAp> aps;
    for (DWORD i = 0; i < nl->dwNumberOfItems; i++) {
        const WLAN_AVAILABLE_NETWORK& n = nl->Network[i];
        const std::string ssid = ssid_of(n.dot11Ssid);
        if (ssid.empty()) continue;                         // 不广播名字的，列出来也是一行空白
        const int q = static_cast<int>(n.wlanSignalQuality);
        auto it = std::find_if(aps.begin(), aps.end(), [&](const WifiAp& a) { return a.ssid == ssid; });
        if (it != aps.end()) { if (q > it->quality) { it->quality = q; it->level = level_of(q); } continue; }
        WifiAp a;
        a.ssid = ssid;
        a.quality = q;
        a.level = level_of(q);
        a.secured = n.bSecurityEnabled != FALSE;
        a.saved = (n.dwFlags & WLAN_AVAILABLE_NETWORK_HAS_PROFILE) != 0;
        aps.push_back(a);
    }
    WlanFreeMemory(nl);
    std::sort(aps.begin(), aps.end(), [](const WifiAp& a, const WifiAp& b) { return a.quality > b.quality; });
    out.swap(aps);
    return true;
}

bool plat_connect(const std::string& ssid, const std::string& password, std::string* error) {
    Wlan w;
    if (!w.ok) { if (error) *error = "这台机器上没找到无线网卡"; return false; }

    // 以前连过没有：没连过而这次又连不上，就把刚写进去的那份配置删掉——
    // 不然密码错的那份留在系统里，Windows 会一直拿它去撞这个网络
    bool had_profile = false;
    {
        PWLAN_PROFILE_INFO_LIST pl = nullptr;
        if (WlanGetProfileList(w.h, &w.guid, nullptr, &pl) == ERROR_SUCCESS && pl) {
            for (DWORD i = 0; i < pl->dwNumberOfItems; i++)
                if (utf8_of(pl->ProfileInfo[i].strProfileName) == ssid) { had_profile = true; break; }
            WlanFreeMemory(pl);
        }
    }

    const std::wstring xml = wide_of(profile_xml(ssid, password));
    DWORD reason = 0;
    const DWORD sr = WlanSetProfile(w.h, &w.guid, 0, xml.c_str(), nullptr, TRUE, nullptr, &reason);
    if (sr != ERROR_SUCCESS) {
        std::wstring buf(512, L'\0');
        if (WlanReasonCodeToString(reason, static_cast<DWORD>(buf.size()), &buf[0], nullptr) == ERROR_SUCCESS)
            std::printf("网络设置：写 WiFi 配置被拒，%s\n", utf8_of(buf.c_str()).c_str());
        else
            std::printf("网络设置：写 WiFi 配置被拒，系统错误 %lu\n", static_cast<unsigned long>(sr));
        std::fflush(stdout);
        if (error) *error = "这个网络的设置存不下来";
        return false;
    }

    const std::wstring wname = wide_of(ssid);
    WLAN_CONNECTION_PARAMETERS cp{};
    cp.wlanConnectionMode = wlan_connection_mode_profile;
    cp.strProfile = wname.c_str();
    cp.pDot11Ssid = nullptr;
    cp.pDesiredBssidList = nullptr;
    cp.dot11BssType = dot11_BSS_type_infrastructure;
    cp.dwFlags = 0;
    if (WlanConnect(w.h, &w.guid, &cp, nullptr) != ERROR_SUCCESS) {
        if (!had_profile) WlanDeleteProfile(w.h, &w.guid, wname.c_str(), nullptr);
        if (error) *error = "连不上这个网络";
        return false;
    }
    // WlanConnect 是叫一声就回来的，连没连上要自己盯。给它 20 秒：
    // 关联 + 拿地址正常三五秒，密码错的话驱动会反复试几次才认输
    for (int i = 0; i < 40; i++) {
        std::this_thread::sleep_for(std::chrono::milliseconds(500));
        std::string cur; int q = 0;
        if (wlan_current(w, cur, q) && cur == ssid) return true;
    }
    if (!had_profile) WlanDeleteProfile(w.h, &w.guid, wname.c_str(), nullptr);
    if (error) *error = "连不上这个网络：密码不对，或者信号太弱";
    return false;
}

bool plat_forget(const std::string& ssid, std::string* error) {
    Wlan w;
    if (!w.ok) { if (error) *error = "这台机器上没找到无线网卡"; return false; }
    const std::wstring wname = wide_of(ssid);
    const DWORD r = WlanDeleteProfile(w.h, &w.guid, wname.c_str(), nullptr);
    if (r != ERROR_SUCCESS && r != ERROR_NOT_FOUND) {
        std::printf("网络设置：删 WiFi 配置失败，系统错误 %lu\n", static_cast<unsigned long>(r));
        std::fflush(stdout);
        if (error) *error = "这个网络忘不掉";
        return false;
    }
    WlanDisconnect(w.h, &w.guid, nullptr);      // 正连着这个的话顺手断开，不然忘了还连着
    return true;
}

bool plat_disconnect(std::string* error) {
    Wlan w;
    if (!w.ok) { if (error) *error = "这台机器上没找到无线网卡"; return false; }
    if (WlanDisconnect(w.h, &w.guid, nullptr) != ERROR_SUCCESS) { if (error) *error = "这个网络断不开"; return false; }
    return true;
}

// 开关无线网卡：直接停用 / 启用这块网卡。
// （wlanapi 里那个「关收发」的开关要驱动支持，不少网卡不认，停用网卡是哪块都认的做法）
bool plat_wifi_power(bool on, std::string* error) {
    Adapter lan, wifi;
    read_adapters(lan, wifi);
    if (!wifi.found) { if (error) *error = "这台机器上没找到无线网卡"; return false; }
    return run_netsh(L"interface set interface name=\"" + wifi.name + L"\" admin=" + (on ? L"enabled" : L"disabled"), error);
}

bool plat_lan_dhcp(std::string* error) {
    Adapter lan, wifi;
    read_adapters(lan, wifi);
    if (!lan.found) { if (error) *error = "这台机器上没找到有线网口"; return false; }
    if (!run_netsh(L"interface ipv4 set address name=\"" + lan.name + L"\" source=dhcp", error)) return false;
    run_netsh(L"interface ipv4 set dnsservers name=\"" + lan.name + L"\" source=dhcp", nullptr);   // DNS 跟着自动，失败不算数
    return true;
}

bool plat_lan_static(const std::string& ip, const std::string& mask, const std::string& gw, std::string* error) {
    Adapter lan, wifi;
    read_adapters(lan, wifi);
    if (!lan.found) { if (error) *error = "这台机器上没找到有线网口"; return false; }
    std::wstring args = L"interface ipv4 set address name=\"" + lan.name + L"\" static " + wide_of(ip) + L" " + wide_of(mask);
    if (!gw.empty()) args += L" " + wide_of(gw);
    return run_netsh(args, error);
}

}  // namespace

// ─────────────────────── 别的系统（开发机）───────────────────────
#else

namespace {
const char* const kNoPlat = "这台机器上改不了网络设置（只有触摸屏那台 Windows 上能改）";
bool plat_supported() { return false; }
NetStatus plat_status() { return NetStatus(); }
bool plat_scan(std::vector<WifiAp>&, std::string* error) { if (error) *error = kNoPlat; return false; }
bool plat_connect(const std::string&, const std::string&, std::string* error) { if (error) *error = kNoPlat; return false; }
bool plat_forget(const std::string&, std::string* error) { if (error) *error = kNoPlat; return false; }
bool plat_disconnect(std::string* error) { if (error) *error = kNoPlat; return false; }
bool plat_wifi_power(bool, std::string* error) { if (error) *error = kNoPlat; return false; }
bool plat_lan_dhcp(std::string* error) { if (error) *error = kNoPlat; return false; }
bool plat_lan_static(const std::string&, const std::string&, const std::string&, std::string* error) {
    if (error) *error = kNoPlat;
    return false;
}
}  // namespace

#endif

bool net_supported() { return plat_supported(); }

// ─────────────────────────── 干活的那个线程 ───────────────────────────
struct NetAgent::Impl {
    std::mutex m;
    std::condition_variable cv;
    std::thread th;
    bool quit = false, has = false;
    NetJob job;
    std::string doing;              // 非空 = 正在做这件事
    std::string last_error;         // 上一件事的结果（空 = 成了）
    bool last_ok = true;
    std::vector<WifiAp> aps;
};

namespace {
std::string doing_text(const NetJob& j) {
    switch (j.kind) {
        case NetJob::Scan: return "正在搜索网络…";
        case NetJob::Connect: return "正在连接…";
        case NetJob::Forget: return "正在忘记这个网络…";
        case NetJob::Disconnect: return "正在断开…";
        case NetJob::WifiOn: return "正在打开无线网卡…";
        case NetJob::WifiOff: return "正在关闭无线网卡…";
        case NetJob::LanDhcp: return "正在改成自动获取地址…";
        default: return "正在设置网口地址…";
    }
}
}  // namespace

NetAgent::NetAgent() : p_(new Impl) {
    p_->th = std::thread([this] {
        for (;;) {
            NetJob j;
            {
                std::unique_lock<std::mutex> g(p_->m);
                p_->cv.wait(g, [this] { return p_->quit || p_->has; });
                if (p_->quit) return;
                j = p_->job;
                p_->has = false;
                p_->doing = doing_text(j);
            }
            std::string err;
            bool ok = false;
            std::vector<WifiAp> aps;
            switch (j.kind) {
                case NetJob::Scan: ok = plat_scan(aps, &err); break;
                case NetJob::Connect: ok = plat_connect(j.ssid, j.password, &err); break;
                case NetJob::Forget: ok = plat_forget(j.ssid, &err); break;
                case NetJob::Disconnect: ok = plat_disconnect(&err); break;
                case NetJob::WifiOn: ok = plat_wifi_power(true, &err); break;
                case NetJob::WifiOff: ok = plat_wifi_power(false, &err); break;
                case NetJob::LanDhcp: ok = plat_lan_dhcp(&err); break;
                case NetJob::LanStatic: ok = plat_lan_static(j.ip, j.mask, j.gw, &err); break;
            }
            {
                std::lock_guard<std::mutex> g(p_->m);
                p_->doing.clear();
                p_->last_ok = ok;
                p_->last_error = ok ? std::string() : (err.empty() ? "没做成" : err);
                if (j.kind == NetJob::Scan && ok) p_->aps.swap(aps);
            }
        }
    });
}

NetAgent::~NetAgent() {
    {
        std::lock_guard<std::mutex> g(p_->m);
        p_->quit = true;
    }
    p_->cv.notify_all();
    if (p_->th.joinable()) p_->th.join();
    delete p_;
}

NetAgent& NetAgent::instance() {
    static NetAgent one;
    return one;
}

NetStatus NetAgent::status() { return plat_status(); }

std::vector<WifiAp> NetAgent::networks() {
    std::lock_guard<std::mutex> g(p_->m);
    return p_->aps;
}

bool NetAgent::submit(const NetJob& job, std::string* why) {
    {
        std::lock_guard<std::mutex> g(p_->m);
        if (p_->has || !p_->doing.empty()) {
            if (why) *why = p_->doing.empty() ? "上一件还没开始做完" : p_->doing;
            return false;
        }
        p_->job = job;
        p_->has = true;
        // 交进来就先把「正在做」摆上：不然界面下一次问状态时线程可能还没醒，
        // 看起来像是这条命令没收到
        p_->doing = doing_text(job);
        p_->last_error.clear();
        p_->last_ok = true;
    }
    p_->cv.notify_one();
    return true;
}

void NetAgent::progress(std::string& doing, bool& ok, std::string& last_error) {
    std::lock_guard<std::mutex> g(p_->m);
    doing = p_->doing;
    ok = p_->last_ok;
    last_error = p_->last_error;
}

}  // namespace tec
