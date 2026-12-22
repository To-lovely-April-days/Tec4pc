// 「反应釜与安全」页和安全联锁的报警弹窗。这个文件直接嵌在 main.cpp 的 App 里面。
//
// 安全限值在控制核心里（limits.get / limits.set，存盘）。这一页显示并让操作人改其中三项：
// 釜内下限、釜内上限、变温速率上限。核心只收「在设备底线之内收紧」的值，序列运行中不收改动——
// 这两条规矩都在核心里把着，界面只是把核心不答应时说的话原样显示出来。
//
// 报警弹窗：核心里只要还有没确认的报警，不管现在在哪一页，弹窗都会出来并且关不掉，
// 一次显示一条（最早的那条），点「复位（确认）」确认这一条，还有就接着出下一条。

struct SafetyView { json lim; std::string msg; std::chrono::steady_clock::time_point asked{}; };
SafetyView sfv[2];

void safety_fetch(int ci, bool force) {
    const auto now = std::chrono::steady_clock::now();
    if (!force && sfv[ci].lim.is_object() && now - sfv[ci].asked < std::chrono::seconds(3)) return;
    sfv[ci].asked = now;
    const json r = ask({{"cmd", "limits.get"}, {"ch", ci + 1}});
    if (r.value("ok", false) && r["limits"].is_object()) sfv[ci].lim = r["limits"];
}

bool safety_action(const std::string& a) {
    if (a.rfind("sf:edit:", 0) != 0) return false;
    const int ci = channel - 1, k = a[8] - '0';
    SafetyView& v = sfv[ci];
    if (!v.lim.is_object()) return true;
    if (seq_locked(ci)) { v.msg = "序列运行中不能改安全限值"; sign_refused(v.msg, false); refresh(); return true; }
    const double lo = v.lim.value("tr_min", -40.0), hi = v.lim.value("tr_max", 180.0), rate = v.lim.value("rate_max_k_per_min", 0.0);
    static const char* field[3] = {"tr_min", "tr_max", "rate_max_k_per_min"};
    static const char* title[3] = {"釜内温度下限 Tr min", "釜内温度上限 Tr max", "变温速率上限（填 0 = 不检测）"};
    if (k < 0 || k > 2) return true;
    const double cur_v = k == 0 ? lo : k == 1 ? hi : rate;
    // 键盘的范围就按规矩给：下限只能在 −40 和现在的上限之间，上限只能在现在的下限和 180 之间
    const double kmin = k == 0 ? -40 : k == 1 ? std::ceil(lo + 1) : 0, kmax = k == 0 ? std::floor(hi - 1) : k == 1 ? 180 : 20;
    const std::string unit = k == 2 ? "℃/min" : "℃";
    open_keypad(ui::fmt("通道 {0} · {1}", {std::to_string(channel), ui::tr(title[k])}), unit, cur_v, kmin, kmax, (k == 2 ? f2(cur_v) : f1(cur_v)) + " " + unit, "—",
                [this, ci, k](double x) {
                    const json r = ask({{"cmd", "limits.set"}, {"ch", ci + 1}, {field[k], x}});
                    sfv[ci].msg = r.value("ok", false) ? "已保存" : core_text(r, "error", "没改成");
                    safety_fetch(ci, true);
                    refresh();
                }, k == 2 ? 2 : 1);
    return true;
}

void refresh_safety(Ui& u, const json& c, int ci) {
    safety_fetch(ci, false);
    SafetyView& v = sfv[ci];
    const json vs = c.value("vessel", json(""));
    u.set_text("sf.vessel", vs.is_string() && !vs.get<std::string>().empty() ? vs.get<std::string>() : "—");
    // 还没拿到限值：把几个数字清成「—」，别把设计稿里的示意值（−40.0 / 180.0）当成真的限值摆在那儿
    if (!v.lim.is_object()) {
        for (int i = 0; i < 5; i++) u.set_text("sf.v." + std::to_string(i), "—");
        u.set_text("sf.chip", "还没拿到控制核心的安全限值");
        return;
    }
    const double lo = v.lim.value("tr_min", -40.0), hi = v.lim.value("tr_max", 180.0), rate = v.lim.value("rate_max_k_per_min", 0.0);
    const std::string vals[5] = {f1(lo) + " ℃", f1(hi) + " ℃", rate > 0 ? f2(rate) + " ℃/min" : "关（不检测）",
                                 f0(v.lim.value("tj_min", -40.0)) + " … " + f0(v.lim.value("tj_max", 200.0)) + " ℃", "≤ " + f0(v.lim.value("tc_max", 45.0)) + " ℃"};
    for (int i = 0; i < 5; i++) {
        const std::string id = "sf.v." + std::to_string(i);
        u.set_text(id, vals[i]);
        // 前三行的数值外面有个框：字变长变短，框跟着走
        if (i < 3) if (lv_obj_t* box = u.box(id)) if (lv_obj_t* lb = u.label(id)) { lv_obj_update_layout(lb); lv_obj_set_width(box, lv_obj_get_width(lb) + 24 * UI_SCALE); }
    }
    u.set_text("sf.n.0", lo > -40 ? "低于此值 → 停控并报警　·　设备底线 −40 ℃　·　已收紧" : "低于此值 → 停控并报警　·　设备底线 −40 ℃");
    u.set_text("sf.n.1", hi < 180 ? "高于此值 → 停控并报警　·　设备底线 180 ℃　·　已收紧" : "高于此值 → 停控并报警　·　设备底线 180 ℃");
    u.set_text("sf.n.2", rate > 0 ? "釜内最近一分钟变温比这个快 → 停控并报警；填 0 = 关" : "点左边的框填一个值就开始盯实测斜率，填 0 = 关");
    // 冷媒温度 = 冷水机的冷却水温度（用户 2026-11-24）。只在这个通道正用 TEC 制冷时才会因为它停控：水太热，TEC 的热排不出去
    u.set_text_raw("sf.n.4", st["coolant_c"].is_number() ? ui::fmt("冷水机水温现在 {0} ℃　·　TEC 制冷时高于此值 → 停控并报警", {f1(st["coolant_c"].get<double>())})
                                                          : ui::tr("没读到冷水机水温（没接或没通上），读到以后才检测这一项"));
    const std::string tip = !v.msg.empty() ? v.msg : seq_locked(ci) ? "序列运行中不可修改" : "限值只能在设备底线之内收紧";
    u.set_text("sf.chip", tip);
    lv_obj_t* chip = u.box("sf.chip"); lv_obj_t* chip2 = u.box("sf.chip2");
    if (chip && chip2) if (lv_obj_t* lb = u.label("sf.chip")) {
        lv_obj_update_layout(lb);
        lv_obj_set_width(chip, lv_obj_get_width(lb) + 28 * UI_SCALE); lv_obj_set_x(lb, 14 * UI_SCALE);
        lv_obj_set_x(chip2, lv_obj_get_x(chip) + lv_obj_get_width(chip) + 8 * UI_SCALE);
    }
}

// ── 报警弹窗 ──
// 报警那句话和别处一样走 core_text()：核心给「原句 + 数」两件（title_t / args），
// 按原句查词表再把数填回去；老版本的核心只给填好的中文 title，那就照原样显示
std::string alarm_title(const json& a) { return core_text(a, "title", "", "args"); }

// 弹窗上的「怎么办」：光说出了什么事还不够，现场的人要知道下一步做什么
//（用户 2026-11-30：保护触发了要让人知道，还要知道怎么收场）。
// 一条报警一句整话，按稳定的 key 认（见 docs/通信协议.md 的「报警的 key」）；
// 认不出来的给一句通用的——这一行永远有字，空着的话框里会留个洞（生成出来的坐标是定死的，藏起来不会回填）
std::string alarm_fix(const std::string& key) {
    auto is = [&](const char* pre) { return key.rfind(pre, 0) == 0; };
    if (is("chiller:")) return "怎么办：检查冷水机的串口线和电源，好了再确认，重新开始降温";
    if (key == "comm:chiller") return "怎么办：检查冷水机的串口线和电源；没好之前别开降温";
    if (key == "comm:rd105") return "怎么办：检查温控器的串口线和电源，连上了再确认";
    if (key == "comm:tr" || is("sensor:tr:")) return "怎么办：检查釜内探头的插头和串口线，读得到了再确认";
    if (is("sensor:tj:")) return "怎么办：检查夹套探头的插头和接线，读得到了再确认";
    if (is("comm:stir")) return "怎么办：检查搅拌驱动器的串口线和电源，连上了再确认";
    if (is("comm:ph")) return "怎么办：检查 pH 变送器的串口线和电源，连上了再确认";
    if (key == "comm:feed") return "怎么办：检查进料系统的串口线和电源，连上了再确认";
    if (is("coolant:")) return "怎么办：等冷却水温度降下来；查冷水机转不转、水路通不通";
    if (is("ot:tj:") || is("ut:tj:")) return "怎么办：等夹套温度回到限值以内再确认，再重新开始";
    if (is("ot:") || is("ut:")) return "怎么办：等釜内温度回到限值以内再确认，再重新开始控温";
    if (is("rate:")) return "怎么办：确认后重新开始；嫌拦得紧就去「安全」页放宽上限";
    return "怎么办：情况处理完再确认；确认了也不会自己恢复控温";
}

Page aldlg;
struct AlarmView { json list = json::array(); int shown_id = -1; int count = -1; std::chrono::steady_clock::time_point asked{}; };
AlarmView alv;

void alarm_refresh() {
    const int na = st.is_object() ? st.value("alarms_unacked", 0) : 0;
    if (na <= 0) { if (aldlg.scr) lv_obj_add_flag(aldlg.scr, LV_OBJ_FLAG_HIDDEN); alv.count = 0; return; }
    if (!aldlg.scr) {
        aldlg.scr = lv_obj_create(lv_layer_top());
        lv_obj_remove_style_all(aldlg.scr);
        lv_obj_set_size(aldlg.scr, W, H);
        lv_obj_add_flag(aldlg.scr, LV_OBJ_FLAG_CLICKABLE);         // 点外面关不掉，也点不到后面
        aldlg.ui = std::make_unique<Ui>();
        aldlg.ui->on_action = [this](const std::string& a) { action(a); };
        for (const PageDef& d : kPages) if (std::string(d.name) == "AlarmDlg") { d.build(aldlg.scr, *aldlg.ui); lv_obj_update_layout(aldlg.scr); }
    }
    const auto now = std::chrono::steady_clock::now();
    if (na != alv.count || now - alv.asked > std::chrono::seconds(2)) {
        alv.asked = now; alv.count = na;
        const json r = ask({{"cmd", "alarm.list"}});
        if (r.value("ok", false) && r["alarms"].is_array()) alv.list = r["alarms"];
    }
    const json* shown = nullptr;
    for (auto& a : alv.list) if (!a.value("acked", false)) { shown = &a; break; }
    if (!shown) return;
    const bool fresh = lv_obj_has_flag(aldlg.scr, LV_OBJ_FLAG_HIDDEN);
    if (fresh) { lv_obj_remove_flag(aldlg.scr, LV_OBJ_FLAG_HIDDEN); lv_obj_move_foreground(aldlg.scr); }     // 盖在别的弹窗（键盘之类）上面
    const bool another = alv.shown_id != shown->value("id", -1);        // 确认了一条、露出下一条：图标再蹦一次，让人看出换了
    alv.shown_id = shown->value("id", -1);
    Ui& u = *aldlg.ui;
    const int ch = shown->value("ch", 1);
    // 报警记的是核心的时间，换成墙上的钟点：现在几点，减去「核心现在的时间 − 报警那一刻」
    const long long wall = static_cast<long long>(std::time(nullptr)) - static_cast<long long>(std::llround(st.value("t", 0.0) - shown->value("t", 0.0)));
    // ch = 0：整机的报警（温控器整个读不到，comm:rd105），不属于哪个通道
    if (ch >= 1 && ch <= 2)
        u.set_text_raw("al.when", na > 1 ? ui::fmt("通道 {0} · {1} · 还有 {2} 条", {std::to_string(ch), clock_text(wall), std::to_string(na - 1)})
                                          : ui::fmt("通道 {0} · {1}", {std::to_string(ch), clock_text(wall)}));
    else
        u.set_text_raw("al.when", na > 1 ? ui::fmt("整机 · {0} · 还有 {1} 条", {clock_text(wall), std::to_string(na - 1)})
                                          : ui::fmt("整机 · {0}", {clock_text(wall)}));
    // 红标题写的是「停止控温」。设备通讯中断那几条只是报警、控温照常走，照写就是骗人——
    // 所以按核心给的 stopped 换一套说法和颜色（用户 2026-11-30）。老核心没有这一项，当它是真停了
    const bool stopped = shown->value("stopped", true);
    u.set_text("al.head", stopped ? "安全联锁 · 停止控温" : "设备报警 · 控温继续");
    // 两种报警两套样子：停了的 = 红三角、暗红底、红键；没停的 = 黄三角、深蓝底、黄键（黄底上的字要用深色才看得清）
    if (u.changed("al.kind", stopped)) {
        if (lv_obj_t* ic = u.box("al.icon")) lv_image_set_src(ic, sign_img(stopped ? "danger" : "warn"));
        if (lv_obj_t* s = u.box("al.scrim")) bg(s, stopped ? 0x4A0C10 : 0x0A1424, 237);
        if (lv_obj_t* b = u.box("al.ok")) bg(b, stopped ? 0xE5484D : 0xFFC400, 255);
        u.set_text_color("al.ok", stopped ? 0xFFFFFF : 0x1B2633);
    }
    if (fresh || another) sign_fx_start(aldlg.scr, u, "al.icon", stopped ? 0xE5484D : 0xFFC400);
    u.set_text_raw("al.title", alarm_title(*shown));
    u.set_text_raw("al.action", ui::fmt("安全层已执行：{0}", {ui::tr(shown->value("action", ""))}));
    u.set_text("al.fix", alarm_fix(shown->value("key", std::string())));
    // 那颗点：情况没了才是绿的。没了结还点着绿灯，人会以为已经好了
    const bool gone = shown->value("cleared", false);
    // 字是直接浮在暗底上的，颜色要用亮的那一组（原来白卡上的深绿、深黄在这儿看不清）
    u.set_text_color("al.now", gone ? 0x7FE3A8 : 0xFFD88A);
    // 整机的报警没有哪一路的实测可摆（而且多半正是读不到），摆「好了没有」——
    // 原来这一行是空的，只剩一颗孤零零的点挂在那儿
    if (ch < 1 || ch > 2) u.set_text("al.now", gone ? "这台设备已经恢复，确认就能继续" : "这台设备现在还是读不到");
    else if (st.contains("ch")) {
        const json& c = st["ch"][ch - 1];
        u.set_text_raw("al.now", c["tr"].is_number() ? ui::fmt("现在实测：Tr {0} ℃　Tj {1} ℃", {f1(c["tr"].get<double>()), f1_or(c, "tj")})
                                                       : ui::fmt("现在实测：Tj {0} ℃", {f1_or(c, "tj")}));
    }
    u.show("al.all", na > 1);
    // 「全部确认」不在的时候，剩下那一个键挪到正中；在的时候回到设计稿里并排的位置
    if (lv_obj_t* ok = u.box("al.ok")) if (u.changed("al.ok.x", na > 1)) lv_obj_set_x(ok, na > 1 ? 648 * UI_SCALE : (W - lv_obj_get_width(ok)) / 2);
}

// ── 报警记录（点顶栏的铃、没有待确认的报警时出来）──
// 确认过的报警原来就看不到了，这里把核心手上的全列出来（没了结的全在，加上最近了结的，最多 200 条；
// 报警记录存了盘，重启以前的也在），最近的在上，一页 8 条。
Page allist;
int al2_page = 0;
static constexpr int kAl2Rows = 8;

void alarmlist_fill() {
    if (!allist.scr || lv_obj_has_flag(allist.scr, LV_OBJ_FLAG_HIDDEN)) return;
    Ui& u = *allist.ui;
    const int n = static_cast<int>(alv.list.size());
    const int page_count = std::max(1, (n + kAl2Rows - 1) / kAl2Rows);
    al2_page = std::max(0, std::min(al2_page, page_count - 1));
    u.set_text_raw("al2.sub", n == 0 ? ui::tr("还没有报过警") : ui::fmt("共 {0} 条 · 重启以前的也在", {std::to_string(n)}));
    u.set_text("al2.page", std::to_string(al2_page + 1) + " / " + std::to_string(page_count));
    // 核心给的顺序是「没确认的在前」，不是按新旧：这里按 id（报出来的先后）排一份，最近的在上
    std::vector<const json*> by_id;
    for (const json& x : alv.list) by_id.push_back(&x);
    std::stable_sort(by_id.begin(), by_id.end(), [](const json* x, const json* y) { return x->value("id", 0) < y->value("id", 0); });
    for (int i = 0; i < kAl2Rows; i++) {
        const std::string id = "al2.r." + std::to_string(i);
        const int k = n - 1 - (al2_page * kAl2Rows + i);        // 最近的在上
        u.show(id, k >= 0);
        if (k < 0) continue;
        const json& a = *by_id[k];
        // st 还没问到（刚开机就点了铃）时是空的：对空的 json 调 value() 会抛异常把界面带崩
        const double now_t = st.is_object() ? st.value("t", 0.0) : a.value("t", 0.0);
        const std::time_t w = std::time(nullptr) - static_cast<std::time_t>(std::llround(now_t - a.value("t", 0.0)));
        std::tm tm{};
#ifdef _WIN32
        localtime_s(&tm, &w);
#else
        localtime_r(&w, &tm);
#endif
        char b[32]; std::strftime(b, sizeof b, "%m-%d %H:%M:%S", &tm);
        const bool acked = a.value("acked", false);
        u.set_text(id + ".t", b);
        const int ach = a.value("ch", 1);
        u.set_text_raw(id + ".c", ach >= 1 && ach <= 2 ? ui::fmt("通道 {0}", {std::to_string(ach)}) : ui::tr("整机"));
        u.set_text_raw(id + ".n", alarm_title(a));
        u.set_text(id + ".s", acked ? "已确认" : "未确认");
        u.set_text_color(id + ".s", acked ? 0x8792A0 : 0xD64545);
    }
}

void open_alarmlist() {
    if (!allist.scr) {
        allist.scr = lv_obj_create(lv_layer_top());
        lv_obj_remove_style_all(allist.scr);
        lv_obj_set_size(allist.scr, W, H);
        lv_obj_add_flag(allist.scr, LV_OBJ_FLAG_CLICKABLE);
        allist.ui = std::make_unique<Ui>();
        allist.ui->on_action = [this](const std::string& a) { action(a); };
        for (const PageDef& d : kPages) if (std::string(d.name) == "AlarmListDlg") { d.build(allist.scr, *allist.ui); lv_obj_update_layout(allist.scr); }
    }
    const json r = ask({{"cmd", "alarm.list"}});
    if (r.value("ok", false) && r["alarms"].is_array()) alv.list = r["alarms"];
    al2_page = 0;
    lv_obj_remove_flag(allist.scr, LV_OBJ_FLAG_HIDDEN);
    lv_obj_move_foreground(allist.scr);
    alarmlist_fill();
}

bool alarm_action(const std::string& a) {
    if (a.rfind("al2:", 0) == 0) {
        if (!allist.scr) return true;
        if (a == "al2:close") lv_obj_add_flag(allist.scr, LV_OBJ_FLAG_HIDDEN);
        else { al2_page += a == "al2:next" ? 1 : -1; alarmlist_fill(); }
        return true;
    }
    if (a == "alarms") {
        // 点顶栏的铃：有没确认的就把报警弹窗叫出来；没有就看报警记录
        if (st.is_object() && st.value("alarms_unacked", 0) > 0) { alv.count = -1; alarm_refresh(); }
        else open_alarmlist();
        return true;
    }
    if (a != "al:ack" && a != "al:all") return false;
    if (a == "al:ack") ask({{"cmd", "alarm.ack"}, {"alarm_id", alv.shown_id}}); else ask({{"cmd", "alarm.ack"}, {"all", true}});
    alv.count = -1;
    poll();
    return true;
}
