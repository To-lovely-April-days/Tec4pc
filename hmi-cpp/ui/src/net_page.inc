// 「设置 → 网络」页：连车间的 WiFi，或者给有线网口写死一个 IP。
//
// 为什么要（用户 2026-11-30）：车间里不一定有路由器。没网络的时候，一根网线把设备和 PC 直接对插、
// 两头各写死一个地址就能通，不用人跑到 Windows 的网络设置里去翻。
//
// 真做事的在控制核心那边（net.* 命令，实现见 net/net_config.cpp）：这一页只负责把状态摆出来、
// 把人点的事发过去。为什么不等结果：搜一次 WiFi 三四秒、连上要十几秒，界面一等就是整块屏卡住；
// 所以发完就回来接着刷，做到哪儿了核心在 net.status 里用一句话告诉我们。

struct NetView {
    json st;                                               // net.status 回来的那一坨
    std::chrono::steady_clock::time_point asked{};
    // 人正在填的三格。还没点「用这个地址」之前只存在这儿，不发下去
    std::string ip, mask = "255.255.255.0", gw;
    bool edited = false;                                   // 动过没有：没动过就一直跟着核心报的走
    int src = -1;                                          // 0 自动获取 / 1 自己填；-1 = 还没看过核心怎么说
    std::string msg;                                       // 出错的原因，红字顶掉底下那句说明几秒
    std::chrono::steady_clock::time_point msg_at{};
    std::vector<std::string> rows;                         // 列表这五行分别是哪个网络（点「连接」要用）
    std::vector<bool> rows_saved;                          // 这一行以前连过没有（连过就不用再问密码）
};
NetView nwv;

void net_msg(const std::string& s) { nwv.msg = s; nwv.msg_at = std::chrono::steady_clock::now(); }

// 发一条 net.* 命令。核心不答应就把原因摆到底下那句话的位置；答应了就马上再问一次状态，
// 让「正在连…」立刻出来，而不是等下一个两秒
void net_cmd(const json& q) {
    const json r = ask(q);
    if (!r.value("ok", false)) net_msg(core_text(r, "error", "没做成"));
    else nwv.msg.clear();
    nwv.asked = {};
}

// 信号强弱那句话：和图标上亮几道弧是同一个挡位
const char* net_level_word(int level) {
    return level >= 3 ? "信号强" : level == 2 ? "信号还行" : level == 1 ? "信号弱" : "信号很弱";
}

bool net_action(const std::string& a) {
    if (a.rfind("nw", 0) != 0) return false;
    const json w = nwv.st.is_object() && nwv.st["wifi"].is_object() ? nwv.st["wifi"] : json::object();

    if (a == "nw:wifi") { net_cmd({{"cmd", "net.wifi"}, {"on", !w.value("on", false)}}); return true; }
    if (a == "nw:scan") { net_cmd({{"cmd", "net.scan"}}); return true; }
    if (a == "nw:disconnect") { net_cmd({{"cmd", "net.disconnect"}}); return true; }
    if (a == "nw:forget") {
        const std::string ssid = w.value("ssid", std::string());
        if (!ssid.empty()) net_cmd({{"cmd", "net.forget"}, {"ssid", ssid}});
        return true;
    }
    if (a.rfind("nw:ap", 0) == 0) {
        const size_t i = static_cast<size_t>(std::atoi(a.c_str() + 5)) - 1;
        if (i >= nwv.rows.size()) return true;             // 这一行这会儿是空的（搜到的不够五个）
        const std::string ssid = nwv.rows[i];
        // 连过的、还有不要密码的，直接连；别的先问密码
        if (i < nwv.rows_saved.size() && nwv.rows_saved[i]) { net_cmd({{"cmd", "net.connect"}, {"ssid", ssid}}); return true; }
        bool secured = true;
        if (nwv.st.is_object() && nwv.st["networks"].is_array())
            for (const json& n : nwv.st["networks"]) if (n.value("ssid", std::string()) == ssid) secured = n.value("secured", true);
        if (!secured) { net_cmd({{"cmd", "net.connect"}, {"ssid", ssid}}); return true; }
        open_text_kb(ui::fmt("「{0}」的密码", {ssid}), "", 63, [this, ssid](const std::string& s) {
            net_cmd({{"cmd", "net.connect"}, {"ssid", ssid}, {"password", s}});
            refresh();
        });
        return true;
    }
    if (a == "nw:hidden") {
        // 不广播名字的网络搜不出来：名字和密码都得人自己打
        open_text_kb("网络名字（区分大小写）", "", 32, [this](const std::string& ssid) {
            if (ssid.empty()) return;
            open_text_kb(ui::fmt("「{0}」的密码（没有密码就留空）", {ssid}), "", 63, [this, ssid](const std::string& pw) {
                net_cmd({{"cmd", "net.connect"}, {"ssid", ssid}, {"password", pw}});
                refresh();
            });
        });
        return true;
    }
    if (a == "nwsrc:0" || a == "nwsrc:1") { nwv.src = a[5] - '0'; nwv.edited = true; nwv.msg.clear(); return true; }
    if (a == "nw:ip" || a == "nw:mask" || a == "nw:gw") {
        if (nwv.src == 0) { net_msg("地址是自动拿的，先选「自己填」"); return true; }
        const bool is_ip = a == "nw:ip", is_mask = a == "nw:mask";
        const std::string title = is_ip ? "IP 地址" : is_mask ? "子网掩码" : "默认网关（不用就留空）";
        const std::string cur = is_ip ? nwv.ip : is_mask ? nwv.mask : nwv.gw;
        open_text_kb(title, cur, 15, [this, is_ip, is_mask](const std::string& s) {
            // 对不对不在这儿判：核心那边有一套（valid_ipv4 / valid_mask / 网段对不对），
            // 判两遍早晚会判得不一样。这里只管存着，点「用这个地址」时核心会说哪儿不对
            if (is_ip) nwv.ip = s; else if (is_mask) nwv.mask = s; else nwv.gw = s;
            nwv.edited = true;
            nwv.msg.clear();
            refresh();
        });
        return true;
    }
    if (a == "nw:apply") {
        if (nwv.src == 0) net_cmd({{"cmd", "net.lan"}, {"dhcp", true}});
        else net_cmd({{"cmd", "net.lan"}, {"ip", nwv.ip}, {"mask", nwv.mask}, {"gw", nwv.gw}});
        nwv.edited = false;         // 发下去了就不再压着核心报的：下一次刷新按设备上真实的来
        return true;
    }
    return false;
}

void refresh_net(Ui& u) {
    const auto now = std::chrono::steady_clock::now();
    const bool was_busy = nwv.st.is_object() && nwv.st.value("busy", false);
    // 正在做事的时候问得勤一点：人盯着屏等「连上没有」
    if (!nwv.st.is_object() || now - nwv.asked > std::chrono::milliseconds(was_busy ? 700 : 2000)) {
        nwv.asked = now;
        const json r = ask({{"cmd", "net.status"}});
        if (r.value("ok", false)) nwv.st = r;
        else if (!nwv.st.is_object()) nwv.st = json::object();
    }
    if (!nwv.msg.empty() && now - nwv.msg_at > std::chrono::seconds(8)) nwv.msg.clear();

    const json w = nwv.st["wifi"].is_object() ? nwv.st["wifi"] : json::object();
    const json l = nwv.st["lan"].is_object() ? nwv.st["lan"] : json::object();
    const bool busy = nwv.st.value("busy", false);
    const std::string doing = nwv.st.value("doing", std::string());
    const bool present = w.value("present", false), on = w.value("on", false), conn = w.value("connected", false);

    // ── WiFi 总开关 ──
    set_switch(u, "nw:wifi", on);

    // ── 上面那块：连上了是绿的，别的情况一律灰的，一句话说清楚现在是哪种 ──
    const std::string ssid = w.value("ssid", std::string());
    std::string cur_name, cur_note;
    if (conn) {
        cur_name = ssid;
        const std::string ip = w.value("ip", std::string());
        cur_note = (ip.empty() ? ui::tr("还在拿地址") : ip) + " · " + ui::tr(net_level_word(w.value("level", 0))) +
                   " · " + ui::tr("开机自动连接");
    } else if (!present) {
        cur_name = ui::tr("这台机器上没有无线网卡");
        cur_note = ui::tr("用右边的有线网口，或者插一个 USB 无线网卡");
    } else if (!on) {
        cur_name = ui::tr("无线网卡关着");
        cur_note = ui::tr("把上面那个开关打开");
    } else {
        cur_name = ui::tr("还没连上无线网络");
        cur_note = ui::tr("在下面挑一个，点「连接」");
    }
    u.set_text_raw("nw.cur.name", cur_name);
    u.set_text_raw("nw.cur.note", cur_note);
    if (u.changed("nw.cur.look", conn ? 1 : 0)) {
        if (lv_obj_t* b = u.box("nw.cur")) {
            bg(b, conn ? 0xEDF7F1 : 0xF3F6F9, 255);
            bd(b, conn ? 0xCBE7D8 : 0xE1E7EE, 255, 2 * UI_SCALE, LV_BORDER_SIDE_FULL);
        }
        u.set_text_color("nw.cur.name", conn ? 0x1F2A35 : 0x5A6675);
    }
    u.show("nw.cur.on", conn);
    u.show("nw.cur.off", !conn);
    u.show("nw.cur.tag", conn);
    u.show("nw.cur.forget", conn);
    u.show("nw.cur.dis", conn);
    u.show("nw.scan", present);
    u.show("nw.hidden", present && on);      // 没有无线网卡、或者网卡关着，这一行点了也没用

    // ── 附近的网络 ──
    // 已经连上的那个不再列一遍（它在上面那块绿的里）；只列信号最好的五个，够现场挑了
    nwv.rows.clear();
    nwv.rows_saved.clear();
    std::vector<json> list;
    if (nwv.st["networks"].is_array())
        for (const json& n : nwv.st["networks"]) {
            const std::string s = n.value("ssid", std::string());
            if (s.empty() || (conn && s == ssid)) continue;
            list.push_back(n);
        }
    for (int i = 0; i < 5; i++) {
        const std::string rid = "nw.ap" + std::to_string(i + 1);
        const bool has = static_cast<size_t>(i) < list.size();
        u.show(rid, has);
        if (!has) continue;
        const json& n = list[static_cast<size_t>(i)];
        const int level = std::max(0, std::min(3, n.value("level", 0)));
        const bool secured = n.value("secured", true), saved = n.value("saved", false);
        nwv.rows.push_back(n.value("ssid", std::string()));
        nwv.rows_saved.push_back(saved);
        // 信号那几挡是四张摞在一起的图，显出该显的那张（位置是设计稿里写死的，图自己不会变）
        for (int k = 0; k < 4; k++) u.show(rid + ".s" + std::to_string(k), k == level);
        u.show(rid + ".lk", secured);
        u.set_text_raw(rid + ".name", n.value("ssid", std::string()));
        u.set_text(rid + ".note", saved ? "连过，记着密码" : secured ? "要密码" : "没有密码");
    }
    if (!present) u.set_text("nw.scan.note", "没有无线网卡");
    else if (list.empty()) u.set_text("nw.scan.note", on ? "附近没搜到网络，点「重新搜索」试试" : "无线网卡关着，搜不了");
    else if (list.size() > 5) u.set_text_raw("nw.scan.note", ui::fmt("附近的网络（搜到 {0} 个，列信号最好的 5 个）", {std::to_string(list.size())}));
    else u.set_text("nw.scan.note", "附近的网络");

    // 底下那句话：正在做事就说在做什么，上一件事没成就说原因，都没有才是那句常驻的说明
    const std::string last_err = nwv.st.value("last_error", std::string());
    if (busy && !doing.empty()) { u.set_text_raw("nw.tip", ui::tr(doing)); u.set_text_color("nw.tip", 0x00559C); }
    else if (!last_err.empty()) { u.set_text_raw("nw.tip", ui::tr(last_err)); u.set_text_color("nw.tip", 0xD64545); }
    else {
        u.set_text("nw.tip", "点一个网络、输一次密码就连上；连过的记着密码，以后开机自己连。WiFi 掉了不影响控温和序列");
        u.set_text_color("nw.tip", 0x8792A0);
    }

    // ── 有线网口 ──
    const bool lan_present = l.value("present", false), plugged = l.value("plugged", false), dhcp = l.value("dhcp", true);
    const int look = !lan_present ? 2 : plugged ? 0 : 1;
    if (u.changed("nw.lan.look", look)) {
        if (lv_obj_t* c = u.box("nw.lan.chip")) bg(c, look == 0 ? 0xE8F7EF : 0xF0F2F5, 255);
        if (lv_obj_t* d = u.box("nw.lan.dot")) bg(d, look == 0 ? 0x2DA86A : 0xA9B7C6, 255);
        u.set_text_color("nw.lan.state", look == 0 ? 0x1E7D52 : 0x6B7A8C);
    }
    // 「没有有线网口」六个字在那个小标签里放不下（自查报出框 3 px），用四个字的
    u.set_text("nw.lan.state", look == 0 ? "网线已插好" : look == 1 ? "网线没插" : "没有网口");
    // 人没动过这几格，就一直照着设备上真实的样子显示；动过了显示人填的，直到点「用这个地址」
    if (!nwv.edited) {
        nwv.src = dhcp ? 0 : 1;
        nwv.ip = l.value("ip", std::string());
        nwv.mask = l.value("mask", std::string("255.255.255.0"));
        nwv.gw = l.value("gw", std::string());
    }
    set_radio(u, "nwsrc", 2, nwv.src < 0 ? 0 : nwv.src);
    const bool manual = nwv.src == 1;
    u.set_text_raw("nw.ip", nwv.ip.empty() ? "—" : nwv.ip);
    u.set_text_raw("nw.mask", nwv.mask.empty() ? "—" : nwv.mask);
    u.set_text_raw("nw.gw", nwv.gw.empty() ? "—" : nwv.gw);
    if (u.changed("nw.lan.manual", manual)) {
        // 自动获取的时候那三格是系统给的，改不了：底色压浅一点，人一眼看出点了也没用
        for (const char* id : {"nw.ip", "nw.mask", "nw.gw"}) {
            if (lv_obj_t* f = u.box(std::string(id) + ".f")) {
                bg(f, manual ? 0xF3F7FC : 0xF0F2F5, 255);
                bd(f, manual ? 0xC9D6E5 : 0xDDE3EA, 255, 2 * UI_SCALE, LV_BORDER_SIDE_FULL);
            }
            u.set_text_color(id, manual ? 0x1F2A35 : 0x9AA5B1);
        }
        u.set_text("nw.apply", manual ? "用这个地址" : "改成自动获取");
    }
    if (!nwv.msg.empty()) { u.set_text_raw("nw.lan.tip", ui::tr(nwv.msg)); u.set_text_color("nw.lan.tip", 0xD64545); }
    else {
        u.set_text("nw.lan.tip", "点「用这个地址」才生效，网口会断一两秒");
        u.set_text_color("nw.lan.tip", 0x8792A0);
    }
}
