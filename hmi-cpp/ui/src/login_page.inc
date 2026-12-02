// 登录页、右上角的用户菜单、改密码。这个文件直接嵌在 main.cpp 的 App 里面。
//
// 为什么要登录：事件日志里「谁做的」要答得出人名（用户 2026-12-01，完整的实验记录要这个）。
// 账号只在 PC 工作站上建和管，屏上只有这四件事：登录、锁屏、换人、改自己的密码。
//
// 版面：2026-12-02 用户从 A/B/C/D 四个方案里选了 A——和主界面一体：顶栏照总览页（去掉导航键），左边两张只读的通道卡，
// 右边一栏登录，只有账号、密码两格，点一下弹文字键盘自己输——**不把账号列出来给人挑**（用户 12-01 原话）。
// 登录页是整屏的一页（和「未连上控制核心」那一屏一样的做法），不是蒙在页面上的一层：
// 没登录的人不该隔着一层纱看见底下的按钮。报警弹窗在更上面一层，锁着屏照样弹得出来。
//
// 谁登录着以核心说的为准（state 里的 auth.user）：界面程序重启、锁屏都不靠界面自己记。
// 界面只记着三样：正在输的账号密码、是不是选了「不登录，只查看」、是不是正在「换人」。

Page loginpg, umenu;
struct LoginView {
    std::string id, pw;          // 正在输的账号、密码；「改初始密码」那一步里这两格借来放新密码和再输一遍
    std::string old;             // 刚登录用的密码：账号要求先改密码时，改的那一下要带上它
    std::string err;
    bool view_only = false;      // 选了「不登录，只查看」
    bool switching = false;      // 菜单里点了「换人」：先回登录页，下一个人登上了核心才把前一个替下去
    std::string dev;             // 设备名称（问一次核心）
    std::string since;           // 这个人几点登录的（菜单上写）
    std::string menu_msg; bool menu_ok = true;      // 菜单上临时要说的一句（改密码成没成）
} lgv;

// 登录这件事只在设备本机的那块屏上有：界面嵌在 PC 工作站里、连着远处的设备时，
// 工作站有它自己的登录，核心也不收远处来的 auth.login
bool login_applies() const {
    const bool local = host == "127.0.0.1" || host == "localhost" || host == "::1";
    return local && st.is_object() && st.contains("auth") && st["auth"].value("required", false);
}
json login_user() const { return st.is_object() && st.contains("auth") && st["auth"]["user"].is_object() ? st["auth"]["user"] : json(); }
bool login_must_change() const { const json u = login_user(); return u.is_object() && u.value("must_change", false); }
// 现在该不该显示登录页
bool login_needed() const {
    if (!login_applies()) return false;
    const json u = login_user();
    if (u.is_object()) return lgv.switching || u.value("must_change", false);
    return !lgv.view_only;
}
static const char* role_text(const std::string& r) { return r == "admin" ? "管理员" : r == "viewer" ? "只读" : "操作员"; }

void login_show() {
    if (!loginpg.scr) {
        for (const PageDef& d : kPages) if (std::string(d.name) == "Login") {
            loginpg.scr = lv_obj_create(nullptr);
            lv_obj_remove_style_all(loginpg.scr);
            lv_obj_remove_flag(loginpg.scr, LV_OBJ_FLAG_SCROLLABLE);
            loginpg.ui = std::make_unique<Ui>();
            loginpg.ui->on_action = [this](const std::string& a) { action(a); };
            d.build(loginpg.scr, *loginpg.ui);
            lv_obj_update_layout(loginpg.scr);
        }
        if (!loginpg.scr) return;
    }
    if (lv_screen_active() != loginpg.scr) lv_screen_load(loginpg.scr);
    Ui& u = *loginpg.ui;
    if (lgv.dev.empty()) { const json i = ask({{"cmd", "sys.info"}}); if (i.value("ok", false)) lgv.dev = i.value("name", std::string()); }
    if (!lgv.dev.empty()) u.set_text_raw("lg.dev", lgv.dev);
    refresh_top(u);         // 顶栏和总览页的一样：时间、冷却水、报警数、两个通道键，右上角「未登录」
    // 左边：两张只读的通道卡，数和总览页同一个算法。跑着的那只釜是彩色的，没在跑的灰下去（和总览页同一个规矩）
    const bool offline = !st.value("offline", std::string()).empty();
    for (int n = 1; n <= 2; n++) {
        const json& c = st["ch"][n - 1];
        const std::string k = "lg.c" + std::to_string(n);
        const bool run = c.value("running", false), tuning = c.value("tuning", false);
        const json& q = c["seq"];
        const std::string qs = q.value("state", "idle"), cmode = c.value("mode", "off");
        const bool seq_on = qs == "running" || qs == "waiting_confirm" || qs == "paused";
        const bool on = run || tuning;
        const std::string name = c.contains("run") && c["run"].is_string() ? c["run"].get<std::string>() : "";
        u.set_text(k + ".name", !name.empty() ? name : (on || seq_on) ? "手动运行" : "未在运行");
        u.set_text_color(k + ".name", (on || seq_on) ? 0x00559C : 0x8792A0);        // 没在跑：「未在运行」灰着，不和程序名一个颜色
        const char* mname = cmode == "tuning" ? "PID 自整定" : cmode == "reactor" ? "釜内控温 Tr" : cmode == "jacket" ? "夹套控温 Tj" : cmode == "reflux" ? "蒸回流" : cmode == "crystal" ? "结晶" : "未控温";
        u.set_text_raw(k + ".mode", seq_on ? ui::fmt("{0} · {1}", {ui::tr("程序模式"), ui::fmt("步骤 {0} / {1}", {std::to_string(q.value("index", 0) + 1), std::to_string(q.value("count", 0))})})
                                           : ui::fmt("{0} · {1}", {ui::tr("手动模式"), ui::tr(mname)}));
        const json& t = c["tr"].is_number() ? c["tr"] : c["tj"];
        u.set_text(k + ".temp", t.is_number() && !offline ? f1(t.get<double>()) : "—");
        u.set_text(k + ".sp", run ? f1(c.value("sp", 0.0)) : f1(pending_sp[n - 1]));
        u.set_text_raw(k + ".state", qs == "running" ? ui::tr("运行中")
                                      : ui::tr(qs == "paused" ? "已暂停" : qs == "waiting_confirm" ? "等待确认" : tuning ? "自整定中" : on ? "控温中" : "待机"));
        for (const char* d : {".dot", ".sdot"})
            if (lv_obj_t* o = u.box(k + d)) if (u.changed(k + d, on)) bg(o, on ? 0x00B368 : 0xA9B4C0, 255);
        u.set_text(k + ".tj", c["tj"].is_number() && !offline ? f1(c["tj"].get<double>()) : "—");
        u.set_text(k + ".ph", c["ph"].is_number() ? f2(c["ph"].get<double>()) : "—");
        const bool stir_ok = c["stir"].value("ok", false);
        u.set_text(k + ".rpm", stir_ok ? f0(c["stir"].value("rpm", 0.0)) : "—");
        // 待机的那只釜换成灰的那张（设计稿 FxIcon 里的 fx.lgidle）。两张不能都摆在登录页的设计稿上：
        // 同一个位置叠着两张图，生成器整页拍一张再裁，会拍成一张
        const std::string vk = "lg.v" + std::to_string(n);
        if (lv_obj_t* v = u.box(vk)) if (u.changed(vk, on)) {
            static std::string colour[2];      // 设计稿生成出来的那张彩色图的路径，第一次换图前记下来
            if (colour[n - 1].empty()) if (const void* s0 = lv_image_get_src(v)) colour[n - 1] = static_cast<const char*>(s0);
            lv_image_set_src(v, on ? colour[n - 1].c_str() : UI_SCALE == 2 ? "A:assets/img/fx_lgidle_2.png" : "A:assets/img/fx_lgidle_1.png");
        }
    }

    // 右边：平常是账号 + 密码；账号要求先改密码时，同一张卡改成「新密码 + 再输一遍」
    const bool change = login_must_change();
    u.set_text("lg.title", change ? "先改掉初始密码" : lgv.switching ? "换人" : "登录");
    u.set_text("lg.acc.l", change ? "新密码" : "账号");
    u.set_text("lg.pw.l", change ? "再输一遍" : "密码");
    u.set_text("lg.sub", change ? "改完才能操作。至少 6 位，字母数字都行" : lgv.switching ? "下一个人登录以后，之后的操作记在他的名下" : "登录之后的每一步操作都记在这个账号名下");
    auto dots = [](const std::string& s) { std::string d; for (size_t i = 0, n = utf8_count(s); i < n; i++) d += "●"; return d; };
    const std::string a_text = change ? dots(lgv.id) : lgv.id, p_text = dots(lgv.pw);
    u.set_text_raw("lg.acc", a_text.empty() ? ui::tr(change ? "点这里输入新密码" : "点这里输入账号") : a_text);
    u.set_text_raw("lg.pw", p_text.empty() ? ui::tr(change ? "点这里再输一遍" : "点这里输入密码") : p_text);
    u.set_text_color("lg.acc", a_text.empty() ? 0xA9B4C0 : 0x1F2A35);
    u.set_text_color("lg.pw", p_text.empty() ? 0xA9B4C0 : 0x1F2A35);
    u.set_text_raw("lg.err", lgv.err);
    u.set_text("lg.go", change ? "改密码并进入" : "登录");
    // 底下那个键：换人时是「不换了」；改初始密码时点了是退出去（不改就不能操作），所以写明「退出」
    u.set_text("lg.view", lgv.switching ? "不换了，回去" : change ? "先不改，退出" : "不登录，只查看");
    u.set_text("lg.note", lgv.switching ? "回去接着用，原来的人还登录着" : change ? "退出以后能看，不能操作；下次登录还要先改" : "只查看：能看曲线和记录、确认报警；不能开始、停止、改参数");
}

void login_hide() {
    if (!loginpg.scr || lv_screen_active() != loginpg.scr) return;
    auto it = pages.find(cur);
    if (it != pages.end() && it->second.scr) lv_screen_load(it->second.scr);
}

void umenu_show(bool open) {
    if (!open) { if (umenu.scr) lv_obj_add_flag(umenu.scr, LV_OBJ_FLAG_HIDDEN); return; }
    if (!umenu.scr) {
        umenu.scr = lv_obj_create(lv_layer_top());
        lv_obj_remove_style_all(umenu.scr);
        lv_obj_set_size(umenu.scr, W, H);
        lv_obj_add_flag(umenu.scr, LV_OBJ_FLAG_CLICKABLE);
        umenu.ui = std::make_unique<Ui>();
        umenu.ui->on_action = [this](const std::string& a) { action(a); };
        for (const PageDef& d : kPages) if (std::string(d.name) == "UserMenuDlg") { d.build(umenu.scr, *umenu.ui); lv_obj_update_layout(umenu.scr); }
    }
    if (!umenu.ui) return;
    const json usr = login_user();
    Ui& u = *umenu.ui;
    u.set_text_raw("um.name", usr.value("name", std::string()));
    const std::string role = ui::tr(role_text(usr.value("role", std::string("operator"))));
    u.set_text_raw("um.since", !lgv.menu_msg.empty() ? ui::tr(lgv.menu_msg) : lgv.since.empty() ? role : role + " · " + ui::fmt("{0} 登录", {lgv.since}));
    u.set_text_color("um.since", lgv.menu_msg.empty() ? 0x8792A0 : lgv.menu_ok ? 0x0A8A4F : 0xD64545);
    lv_obj_remove_flag(umenu.scr, LV_OBJ_FLAG_HIDDEN);
    lv_obj_move_foreground(umenu.scr);
}

// 把登录页上输到一半的东西清掉（登上了、锁屏了、注销了都要清：下一个人不该看见上一个人输的）
void login_clear() { lgv.id.clear(); lgv.pw.clear(); lgv.err.clear(); }

// 没人碰屏幕这么久就自动锁屏（毫秒）。锁屏只是把人请出去，设备照常运行
static constexpr uint32_t kIdleLockMs = 10 * 60 * 1000;
void login_idle_check() {
    if (!login_applies() || !login_user().is_object()) return;
    if (lv_display_get_inactive_time(nullptr) < kIdleLockMs) return;
    ask({{"cmd", "auth.lock"}, {"auto", true}});
    umenu_show(false);
    login_clear(); lgv.old.clear(); lgv.switching = false; lgv.view_only = false;
}

bool login_action(const std::string& a) {
    if (a == "user:menu") {
        if (!login_applies()) return true;
        // 没登录（在「只查看」里）：点右上角就是回登录页
        if (!login_user().is_object()) { lgv.view_only = false; login_clear(); refresh(); return true; }
        lgv.menu_msg.clear();
        umenu_show(true);
        return true;
    }
    if (a.rfind("um:", 0) == 0) {
        if (a == "um:close") { umenu_show(false); return true; }
        if (a == "um:pw") {
            // 改自己的密码：三次键盘一口气走完（原来的 → 新的 → 再输一遍），哪一步点了 × 就算了
            open_password_kb("原来的密码", [this](const std::string& old) {
                open_password_kb("新密码（至少 6 位）", [this, old](const std::string& n1) {
                    open_password_kb("新密码再输一遍", [this, old, n1](const std::string& n2) {
                        if (n1 != n2) { lgv.menu_msg = "两遍输的不一样，没改"; lgv.menu_ok = false; }
                        else {
                            const json r = ask({{"cmd", "auth.passwd"}, {"old", old}, {"new", n1}});
                            lgv.menu_ok = r.value("ok", false);
                            lgv.menu_msg = lgv.menu_ok ? std::string("密码改好了") : core_text(r, "error", "没改成");
                        }
                        poll();
                        if (login_user().is_object()) umenu_show(true);
                    });
                });
            });
            return true;
        }
        umenu_show(false);
        if (a == "um:switch") { lgv.switching = true; login_clear(); refresh(); return true; }
        if (a == "um:lock" || a == "um:logout") {
            ask({{"cmd", a == "um:lock" ? "auth.lock" : "auth.logout"}});
            login_clear(); lgv.old.clear(); lgv.switching = false; lgv.view_only = false;
            poll();
        }
        return true;
    }
    if (a.rfind("login:", 0) != 0) return false;
    const bool change = login_must_change();
    if (a == "login:acc") {
        if (change) open_password_kb("新密码（至少 6 位）", [this](const std::string& s) { lgv.id = s; lgv.err.clear(); refresh(); });
        else open_text_kb("账号", lgv.id, 20, [this](const std::string& s) { lgv.id = s; lgv.err.clear(); refresh(); }, true);
        return true;
    }
    if (a == "login:pw") { open_password_kb(change ? "新密码再输一遍" : "密码", [this](const std::string& s) { lgv.pw = s; lgv.err.clear(); refresh(); }); return true; }
    if (a == "login:view") {
        // 「换人」中途不换了：回去接着用，原来那个人还登录着。「改初始密码」中途不改了：只能退出去
        if (lgv.switching) lgv.switching = false;
        else { if (change) ask({{"cmd", "auth.logout"}}); lgv.view_only = true; }
        login_clear(); lgv.old.clear();
        poll();
        return true;
    }
    if (a == "login:go") {
        // 「登录」键一直是蓝的（灰着的键在触摸屏上像坏了）：哪一格还空着，点它就弹那一格的键盘
        if (lgv.id.empty()) return login_action("login:acc");
        if (lgv.pw.empty()) return login_action("login:pw");
        if (change) {
            if (lgv.id != lgv.pw) { lgv.err = ui::tr("两遍输的不一样"); lgv.pw.clear(); refresh(); return true; }
            const json r = ask({{"cmd", "auth.passwd"}, {"old", lgv.old}, {"new", lgv.id}});
            if (!r.value("ok", false)) { lgv.err = core_text(r, "error", "没改成"); lgv.pw.clear(); refresh(); return true; }
            login_clear(); lgv.old.clear();
            poll();
            return true;
        }
        const json r = ask({{"cmd", "auth.login"}, {"id", lgv.id}, {"password", lgv.pw}});
        if (!r.value("ok", false)) { lgv.err = core_text(r, "error", "登录不了"); lgv.pw.clear(); refresh(); return true; }
        // 登上了。账号要求先改密码的话，把刚才那个密码留着（改的那一下要带上），别的都清掉
        const bool must = r.contains("auth") && r["auth"]["user"].is_object() && r["auth"]["user"].value("must_change", false);
        lgv.old = must ? lgv.pw : std::string();
        const std::time_t now = std::time(nullptr); std::tm tm{};
#ifdef _WIN32
        localtime_s(&tm, &now);
#else
        localtime_r(&now, &tm);
#endif
        char b[16]; std::strftime(b, sizeof b, "%H:%M", &tm); lgv.since = b;
        login_clear(); lgv.switching = false; lgv.view_only = false;
        poll();
        return true;
    }
    return true;
}
