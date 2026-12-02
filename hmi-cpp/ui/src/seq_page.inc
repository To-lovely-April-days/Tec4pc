// 任务序列页。这个文件直接嵌在 main.cpp 的 App 里面（只是为了不让 main.cpp 太长），不是独立的一份代码。
//
// 做法：序列以控制核心里那一份为准。进这一页、或者序列状态变了，就向核心要一次（seq.get）；
// 每改一处（加一步、删一步、改一个数）马上整份发回核心（seq.load），再要回来显示——
// 这样 PC 端和触摸屏同时在看时，两边看到的永远是同一份，也不会出现「屏上改了但没存进去」。
// 核心在序列跑着的时候不收改动，所以跑着的时候这里所有的改动键都不起作用，只给一句提示。
//
// 暂停着是另一回事（用户 2026-12-01 定的）：可以改还没开始的步骤——改参数、加、删。这时候不是改一处发一处，
// 而是先攒在屏上（SeqView::draft），底栏出「放弃修改 / 应用修改」；点「应用修改」弹一张单子把改了什么逐条列出来，
// 确认了才整份发给核心。为什么攒着：暂停中每发一次核心就记一条「改了序列」，手指头试着点两下就是两条记录；
// 而且人要先看清楚「到底改了哪几处」再让它生效，这一下之后点「继续」机器就照着做了。
// 做完的和正在做的那一步不能动（核心也会拦，见 SequenceRunner::load_refusal）。

struct SeqView {
    json steps = json::array();
    int sel = 0;                // 参数区现在显示的是第几步
    std::string key;            // 上次向核心要步骤时的「状态 / 步数」，变了就重新要
    std::string msg;            // 核心不答应时给的那句话，显示在左下角
    std::string name;           // 这条序列的名字（新建时起的，或者装进来的配方名）；空着就在开始时按日期时间自动起
    // 暂停着改序列用的三样：
    json base = json::array();  // 核心里现在那一份（最近一次要回来的）。屏上改的和它比，才知道改了哪几处
    bool draft = false;         // 屏上有还没发给核心的改动
    std::string reason;         // 「应用修改」单子上填的修改原因（选填）
};
SeqView sv[2];

static constexpr int kParts = 8;
struct SeqParts { bool built = false; lv_obj_t* scr[kParts] = {}; std::unique_ptr<Ui> ui[kParts]; lv_obj_t* arc[6] = {}; };
std::map<std::string, SeqParts> seq_parts;      // 通道 1、通道 2 各有一页，各带一套参数区
Page stepdlg;
Page sedlg;                     // 「应用对序列的修改」那张单子
int step_slot = -1;             // 步骤类型弹窗是给哪一步选的；-1 = 在末尾加一步

static const char* kind_title(const std::string& k) {
    return k == "reactor" ? "Tr 釜内温度" : k == "jacket" ? "Tj 夹套温度" : k == "reflux" ? "蒸回流" : k == "crystal" ? "结晶"
         : k == "stir" ? "搅拌转速" : k == "wait" ? "等待" : k == "dose" ? "加料" : "暂停确认";
}
// 参数区一共 8 块，按步骤类型挑一块显示。加料按「加入方式」分两块：pH 反馈要填的东西和另外两种完全不一样
static int part_of(const json& s) {
    const std::string k = s.value("kind", "wait");
    if (k == "reactor" || k == "jacket") return 0;
    if (k == "reflux") return 1;
    if (k == "wait") return 2;
    if (k == "stir") return 3;
    if (k == "dose") return s.contains("dose") && s["dose"].value("mode", "rate") == "ph_hold" ? 5 : 4;
    if (k == "crystal") return 6;
    return 7;
}
static std::string dur_text(double m) {
    const long t = static_cast<long>(m + 0.5);
    char b[48];
    if (t >= 60) std::snprintf(b, sizeof b, "%ld h %02ld min", t / 60, t % 60); else std::snprintf(b, sizeof b, "%ld min", t);
    return b;
}
// 这一步大概要多久（分钟）。「尽快」到温的步骤事先算不出来，按 0 计，所以总时长前面写的是「约」
static double step_minutes(const json& s) {
    const std::string k = s.value("kind", "");
    if (k == "reactor" || k == "jacket") return s.value("arrive", "fast") == "duration" ? s.value("duration_min", 0.0) : 0.0;
    if (k == "reflux" || k == "wait") return s.value("minutes", 0.0);
    if (k == "crystal") { double m = 0; if (s.contains("profile")) for (auto& g : s["profile"]) m += g.value("minutes", 0.0); return m; }
    if (k == "dose" && s.contains("dose")) {
        const json& d = s["dose"]; const std::string md = d.value("mode", "rate");
        if (md == "ph_hold") return d.value("hold_min", 0.0);
        if (md == "rate" && d.value("rate_ml_min", 0.0) > 0) return d.value("volume_ml", 0.0) / d.value("rate_ml_min", 1.0);
    }
    return 0.0;
}
// 步骤格里的三行字：类型、做什么、怎么做（直接翻译好交出去：任务序列页、配方库、方案总览三处都直接写上屏）
static void step_lines(const json& s, std::string& k, std::string& a, std::string& d) {
    const std::string kind = s.value("kind", "wait");
    a.clear(); d.clear();
    if (kind == "reactor" || kind == "jacket") {
        k = kind == "reactor" ? "Tr" : "Tj";
        a = ui::fmt("到 {0} ℃", {f1(s.value("target", 0.0))});
        const std::string ar = s.value("arrive", "fast");
        d = ar == "rate" ? f2(s.value("rate_k_per_min", 0.0)) + " ℃/min" : ar == "duration" ? ui::fmt("按时长 {0}", {dur_text(s.value("duration_min", 0.0))}) : ui::tr("尽快");
    } else if (kind == "reflux") { k = ui::tr("回流"); a = ui::fmt("夹套高 {0} K", {f1(s.value("delta_k", 8.0))}); d = dur_text(s.value("minutes", 0.0)); }
    else if (kind == "wait") { k = "Wait"; a = ui::tr("保持现状"); d = dur_text(s.value("minutes", 0.0)); }
    else if (kind == "stir") { k = "R"; a = f0(s.value("stir_rpm", 0.0)) + " rpm"; }
    else if (kind == "crystal") {
        k = ui::tr("结晶");
        const int n = s.contains("profile") ? static_cast<int>(s["profile"].size()) : 0;
        a = ui::fmt("{0} 段", {std::to_string(n)}); d = dur_text(step_minutes(s));
    } else if (kind == "dose") {
        k = ui::tr("加料");
        const json d0 = s.value("dose", json::object()); const std::string md = d0.value("mode", "rate");
        if (md == "ph_hold") { a = "pH " + f2(d0.value("ph_target", 7.0)) + " ± " + f2(d0.value("ph_band", 0.2)); d = ui::fmt("维持 {0}", {dur_text(d0.value("hold_min", 0.0))}); }
        else { a = f1(d0.value("volume_ml", 0.0)) + " mL"; d = md == "rate" ? f2(d0.value("rate_ml_min", 0.0)) + " mL/min" : ui::tr("一次加入"); }
    } else { k = ui::tr("暂停"); a = ui::tr("等人确认"); }
}

bool seq_locked(int ci) const {
    if (!st.is_object() || !st.contains("ch")) return false;
    const std::string qs = st["ch"][ci]["seq"].value("state", "idle");
    // 暂停中也算「这一炉还在进行」：步骤不许改，页脚还是那几个键（用户 2026-11-29 要的暂停 / 继续）
    return qs == "running" || qs == "waiting_confirm" || qs == "paused";
}
// 下面三个问的都是核心报上来的状态。seq_locked 是「这一炉还在进行」（暂停也算），别的页面拿它挡着不让动；
// 任务序列页自己要分得更细：跑着（一处都不许改）还是暂停着（后面的步骤许改）
bool seq_running(int ci) const {
    if (!st.is_object() || !st.contains("ch")) return false;
    const std::string qs = st["ch"][ci]["seq"].value("state", "idle");
    return qs == "running" || qs == "waiting_confirm";
}
bool seq_paused(int ci) const { return st.is_object() && st.contains("ch") && st["ch"][ci]["seq"].value("state", "idle") == "paused"; }
int seq_index(int ci) const { return st.is_object() && st.contains("ch") ? st["ch"][ci]["seq"].value("index", 0) : 0; }
// 第 target 步（从 0 数）现在改不改得了；改得了是空的，改不了给一句话
std::string seq_edit_refusal(int ci, int target) const {
    if (seq_running(ci)) return "序列正在运行，先暂停再改";
    if (seq_paused(ci) && target <= seq_index(ci)) return "这一步已经做完或正在做，不能改；只能改后面还没开始的";
    return "";
}
// 一步写成一行字（「加料 5.0 mL，1.20 mL/min」），「应用修改」单子和「原来：……」用
static std::string step_brief(const json& s) {
    std::string k, a, d;
    step_lines(s, k, a, d);
    return k + (a.empty() ? "" : " " + a) + (d.empty() ? "" : "，" + d);
}
// 屏上攒着的和核心里的那一份差在哪几步（只看还没开始的；idx = 正在做的那一步）
std::vector<int> seq_changed(int ci, int idx) const {
    std::vector<int> out;
    const SeqView& v = sv[ci];
    const int n = static_cast<int>(std::max(v.steps.size(), v.base.size()));
    for (int i = idx + 1; i < n; i++) {
        const bool was = i < static_cast<int>(v.base.size()), now = i < static_cast<int>(v.steps.size());
        if (was != now || v.steps[i] != v.base[i]) out.push_back(i);
    }
    return out;
}
void seq_fetch(int ci) {
    const json g = ask({{"cmd", "seq.get"}, {"ch", ci + 1}});
    if (g.value("ok", false) && g["steps"].is_array()) sv[ci].steps = g["steps"];
    sv[ci].base = sv[ci].steps; sv[ci].draft = false;      // 重新要回来了：屏上攒着的（如果有）作废，以核心的为准
    const int n = static_cast<int>(sv[ci].steps.size());
    sv[ci].sel = std::max(0, std::min(sv[ci].sel, n - 1));
}
// 把改好的步骤整份交给核心；核心不收（比如序列已经开始）就把它的话显示出来
void seq_push(int ci) {
    // 暂停着：先攒在屏上，不发（为什么见文件头）。改回了原样就不算有改动
    if (seq_paused(ci)) {
        SeqView& v = sv[ci];
        v.draft = v.steps != v.base; v.msg.clear();
        v.sel = std::max(0, std::min(v.sel, static_cast<int>(v.steps.size()) - 1));      // 删了最后一步的话，参数区退到前一步
        refresh();
        return;
    }
    const json r = ask({{"cmd", "seq.load"}, {"ch", ci + 1}, {"steps", sv[ci].steps}});
    sv[ci].msg = r.value("ok", false) ? "" : core_text(r, "error", "没存进去");
    seq_fetch(ci);
    sv[ci].key.clear();
    poll();
}

void open_stepdlg(int slot, const std::string& title) {
    if (!stepdlg.scr) {
        stepdlg.scr = lv_obj_create(lv_layer_top());
        lv_obj_remove_style_all(stepdlg.scr);
        lv_obj_set_size(stepdlg.scr, W, H);
        lv_obj_add_flag(stepdlg.scr, LV_OBJ_FLAG_CLICKABLE);
        stepdlg.ui = std::make_unique<Ui>();
        stepdlg.ui->on_action = [this](const std::string& a) { action(a); };
        for (const PageDef& d : kPages) if (std::string(d.name) == "StepDlg") { d.build(stepdlg.scr, *stepdlg.ui); lv_obj_update_layout(stepdlg.scr); }
    }
    step_slot = slot;
    stepdlg.ui->set_text("st.title", title);
    lv_obj_remove_flag(stepdlg.scr, LV_OBJ_FLAG_HIDDEN);
}

// 「应用对序列的修改」那张单子：把屏上攒着的改动逐条列出来（最多 5 条：6 步里至少有一步是正在做的），确认了才发给核心。
// 条数不一定，下半截（原因、按钮）跟着往上收，单子也跟着矮下去——不然只改一处时中间空着一大块
void seqedit_fill(int ci) {
    if (!sedlg.ui || !sedlg.scr) return;
    Ui& u = *sedlg.ui;
    const SeqView& v = sv[ci];
    const int idx = seq_index(ci);
    const std::vector<int> ch = seq_changed(ci, idx);
    u.set_text_raw("se.sub", ui::fmt("通道 {0} · 暂停在第 {1} 步", {std::to_string(ci + 1), std::to_string(idx + 1)}));
    for (int r = 0; r < 5; r++) {
        const std::string id = "se.r." + std::to_string(r);
        const bool on = r < static_cast<int>(ch.size());
        u.show(id, on);
        if (!on) continue;
        const int i = ch[r];
        const bool was = i < static_cast<int>(v.base.size()), now = i < static_cast<int>(v.steps.size());
        const int kind = was && now ? 0 : now ? 1 : 2;          // 0 改  1 新增  2 删
        u.set_text(id + ".tag", kind == 0 ? "改" : kind == 1 ? "新增" : "删");
        if (lv_obj_t* t = u.box(id + ".tag")) bg(t, kind == 0 ? 0xFFF1E0 : kind == 1 ? 0xE2F6EC : 0xFDECEC, 255);
        u.set_text_color(id + ".tag", kind == 0 ? 0xB25E00 : kind == 1 ? 0x0A8A4F : 0xD64545);
        u.set_text_raw(id + ".no", ui::fmt("第 {0} 步", {std::to_string(i + 1)}));
        u.set_text_raw(id + ".new", step_brief(now ? v.steps[i] : v.base[i]));
        u.set_text_raw(id + ".old", kind == 0 ? ui::fmt("原来：{0}", {step_brief(v.base[i])}) : ui::tr(kind == 1 ? "原来没有这一步" : "这一步不做了"));
    }
    u.set_text_raw("se.reason", v.reason.empty() ? ui::tr("点这里写一句（可以不写）") : v.reason);
    u.set_text_color("se.reason", v.reason.empty() ? 0xA9B4C0 : 0x1F2A35);
    static int low_y = -1, dlg_y = 0, dlg_h = 0;
    lv_obj_t* low = u.box("se.low"); lv_obj_t* dlg = u.box("se.dlg");
    if (low && dlg) {
        if (low_y < 0) { low_y = lv_obj_get_y(low); dlg_y = lv_obj_get_y(dlg); dlg_h = lv_obj_get_height(dlg); }
        const int cut = (5 - static_cast<int>(std::min<size_t>(5, ch.size()))) * 52 * UI_SCALE;
        lv_obj_set_y(low, low_y - cut);
        lv_obj_set_height(dlg, dlg_h - cut);
        lv_obj_set_y(dlg, dlg_y + cut / 2);
    }
}
void seqedit_open(int ci) {
    if (!sedlg.scr) {
        sedlg.scr = lv_obj_create(lv_layer_top());
        lv_obj_remove_style_all(sedlg.scr);
        lv_obj_set_size(sedlg.scr, W, H);
        lv_obj_add_flag(sedlg.scr, LV_OBJ_FLAG_CLICKABLE);      // 点单子外面不关：要么确认，要么取消
        sedlg.ui = std::make_unique<Ui>();
        sedlg.ui->on_action = [this](const std::string& a) { action(a); };
        for (const PageDef& d : kPages) if (std::string(d.name) == "SeqEditDlg") { d.build(sedlg.scr, *sedlg.ui); lv_obj_update_layout(sedlg.scr); }
    }
    seqedit_fill(ci);
    lv_obj_remove_flag(sedlg.scr, LV_OBJ_FLAG_HIDDEN);
    lv_obj_move_foreground(sedlg.scr);
}

// 新加一步时先给一组能直接跑的数，用户再改；不给全的那些由核心补缺省值
static json default_step(int kind) {
    static const char* names[] = {"reactor", "jacket", "reflux", "crystal", "stir", "wait", "dose", "pause"};      // 和步骤类型弹窗里八个键的顺序一致
    json s = {{"kind", names[kind]}};
    switch (kind) {
        case 0: case 1: s["target"] = 25.0; s["arrive"] = "fast"; s["stir_rpm"] = -1.0; break;
        case 2: s["delta_k"] = 8.0; s["minutes"] = 60.0; s["stir_rpm"] = -1.0; break;
        case 3: s["profile"] = json::array({{{"target", 20.0}, {"minutes", 60.0}}}); s["stir_rpm"] = -1.0; break;
        case 4: s["stir_rpm"] = 300.0; break;
        case 5: s["minutes"] = 30.0; break;
        case 6: s["dose"] = {{"pump", 1}, {"mode", "rate"}, {"volume_ml", 10.0}, {"rate_ml_min", 1.0}}; break;
        default: s["message"] = ""; break;
    }
    return s;
}

// 参数区里能点开数字键盘的那些格子：点的是哪一格 → 改步骤里的哪个数、范围多少、几位小数
struct SeqField { const char* key; const char* where; const char* name; const char* title; const char* unit; double lo, hi; int dec; };
bool seq_edit_field(int ci, const std::string& key) {
    SeqView& v = sv[ci];
    if (v.steps.empty()) return true;
    json& s = v.steps[v.sel];
    const std::string kind = s.value("kind", "");
    const bool by_time = s.value("arrive", "fast") == "duration";
    const SeqField F[] = {
        {"target", "", "target", kind == "jacket" ? "目标 Tj" : "目标 Tr", "℃", -40, kind == "jacket" ? 200.0 : 180.0, 1},
        {"arr", "", by_time ? "duration_min" : "rate_k_per_min", by_time ? "到达用时" : "升降温速率", by_time ? "min" : "℃/min", by_time ? 1.0 : 0.01, by_time ? 600.0 : 20.0, by_time ? 0 : 2},
        {"stir", "", "stir_rpm", "搅拌转速", "rpm", 0, 1000, 0},
        {"delta", "", "delta_k", "夹套比釜内高", "K", 1, 30, 1},
        {"minutes", "", "minutes", "时长", "min", 1, 600, 0},
        {"volume", "dose", "volume_ml", "加料体积", "mL", 0.1, 500, 1},
        {"rate", "dose", "rate_ml_min", "流量", "mL/min", 0.01, 50, 2},
        {"ph", "dose", "ph_target", "目标 pH", "pH", 0, 14, 2},
        {"band", "dose", "ph_band", "死区", "pH", 0.05, 2, 2},
        {"maxrate", "dose", "max_rate_ml_min", "最大流量", "mL/min", 0.01, 50, 2},
        {"maxvol", "dose", "max_volume_ml", "最大总量", "mL", 0.1, 500, 1},
        {"hold", "dose", "hold_min", "维持时长", "min", 1, 600, 0},
    };
    for (const SeqField& f : F) {
        if (key != f.key) continue;
        const std::string where = f.where, name = f.name;
        const json& from = where.empty() ? s : s[where];
        const double curv = std::max(0.0, from.value(name, 0.0)) ;
        const double shown = name == "target" ? from.value(name, 0.0) : curv;
        char last[48]; std::snprintf(last, sizeof last, "%.*f %s", f.dec, shown, f.unit);
        const int idx = v.sel;
        open_keypad(ui::fmt("第 {0} 步 · {1}", {std::to_string(idx + 1), ui::tr(f.title)}), f.unit, shown, f.lo, f.hi, last, "—",
                    [this, ci, idx, where, name](double x) {
                        SeqView& w = sv[ci];
                        if (idx >= static_cast<int>(w.steps.size())) return;
                        if (where.empty()) w.steps[idx][name] = x; else w.steps[idx][where][name] = x;
                        seq_push(ci);
                    }, f.dec);
        return true;
    }
    return false;
}

bool seq_action(const std::string& a) {
    const int ci = channel - 1;
    SeqView& v = sv[ci];
    const bool edit = a.rfind("sq:add", 0) == 0 || a.rfind("det:", 0) == 0 || a.rfind("st:pick:", 0) == 0 || a.rfind("f:", 0) == 0 || a.rfind("sarr:", 0) == 0
                   || a.rfind("pump:", 0) == 0 || a.rfind("way:", 0) == 0 || a == "sync" || a == "seq:clear" || a == "seq:new";
    const int n = static_cast<int>(v.steps.size());
    if (edit) {
        // 这一下动的是第几步：加一步是最后面那一格；换类型弹窗里选定的是 step_slot（-1 = 加在最后）；其余都是参数区正显示的那一步
        const int target = a == "sq:add" ? n : a.rfind("st:pick:", 0) == 0 ? (step_slot >= 0 && step_slot < n ? step_slot : n) : v.sel;
        std::string why = seq_edit_refusal(ci, target);
        // 清空、新建是把整条换掉，连做完的那几步也没了，暂停着不行
        if (why.empty() && seq_paused(ci) && (a == "seq:clear" || a == "seq:new")) why = "暂停着不能清空或新建；要重来先结束序列";
        if (!why.empty()) { v.msg = why; sign_refused(why, false); refresh(); return true; }
    }
    if (a == "seq:discard") { v.steps = v.base; v.draft = false; v.msg.clear(); v.sel = std::max(0, std::min(v.sel, static_cast<int>(v.steps.size()) - 1)); refresh(); return true; }
    if (a == "seq:apply") { if (v.draft && seq_paused(ci)) seqedit_open(ci); return true; }
    if (a == "se:cancel") { if (sedlg.scr) lv_obj_add_flag(sedlg.scr, LV_OBJ_FLAG_HIDDEN); return true; }
    if (a == "se:reason") {
        open_text_kb("修改原因（选填）", v.reason, 30, [this, ci](const std::string& t) { sv[ci].reason = t; seqedit_fill(ci); });
        return true;
    }
    if (a == "se:ok") {
        json q = {{"cmd", "seq.load"}, {"ch", ci + 1}, {"steps", v.steps}};
        if (!v.reason.empty()) q["reason"] = v.reason;
        const json r = ask(q);
        if (sedlg.scr) lv_obj_add_flag(sedlg.scr, LV_OBJ_FLAG_HIDDEN);
        // 核心不收（比如哪个数出了安全限值）：单子收起来，它的话显示在底栏；屏上攒着的不丢，改对了再点一次
        if (!r.value("ok", false)) { v.msg = core_text(r, "error", "没存进去"); sign_refused(v.msg); refresh(); return true; }
        v.reason.clear(); v.msg.clear();
        seq_fetch(ci); v.key.clear(); poll();
        sign_done("修改已应用", "已记入这一炉的记录");
        return true;
    }
    if (a.rfind("sq:sel:", 0) == 0) { const int i = a[7] - '0'; if (i < n) v.sel = i; refresh(); return true; }
    if (a == "sq:add") { if (n < 6) open_stepdlg(-1, ui::fmt("第 {0} 步做什么？", {std::to_string(n + 1)})); return true; }
    if (a == "det:type") { if (n > 0) open_stepdlg(v.sel, ui::fmt("第 {0} 步换成什么？", {std::to_string(v.sel + 1)})); return true; }
    if (a == "det:del") { if (n > 0) { v.steps.erase(v.sel); seq_push(ci); } return true; }
    if (a == "st:close") { if (stepdlg.scr) lv_obj_add_flag(stepdlg.scr, LV_OBJ_FLAG_HIDDEN); return true; }
    if (a.rfind("st:pick:", 0) == 0) {
        const json s = default_step(std::max(0, std::min(7, a[8] - '0')));
        if (step_slot >= 0 && step_slot < n) { v.steps[step_slot] = s; v.sel = step_slot; }
        else if (n < 6) { v.steps.push_back(s); v.sel = n; }
        if (stepdlg.scr) lv_obj_add_flag(stepdlg.scr, LV_OBJ_FLAG_HIDDEN);
        seq_push(ci);
        return true;
    }
    if (a == "f:liquid" && n > 0) {
        const int idx = v.sel;
        open_text_kb(ui::fmt("第 {0} 步 · 加的是什么料液", {std::to_string(idx + 1)}), v.steps[idx].value("dose", json::object()).value("liquid", ""), 12,
                     [this, ci, idx](const std::string& s) { SeqView& w = sv[ci]; if (idx < static_cast<int>(w.steps.size())) { w.steps[idx]["dose"]["liquid"] = s; seq_push(ci); } });
        return true;
    }
    if (a == "f:msg" && n > 0) {
        const int idx = v.sel;
        open_text_kb(ui::fmt("第 {0} 步 · 停下来时给操作人看的提示", {std::to_string(idx + 1)}), v.steps[idx].value("message", ""), 24,
                     [this, ci, idx](const std::string& s) { SeqView& w = sv[ci]; if (idx < static_cast<int>(w.steps.size())) { w.steps[idx]["message"] = s; seq_push(ci); } });
        return true;
    }
    if (a == "f:stir:keep") {
        // 温度类步骤的搅拌改回「不变」（沿用上一步的转速）；单独的「搅拌转速」步骤没有这个键
        if (n > 0 && v.steps[v.sel].value("kind", "") != "stir") { v.steps[v.sel]["stir_rpm"] = -1.0; seq_push(ci); }
        return true;
    }
    if (a.rfind("f:", 0) == 0) return seq_edit_field(ci, a.substr(2));
    if (a.rfind("sarr:", 0) == 0 && n > 0) {
        json& s = v.steps[v.sel];
        const int k = a[5] - '0';
        s["arrive"] = k == 1 ? "rate" : k == 2 ? "duration" : "fast";
        // 第一次切到「按速率 / 按时长」时那个数还是 0，先给一个能用的，用户再点开改
        if (k == 1 && s.value("rate_k_per_min", 0.0) <= 0) s["rate_k_per_min"] = 1.0;
        if (k == 2 && s.value("duration_min", 0.0) <= 0) s["duration_min"] = 30.0;
        seq_push(ci);
        return true;
    }
    if ((a.rfind("pump:", 0) == 0 || a.rfind("way:", 0) == 0 || a == "sync") && n > 0) {
        json& d = v.steps[v.sel]["dose"];
        if (!d.is_object()) d = json::object();
        if (a.rfind("pump:", 0) == 0) d["pump"] = a[5] - '0' + 1;
        else if (a == "sync") d["sync_with_temp"] = !d.value("sync_with_temp", true);
        else { static const char* modes[] = {"at_once", "rate", "ph_hold"}; d["mode"] = modes[std::max(0, std::min(2, a[4] - '0'))]; }
        seq_push(ci);
        return true;
    }
    if (a == "seq:clear") { v.steps = json::array(); v.sel = 0; seq_push(ci); return true; }
    if (a == "seq:new") {
        // 新建：先起名字，确定后清空步骤从头编。点 × 取消就什么都不动
        open_text_kb("给新序列起个名字", "", 30, [this, ci](const std::string& s) { SeqView& w = sv[ci]; w.name = s; w.steps = json::array(); w.sel = 0; seq_push(ci); });
        return true;
    }
    if (a == "seq:start") {
        // 这一炉的名字：有起好的序列名就用它，没有就按日期时间自动起
        const std::time_t now = std::time(nullptr); std::tm tm{};
#ifdef _WIN32
        localtime_s(&tm, &now);
#else
        localtime_r(&now, &tm);
#endif
        char b[48]; std::strftime(b, sizeof b, "序列 %m-%d %H:%M", &tm);
        const json r = ask({{"cmd", "seq.start"}, {"ch", channel}, {"name", v.name.empty() ? std::string(b) : v.name}});
        v.msg = r.value("ok", false) ? "" : core_text(r, "error", "开始不了");
        sign_refused(v.msg);
        poll();
        return true;
    }
    if (a == "seq:confirm") { ask({{"cmd", "seq.confirm"}, {"ch", channel}}); poll(); return true; }
    // 暂停 / 继续是同一个键：照现在的状态决定下哪一条
    if (a == "seq:pause") {
        const bool paused = st.is_object() && st.contains("ch") && st["ch"][ci]["seq"].value("state", "idle") == "paused";
        // 有改动还攒在屏上就不让「继续」：继续了机器照的是核心里那一份，屏上画的却是改过的，两边对不上
        if (paused && v.draft) { v.msg = "有改动还没生效：先「应用修改」或「放弃修改」，再继续"; sign_refused(v.msg, false); refresh(); return true; }
        const json r = ask({{"cmd", paused ? "seq.resume" : "seq.pause"}, {"ch", channel}});
        v.msg = r.value("ok", false) ? "" : core_text(r, "error", paused ? "继续不了" : "暂停不了");
        sign_refused(v.msg);
        poll();
        return true;
    }
    return false;
}

// 「暂停」圆键里那张图在设计稿里叫什么名字：换成「继续」的三角以后还要换得回来。
// 用到的时候抄一次，不写死文件名（那种名字跟着设计稿里元素的顺序走，别人加个元素就指错了）。
// 按页面分开记：通道 1 和通道 2 是两张设计稿，出的图不是同一个文件
std::map<std::string, std::string> pause_icon_src;

// 一组圆点单选按实际的字长重新排一遍，排不下就把这一栏放宽、后面几栏整体往右让。
// 为什么要这个：设计稿里这一行是「一栏挨一栏」排的，翻成绝对坐标以后每一栏多宽就钉死了。
// 中文「泵 2」换成英文「Pump 2」长出一截，栏不跟着宽，字就伸到隔壁「加入方式」那一栏的圆点上
// （2026-12-02 现场英文界面）。ui_kit 里按钮跟着字长的那套只会在一栏之内推，栏本身它不动。
// 选项之间留多宽照设计稿（22 px）；字离圆点多远读的是设计稿里那个位置，不另外定数。
// 照设计稿的位置本来就摆得下的（中文，还有字短的外文）一个像素都不动：先量，摆不下才重排
static void radio_reflow(Ui& u, const std::string& group, int n) {
    const int gap = 22 * UI_SCALE;
    std::vector<lv_obj_t*> box, lab;
    for (int i = 0; i < n; i++) {
        const std::string id = "rg." + group + "." + std::to_string(i);
        lv_obj_t* b = u.box(id); lv_obj_t* l = u.label(id);
        if (!b || !l) return;
        box.push_back(b); lab.push_back(l);
    }
    lv_obj_t* row = lv_obj_get_parent(box[0]);
    if (!row) return;
    bool fits = true;
    for (int i = 0; i < n && fits; i++) {
        const int right = lv_obj_get_style_x(box[i], 0) + lv_obj_get_style_x(lab[i], 0) + label_w(lab[i]);
        // 前面几个：字不能挨到下一个选项的圆点（留出设计稿里那个空当的一小半）；最后一个：字不能出这一栏
        fits = i + 1 < n ? right + gap / 3 <= lv_obj_get_style_x(box[i + 1], 0) : right <= lv_obj_get_style_width(row, 0);
    }
    if (fits) return;
    int x = 0;
    for (int i = 0; i < n; i++) {
        const int w = lv_obj_get_style_x(lab[i], 0) + label_w(lab[i]) + 2 * UI_SCALE;
        lv_obj_set_x(box[i], x); lv_obj_set_width(box[i], w);
        x += w + gap;
    }
    lv_obj_t* col = row ? lv_obj_get_parent(row) : nullptr;
    lv_obj_t* line = col ? lv_obj_get_parent(col) : nullptr;
    if (!line) return;
    const int grow = (x - gap) - lv_obj_get_style_width(row, 0);
    if (grow <= 0) return;
    const int cx = lv_obj_get_style_x(col, 0);
    lv_obj_set_width(row, lv_obj_get_style_width(row, 0) + grow);
    lv_obj_set_width(col, lv_obj_get_style_width(col, 0) + grow);
    for (uint32_t i = 0; i < lv_obj_get_child_count(line); i++) {
        lv_obj_t* c = lv_obj_get_child(line, i);
        if (c != col && lv_obj_get_style_x(c, 0) > cx) lv_obj_set_x(c, lv_obj_get_style_x(c, 0) + grow);
    }
}

void seq_build_parts(const std::string& page, Ui& u, lv_obj_t* scr) {
    SeqParts& P = seq_parts[page];
    if (P.built) return;
    P.built = true;
    static const char* names[kParts] = {"SeqTempPart", "SeqRefluxPart", "SeqWaitPart", "SeqStirPart", "SeqDosePart", "SeqPhPart", "SeqCryPart", "SeqPausePart"};
    for (int p = 0; p < kParts; p++) {
        // 每块参数区放进一个和屏幕一样大的透明容器里：生成的代码是按整屏坐标摆的，藏 / 显只要动这个容器
        P.scr[p] = lv_obj_create(scr);
        lv_obj_remove_style_all(P.scr[p]);
        lv_obj_set_size(P.scr[p], W, H);
        lv_obj_remove_flag(P.scr[p], static_cast<lv_obj_flag_t>(LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE));
        lv_obj_add_flag(P.scr[p], LV_OBJ_FLAG_HIDDEN);
        P.ui[p] = std::make_unique<Ui>();
        P.ui[p]->on_action = [this](const std::string& a) { action(a); };
        for (const PageDef& d : kPages) if (std::string(d.name) == names[p]) {
            d.build(P.scr[p], *P.ui[p]);
            // 加料那两块：泵和加入方式两组单选按字长排好，再量别的（下面同步开关那段要用排好以后的位置）
            radio_reflow(*P.ui[p], "pump", 2); radio_reflow(*P.ui[p], "way", 3);
            lv_obj_update_layout(P.scr[p]);
        }
        if (lv_obj_t* sw = P.ui[p]->box("sw.sync")) if (lv_obj_t* par = lv_obj_get_parent(sw)) if (lv_obj_get_child_count(par) > 0) {
            const int sx = label_w(lv_obj_get_child(par, 0)) + 10 * UI_SCALE;
            if (sx > lv_obj_get_x(sw)) {
                const int right = lv_obj_get_x(lv_obj_get_parent(par)) + lv_obj_get_width(par);
                lv_obj_set_x(sw, sx); lv_obj_set_width(par, sx + 54 * UI_SCALE);
                // 保持整颗开关不越过参数卡右边缘
                if (lv_obj_t* col = lv_obj_get_parent(par)) if (lv_obj_get_x(col) + sx + 54 * UI_SCALE > 1184 * UI_SCALE)
                    lv_obj_set_x(col, std::max(right - (sx + 54 * UI_SCALE), 984 * UI_SCALE));
            }
        }
    }
    // 当前步外圈那道跟着进度走的蓝弧：设计稿里画不出「会动的弧」，这里用 LVGL 的弧形控件叠在那个圆上
    for (int i = 0; i < 6; i++) {
        lv_obj_t* box = u.box("sq." + std::to_string(i) + ".now");
        if (!box) continue;
        const int bw = 5 * UI_SCALE, w = lv_obj_get_width(box);
        lv_obj_t* arc = lv_arc_create(box);
        lv_obj_remove_style_all(arc);
        lv_obj_set_size(arc, w, w);
        lv_obj_set_pos(arc, -bw, -bw);            // 子元素的位置是从边框里面算起的，往回挪一个边框宽才和外圈重合
        lv_obj_remove_flag(arc, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_set_style_arc_opa(arc, 0, LV_PART_MAIN);
        lv_obj_set_style_arc_width(arc, bw, LV_PART_INDICATOR);
        lv_obj_set_style_arc_color(arc, lv_color_hex(0x00559C), LV_PART_INDICATOR);
        lv_obj_set_style_arc_rounded(arc, true, LV_PART_INDICATOR);
        lv_arc_set_rotation(arc, 270);
        lv_arc_set_bg_angles(arc, 0, 360);
        lv_arc_set_range(arc, 0, 100);
        P.arc[i] = arc;
    }
}

// pmode：暂停着改序列时这一步是什么情况。0 = 平常；1 = 做完了或正在做（带锁，不能改）；2 = 改过还没生效；3 = 新加的还没生效。
// was = 改过的那一步原来是什么样（pmode 2 时写在右上角）
void seq_fill_part(Ui& d, const json& s, int i, int state, double elapsed_s, int pmode = 0, const std::string& was = std::string()) {
    const std::string kind = s.value("kind", "wait");
    d.set_text_raw("det.title", ui::fmt("第 {0} 步 · {1}", {std::to_string(i + 1), ui::tr(kind_title(kind))}));
    const bool held = pmode == 1 && state == 1;          // 暂停在这一步
    d.set_text("det.badge", pmode == 2 ? "已改 · 还没生效" : pmode == 3 ? "新增 · 还没生效" : held ? "已暂停" : state == 1 ? "进行中" : state == 2 ? "已完成" : "未开始");
    if (lv_obj_t* b = d.box("det.badge")) {
        if (d.changed("badge", state + 10 * pmode)) bg(b, pmode >= 2 ? 0xFFF1E0 : held ? 0xE07B00 : state == 1 ? 0x00559C : state == 2 ? 0x8792A0 : 0xDCE4ED, 255);
        if (lv_obj_t* lb = d.label("det.badge")) if (lv_obj_t* tl = d.label("det.title")) {
            const int bw = label_w(lb) + 20 * UI_SCALE;
            lv_obj_set_x(b, label_w(tl) + 12 * UI_SCALE);
            lv_obj_set_width(b, bw);
            lv_obj_set_x(lb, 10 * UI_SCALE);
        }
    }
    d.set_text_color("det.badge", pmode >= 2 ? 0xB25E00 : state == 0 ? 0x5A6675 : 0xFFFFFF);
    d.set_text_raw("det.right", pmode == 2 ? ui::fmt("原来：{0}", {was}) : state == 1 ? ui::fmt("这一步已走 {0}", {hms(elapsed_s)}) : "");
    const double stir = s.value("stir_rpm", -1.0);
    d.set_text("f.stir", kind == "stir" ? f0(std::max(0.0, stir)) : stir < 0 ? "不变" : f0(stir));
    std::string tip = "点上面任意一步，这里就换成那一步的参数";
    if (kind == "reactor" || kind == "jacket") {
        const std::string ar = s.value("arrive", "fast");
        const int k = ar == "rate" ? 1 : ar == "duration" ? 2 : 0;
        d.set_text("f.target.l", kind == "jacket" ? "目标 Tj" : "目标 Tr");
        d.set_text("f.target", f1(s.value("target", 0.0)));
        set_radio(d, "sarr", 3, k);
        d.show("f.arr.box", k != 0);
        d.set_text("f.arr.l", k == 2 ? "用时" : "速率");
        d.set_text("f.arr.u", k == 2 ? "min" : "℃/min");
        d.set_text("f.arr", k == 2 ? f0(s.value("duration_min", 0.0)) : f2(s.value("rate_k_per_min", 0.0)));
        tip = "温度到了目标附近并且稳住，这一步才算完；搅拌写「不变」就是沿用上一步的转速";
    } else if (kind == "reflux") {
        d.set_text("f.delta", f1(s.value("delta_k", 8.0)));
        d.set_text("f.minutes", f0(s.value("minutes", 0.0)));
        tip = "夹套一直比釜内高这么多度，让它自己找到沸点；走满时长这一步结束";
    } else if (kind == "wait") { d.set_text("f.minutes", f0(s.value("minutes", 0.0))); tip = "控温和搅拌保持上一步的样子，只是等这么久"; }
    else if (kind == "stir") tip = "把搅拌改到这个转速，马上进下一步";
    else if (kind == "dose") {
        const json d0 = s.value("dose", json::object());
        const std::string md = d0.value("mode", "rate");
        const int way = md == "at_once" ? 0 : md == "ph_hold" ? 2 : 1;
        set_radio(d, "pump", 2, d0.value("pump", 1) - 1);
        set_radio(d, "way", 3, way);
        const std::string liq = d0.value("liquid", "");
        d.set_text("f.liquid", liq.empty() ? "未填" : liq);
        d.set_text("f.volume", f1(d0.value("volume_ml", 0.0)));
        d.set_text("f.rate", f2(d0.value("rate_ml_min", 0.0)));
        d.show("f.rate.box", way == 1);
        const bool sync = d0.value("sync_with_temp", true);
        if (d.changed("sync", sync)) {
            if (lv_obj_t* t = d.box("sw.sync")) bg(t, sync ? 0x00559C : 0xC3CCD6, 255);
            if (lv_obj_t* k = d.box("sw.sync.k")) lv_obj_set_x(k, (sync ? 25 : 3) * UI_SCALE);
        }
        d.set_text("f.ph", f2(d0.value("ph_target", 7.0)));
        d.set_text("f.band", f2(d0.value("ph_band", 0.2)));
        d.set_text("f.maxrate", f2(d0.value("max_rate_ml_min", 1.0)));
        d.set_text("f.maxvol", f1(d0.value("max_volume_ml", 50.0)));
        d.set_text("f.hold", f0(d0.value("hold_min", 60.0)));
        tip = way == 2 ? "pH 电极测、调节泵加，把 pH 维持在目标附近；走满维持时长结束，最大总量是加料上限"
            : way == 1 ? "加料时长 = 体积 ÷ 流量；加完这一步结束" : "按泵的最大流量一次送完";
    } else if (kind == "crystal") {
        const json pf = s.value("profile", json::array());
        if (pf.empty()) d.set_text("f.cry", "还没有曲线");
        else d.set_text_raw("f.cry", ui::fmt("共 {0} 段 · {1} · 最后到 {2} ℃", {std::to_string(pf.size()), dur_text(step_minutes(s)), f1(pf.back().value("target", 0.0))}));
        tip = "结晶就是分段曲线控温：点「编辑曲线」改各段的目标温度和用时，第一段从当时的釜温走起";
    } else {
        const std::string m = s.value("message", "");
        d.set_text("f.msg", m.empty() ? "请确认后继续" : m);
        tip = "走到这一步就停下来等人；在屏上点「确认继续」才往下走";
    }
    if (pmode == 1) tip = "这一步已经做完或正在做，暂停着也不能改；后面还没开始的可以改、加、删";
    d.set_text("det.tip", tip);
}

void refresh_seq(Ui& u, const json& c, int ci) {
    SeqView& v = sv[ci];
    auto pg = pages.find(cur);
    seq_build_parts(cur, u, pg->second.scr);
    SeqParts& P = seq_parts[cur];
    const json& q = c["seq"];
    const std::string qs = q.value("state", "idle");
    const bool locked = qs == "running" || qs == "waiting_confirm" || qs == "paused";
    const bool paused = qs == "paused";
    const bool busy = locked && !paused;                 // 真在跑着（或等人确认）：一处都不许改。暂停着后面的步骤许改
    const std::string key = qs + "/" + std::to_string(q.value("count", 0));
    if (key != v.key) { seq_fetch(ci); v.key = key; }
    const int n = static_cast<int>(v.steps.size());
    const bool started = locked || qs == "done";
    const int idx = qs == "done" ? n : q.value("index", 0);
    const int pct = static_cast<int>(std::min(1.0, std::max(0.0, q.value("step_progress", 0.0))) * 100 + 0.5);
    const std::vector<int> changed = paused ? seq_changed(ci, idx) : std::vector<int>();
    auto is_changed = [&](int i) { return std::find(changed.begin(), changed.end(), i) != changed.end(); };
    const bool draft = paused && v.draft && !changed.empty();

    double total = 0;
    for (auto& s : v.steps) total += step_minutes(s);
    std::string sum = (v.name.empty() ? "" : "「" + v.name + "」　·　") + ui::fmt("{0} / 6 步", {std::to_string(n)});
    if (n > 0) sum += ui::fmt("　·　预计约 {0}", {dur_text(total)});
    if (started) sum += ui::fmt("　·　已走 {0}", {dur_text(q.value("total_elapsed_s", 0.0) / 60.0)});
    u.set_text_raw("seq.sum", sum);

    for (int i = 0; i < 6; i++) {
        const std::string id = "sq." + std::to_string(i);
        u.show(id, i < n);
        if (i < 5) {
            // 连线：连到下一步；最后一步后面那段连的是「添加」，序列跑起来以后「添加」不在了，这段也收掉
            u.show("sq.line." + std::to_string(i), i < n && (i + 1 < n || !busy));
            if (lv_obj_t* ln = u.box("sq.line." + std::to_string(i))) if (u.changed("line" + std::to_string(i), started && i < idx)) bg(ln, started && i < idx ? 0x00559C : 0xC9D6E5, 255);
        }
        if (i >= n) continue;
        const int stt = !started ? 0 : i < idx ? 2 : i == idx ? 1 : 0;        // 0 没到  1 正在走  2 走完
        u.show(id + ".todo", stt == 0); u.show(id + ".now", stt == 1); u.show(id + ".done", stt == 2);
        if (stt == 1) {
            u.set_text(id + ".pct", std::to_string(pct) + "%");
            if (P.arc[i]) { lv_arc_set_value(P.arc[i], pct); if (u.changed("arc.p" + std::to_string(i), paused)) lv_obj_set_style_arc_color(P.arc[i], lv_color_hex(paused ? 0xE07B00 : 0x00559C), LV_PART_INDICATOR); }
        }
        // 暂停着：做完的和正在做的带一把锁（不能改）；后面改过的标「已改」，新加的标「新增」
        u.show(id + ".lock", paused && i <= idx);
        u.show(id + ".chg", paused && i > idx && is_changed(i));
        if (paused && i > idx && is_changed(i)) u.set_text(id + ".chg", i >= static_cast<int>(v.base.size()) ? "新增" : "已改");
        std::string k, a, d;
        step_lines(v.steps[i], k, a, d);
        u.set_text_raw(id + ".k", k); u.set_text_raw(id + ".a", a); u.set_text_raw(id + ".d", d);
        u.set_text_color(id + ".k", stt == 1 ? 0x00559C : stt == 2 ? 0x8792A0 : 0x1F2A35);
        u.set_text_color(id + ".a", stt == 2 ? 0x8792A0 : 0x5A6675);
        if (lv_obj_t* o = u.box(id)) if (u.changed("sel" + std::to_string(i), i == v.sel)) {
            bg(o, 0xFFFFFF, i == v.sel ? 255 : 0);
            ol(o, 0x00559C, i == v.sel ? 255 : 0, 2 * UI_SCALE);
            lv_obj_set_style_outline_pad(o, -2 * UI_SCALE, 0);        // 框画在格子里面，不往外占地方
        }
    }
    // 「添加」永远跟在最后一步后面
    const bool can_add = n < 6 && !busy;
    u.show("sq.add", can_add);
    if (can_add) if (lv_obj_t* add = u.box("sq.add")) if (lv_obj_t* slot = u.box("sq." + std::to_string(n))) lv_obj_set_x(add, lv_obj_get_x(slot) - 8 * UI_SCALE);

    // 参数区：只显示选中那一步对应的一块
    const int show_part = n > 0 ? part_of(v.steps[v.sel]) : -1;
    for (int p = 0; p < kParts; p++) if (P.scr[p]) {
        if (p == show_part) lv_obj_remove_flag(P.scr[p], LV_OBJ_FLAG_HIDDEN); else lv_obj_add_flag(P.scr[p], LV_OBJ_FLAG_HIDDEN);
    }
    if (show_part >= 0 && P.ui[show_part]) {
        const bool was_there = v.sel < static_cast<int>(v.base.size());
        const int pmode = !paused ? 0 : v.sel <= idx ? 1 : !is_changed(v.sel) ? 0 : was_there ? 2 : 3;
        seq_fill_part(*P.ui[show_part], v.steps[v.sel], v.sel, !started ? 0 : v.sel < idx ? 2 : v.sel == idx ? 1 : 0, q.value("step_elapsed_s", 0.0),
                      pmode, pmode == 2 ? step_brief(v.base[v.sel]) : std::string());
    }

    // 右上角：暂停着时「新建 / 从配方库」换成一句提示（这两样暂停着都做不了）
    u.show("seq.new", !paused); u.show("seq.lib", !paused);
    u.show("seq.edit.tip", paused);
    if (paused) if (lv_obj_t* tp = u.box("seq.edit.tip")) {
        static std::map<std::string, int> right;                       // 这句话靠右对齐：字数变了，左边跟着挪
        if (!right.count(cur)) right[cur] = lv_obj_get_x(tp) + lv_obj_get_width(tp);
        if (idx + 1 < n) u.set_text_raw("seq.edit.tip", ui::fmt("暂停中 · 第 {0} 步以后的可以改、加、删", {std::to_string(idx + 2)}));
        else u.set_text("seq.edit.tip", n < 6 ? "暂停中 · 可以在后面接着加步骤" : "暂停中 · 后面没有步骤可改了");
        if (lv_obj_t* lb = u.label("seq.edit.tip")) { lv_obj_update_layout(lb); const int w = lv_obj_get_width(lb) + 28 * UI_SCALE; lv_obj_set_width(tp, w); lv_obj_set_x(tp, right[cur] - w); lv_obj_set_x(lb, 14 * UI_SCALE); }
    }

    // 底栏左边：一句话提示。右边几个键按状态只留该留的，从右往左靠齐
    const std::string note = q.value("note", "");
    const std::string tip = !v.msg.empty() ? v.msg : draft ? ui::fmt("{0} 处改动还没生效", {std::to_string(changed.size())})
                          : busy ? "运行中不能改；先暂停，再改后面还没开始的步骤" : (qs == "faulted" || qs == "aborted") && !note.empty() ? note : "";
    u.show("seq.chip", !tip.empty());
    lv_obj_t* chip = u.box("seq.chip"); lv_obj_t* chip2 = u.box("seq.chip2");
    if (chip && chip2) {
        if (!tip.empty()) {
            // 有改动没生效时这一格是橙的：这是这一页上现在最要紧的一句
            const bool warm = draft && v.msg.empty();
            if (u.changed("chip.warm", warm)) { bg(chip, warm ? 0xFFF6E5 : 0xF3F7FC, 255); u.set_text_color("seq.chip", warm ? 0x8A5A00 : 0x4F5B67); }
            u.set_text("seq.chip", tip);
            if (lv_obj_t* lb = u.label("seq.chip")) { lv_obj_update_layout(lb); lv_obj_set_width(chip, lv_obj_get_width(lb) + 28 * UI_SCALE); lv_obj_set_x(lb, 14 * UI_SCALE); }
        }
        u.set_text("seq.chip2", draft ? "先「应用修改」或「放弃修改」，才能「继续」" : "序列存在设备本机 · 最多 6 步");
        if (lv_obj_t* lb2 = u.label("seq.chip2")) { lv_obj_update_layout(lb2); lv_obj_set_width(chip2, lv_obj_get_width(lb2) + 28 * UI_SCALE); lv_obj_set_x(lb2, 14 * UI_SCALE); }
        lv_obj_set_x(chip2, tip.empty() ? lv_obj_get_x(chip) : lv_obj_get_x(chip) + lv_obj_get_width(chip) + 8 * UI_SCALE);
    }
    // 同一个键两种字：跑着写「暂停」，停着写「继续」。停着的时候「确认继续」那一类的键先收起来，
    // 免得两个都写着「继续」分不清
    // 圆键底下那行字，和圆里那个图标，都跟着状态换：跑着是两条杠（暂停），停着是三角（继续）。
    // 图标单独出在 ui/design/FxIcon.dc.html 上，名字固定；颜色在这儿染成橙的
    u.set_text("seq.pause.t", paused ? "继续" : "暂停");
    if (lv_obj_t* b = u.box("seq.pause")) if (lv_obj_get_child_count(b) > 0) {
        lv_obj_t* cir = lv_obj_get_child(b, 0);
        lv_obj_t* ic = cir && lv_obj_get_child_count(cir) > 0 ? lv_obj_get_child(cir, 0) : nullptr;
        if (ic && lv_obj_check_type(ic, &lv_image_class)) {
            std::string& was = pause_icon_src[cur];
            if (was.empty() && !paused) if (const void* src = lv_image_get_src(ic)) if (lv_image_src_get_type(src) == LV_IMAGE_SRC_FILE) was = static_cast<const char*>(src);
            if (u.changed("seq.pause.ic", paused)) {
                if (paused) {
                    lv_image_set_src(ic, UI_SCALE == 2 ? "A:assets/img/fx_play_2.png" : "A:assets/img/fx_play_1.png");
                    lv_obj_set_style_image_recolor(ic, lv_color_hex(0xF08C00), 0);
                    lv_obj_set_style_image_recolor_opa(ic, 255, 0);
                } else if (!was.empty()) {
                    lv_image_set_src(ic, was.c_str());                 // 换回设计稿里那张（两条杠）
                    lv_obj_set_style_image_recolor_opa(ic, 0, 0);
                }
            }
        }
    }
    // 有改动没生效时「继续」是灰的：点了也只会说一句「先应用或放弃」
    if (lv_obj_t* b = u.box("seq.pause")) if (u.changed("seq.pause.dim", draft)) lv_obj_set_style_opa(b, draft ? 100 : 255, 0);
    struct { const char* id; bool on; } keys[] = {{"seq.stop", locked}, {"seq.start", !locked},
                                                  {"seq.pause", locked}, {"seq.apply", draft}, {"seq.discard", draft}, {"seq.confirm", qs == "waiting_confirm"},
                                                  {"seq.clear", !locked && n > 0}};
    static int right_edge[2] = {0, 0};
    if (lv_obj_t* stop = u.box("seq.stop")) { int& r = right_edge[cur == "Seq" ? 0 : 1]; if (r == 0) r = lv_obj_get_x(stop) + lv_obj_get_width(stop); int x = r;
        for (auto& k : keys) { u.show(k.id, k.on); if (!k.on) continue; if (lv_obj_t* b = u.box(k.id)) { x -= lv_obj_get_width(b); lv_obj_set_x(b, x); x -= 8 * UI_SCALE; } }
    }
}
