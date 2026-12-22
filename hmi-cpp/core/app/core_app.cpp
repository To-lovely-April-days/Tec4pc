#include "core_app.hpp"
#include "../../third_party/nlohmann/json.hpp"
#include "../data/drives.hpp"
#include "../data/run_files.hpp"
#include "../util/clock_text.hpp"
#include "../util/text_error.hpp"
#include <algorithm>
#include <fstream>
#include <filesystem>
#include <ctime>
#include <limits>
#include <optional>
#include <cmath>
#include <cstdio>
#include <set>

using json = nlohmann::json;

namespace tec {

namespace {
const char* mode_name(ControlMode m) {
    switch (m) { case ControlMode::Reactor: return "reactor"; case ControlMode::Jacket: return "jacket"; case ControlMode::Reflux: return "reflux"; case ControlMode::Crystal: return "crystal"; default: return "off"; }
}
const char* seq_state_name(SeqState s) {
    switch (s) { case SeqState::Running: return "running"; case SeqState::WaitingConfirm: return "waiting_confirm"; case SeqState::Paused: return "paused"; case SeqState::Done: return "done"; case SeqState::Aborted: return "aborted"; case SeqState::Faulted: return "faulted"; default: return "idle"; }
}
json opt(const std::optional<double>& v) { return v ? json(*v) : json(nullptr); }
json num(double v) { return std::isfinite(v) ? json(v) : json(nullptr); }
json profile_json(const std::vector<ProfileSegment>& segs) {
    json a = json::array();
    for (auto& g : segs) a.push_back({{"target", g.target}, {"minutes", g.minutes}});
    return a;
}
// 报错交两件：error 是填好的中文（记录和 PC 端照用），error_t + error_args 是「原句 + 值」，
// 触摸屏拿原句去查词表再把值填回去。见 core/util/text_error.hpp
json fail(const Text& why) {
    json r = {{"ok", false}, {"error", why.filled()}, {"error_t", why.t}};
    r["error_args"] = json::array();
    for (const std::string& v : why.args) r["error_args"].push_back(v);
    return r;
}
json fail(const std::string& why) { return fail(Text{why, {}}); }

Target target_from(const json& j) {
    Target t;
    t.value = j.value("target", 0.0);
    const std::string a = j.value("arrive", "fast");
    t.arrive = a == "rate" ? Arrive::Rate : a == "duration" ? Arrive::Duration : Arrive::Fast;
    t.rate_k_per_min = j.value("rate_k_per_min", 0.0);
    t.duration_min = j.value("duration_min", 0.0);
    return t;
}

// 只看不改的命令。别的命令都会改变设备或存盘的状态，远程控制关着的时候 PC 不许下
// runs.files / runs.read / events 也在这里：PC 把记录拿走、看事件日志，不会改变设备的任何状态，
// 关了「允许远程控制」照样给（PC 那边的数据归档靠它们）
const std::set<std::string> kReadOnly = {"state", "seq.get", "recipe.list", "recipe.get", "alarm.list", "limits.get", "settings.get", "runs.list", "runs.files", "runs.read", "gains.get", "events", "profile.get", "trend.get", "comm.status", "sys.info", "drives.list", "ports.list", "ports.scan.status", "tune.status", "net.status", "hello", "auth.status"};

// PC 那边按这张表判断「这台设备的核心认不认得这几条命令」，老版本的核心没有这一项
const char* const kFeatures[] = {"runs.files", "runs.read", "events", "alarm.keys", "alarm.history", "sys.set_name", "net", "tls1.2", "seq.edit_paused", "users", "flow"};

// 一条报警交给外面的样子。触摸屏用的那几样（id t ch title title_t args action acked）原样保留；
// 新加的是 PC 要的：稳定的 key、了结没有、几点报的 / 几点没的 / 几点谁确认的。
// t 是核心的时间：盘上读回来的历史没有这一项，按墙上的钟折算（now_t − (now_wall − 报出来那一刻)）
json alarm_json(const Alarm& al, double now_t, double now_wall, bool from_disk) {
    auto iso = [](double w) { return w > 0 ? json(iso_local(w)) : json(nullptr); };
    const double t = from_disk ? now_t - std::max(0.0, now_wall - al.raised_wall) : al.t;
    return {{"id", al.id}, {"t", t}, {"ch", al.ch >= 0 ? al.ch + 1 : 0}, {"key", al.key},
            {"title", al.title}, {"title_t", al.title_t}, {"args", al.args}, {"action", al.action},
            {"stopped", al.stopped},      // 这一条有没有真把控温停掉：弹窗的标题和 PC 的提示按它写
            {"acked", al.acked}, {"cleared", al.cleared}, {"active", al.active()},
            {"raised_t", iso(al.raised_wall)}, {"cleared_t", al.cleared ? iso(al.cleared_wall) : json(nullptr)},
            {"ack_t", al.acked ? iso(al.ack_wall) : json(nullptr)},
            {"ack_by", al.acked && !al.ack_by.empty() ? json(al.ack_by) : json(nullptr)}};
}

// 设备名称：去掉两头的空白（含全角空格），不许空、不许控制字符，最多 32 个字
bool clean_device_name(std::string in, std::string& out, std::string& why) {
    auto is_space_at = [&](size_t i, size_t& n) {
        const unsigned char c = static_cast<unsigned char>(in[i]);
        if (c == ' ' || c == '\t' || c == '\r' || c == '\n') { n = 1; return true; }
        if (i + 2 < in.size() && c == 0xE3 && static_cast<unsigned char>(in[i + 1]) == 0x80 && static_cast<unsigned char>(in[i + 2]) == 0x80) { n = 3; return true; }
        return false;
    };
    size_t n = 0;
    while (!in.empty() && is_space_at(0, n)) in.erase(0, n);
    for (;;) {
        bool cut = false;
        if (!in.empty() && (in.back() == ' ' || in.back() == '\t' || in.back() == '\r' || in.back() == '\n')) { in.pop_back(); cut = true; }
        else if (in.size() >= 3 && in.compare(in.size() - 3, 3, "\xE3\x80\x80") == 0) { in.resize(in.size() - 3); cut = true; }
        if (!cut) break;
    }
    if (in.empty()) { why = "设备名称不能是空的"; return false; }
    size_t chars = 0;
    for (unsigned char c : in) {
        if (c < 0x20 || c == 0x7F) { why = "设备名称里不能有控制字符"; return false; }
        if ((c & 0xC0) != 0x80) chars++;
    }
    if (chars > AppSettings::kDeviceNameMax) { why = "设备名称最多 32 个字"; return false; }
    out = in;
    return true;
}

std::string now_stamp_short() {
    const std::time_t w = std::time(nullptr);
    std::tm tm{};
#ifdef _WIN32
    localtime_s(&tm, &w);
#else
    localtime_r(&w, &tm);
#endif
    char b[32];
    std::strftime(b, sizeof b, "%m-%d %H:%M", &tm);
    return b;
}

json tune_params_json(const ChannelTuneParams& t) {
    return {{"fast_boost_max", t.fast_boost_max}, {"tw", t.tw}, {"tau", t.tau},
            {"rc_nom", t.rc_nom}, {"heater_mom_gain", t.heater_mom_gain}, {"tuned_at", t.tuned_at}};
}
}  // namespace

ChannelConfig CoreApp::make_channel_cfg(int c) const {
    ChannelConfig cfg;
    const ChannelTuneParams& tn = settings_.tune[c];
    cfg.outer.tau = tn.tau;
    cfg.outer.tw = tn.tw;
    cfg.outer.fast.enabled = tn.fast_boost_max > 0.0;
    cfg.outer.fast.boost_max = tn.fast_boost_max;
    // 快速升温时夹套最高给到 180 ℃（用户 2026-12-22 定的，原来 150：硅油稳在 135 ℃ 夹套就要 155 ℃，150 等于没加码）。
    // 离夹套超温联锁至少留 10 K
    cfg.outer.fast.tj_cap = std::min(180.0, settings_.limits[c].tj_max - 10.0);
    cfg.outer.fast.rc_nom = tn.rc_nom;
    cfg.outer.fast.heater_mom_gain = tn.heater_mom_gain;
    cfg.outer.fast.bias_start = [this, c](double t) { return table_[c].steady_bias_hot(t).value_or(0.0); };
    return cfg;
}

CoreApp::CoreApp(ReactorHardware& hw, AuxHardware& aux, const std::string& data_dir, const std::string& gain_table_path)
    : dir_(data_dir), settings_(AppSettings::load(data_dir)), recipes_(data_dir) {
    users_ = std::make_unique<UserStore>(data_dir);
    boot_devices_ = settings_.devices;            // 开机那一刻的设备参数，留着和改过之后的比
    gain_path_[0] = gain_table_path;
    gain_path_[1] = (std::filesystem::u8path(data_dir) / "gain-table-ch2.csv").u8string();
    table_[0] = GainTable::load(gain_path_[0]);
    std::error_code ec;
    if (std::filesystem::exists(std::filesystem::u8path(gain_path_[1]), ec)) {
        table_[1] = GainTable::load(gain_path_[1]);
    }
    if (table_[1].empty() && !table_[0].empty()) {
        table_[1] = table_[0];
        std::filesystem::create_directories(std::filesystem::u8path(data_dir), ec);
        table_[1].save(gain_path_[1]);
    }
    cfg_[0] = make_channel_cfg(0);
    cfg_[1] = make_channel_cfg(1);
    station_ = std::make_unique<Station>(hw, table_[0], table_[1], cfg_[0], cfg_[1]);
    aux_ = std::make_unique<AuxRunner>(aux, settings_.aux);
    // 搅拌 / pH / 进料通不通也交给 Station 一起看：报警表在那边，一处报就不会同一件事报两遍
    station_->aux_health = [this]() { return aux_->health(); };
    // 事件日志和报警记录：盘上的读回来。没了结的报警（没确认、或者情况还在）重启以后还要摆出来，
    // id 接着上次的往下发，PC 那边按 id 认的东西不会乱
    events_ = std::make_unique<EventLog>(data_dir);
    alarm_store_ = std::make_unique<AlarmStore>(data_dir);
    station_->restore_alarms(alarm_store_->recent(200), alarm_store_->max_id() + 1);
    for (int c = 0; c < 2; c++) {
        station_->set_limits(c, settings_.limits[c]);
        ch_[c].ops = std::make_unique<StationChannelOps>(*station_, *aux_, c);
        ch_[c].seq = std::make_unique<SequenceRunner>(*ch_[c].ops);
        ch_[c].rec = std::make_unique<RunRecorder>(data_dir);
        std::vector<Step> steps;
        if (recipes_.load_channel(c, steps)) ch_[c].seq->load(steps);      // 上次编到一半的序列，重启后还在
        recipes_.load_profile(c, ch_[c].manual_profile);
    }
}

CoreApp::~CoreApp() { for (auto& c : ch_) if (c.rec) c.rec->end(); }

void CoreApp::begin_run(int ch, const std::string& name, double t) {
    Chan& c = ch_[ch];
    if (c.rec->active()) return;
    c.run_name = name;
    c.rec->begin(name, ch + 1);
    c.rec_t0 = t; c.last_step = -1; c.step_t0 = 0;
    // 记成「这一炉在进行」：原来要等 record() 亲眼看见一拍在控温才算。开控那一拍就被联锁停掉的话
    //（限值比现在的温度还低），record() 从来没见过它「在进行」，于是这一炉永远不收尾——runs.list 里一直写着
    // running，下次在这个通道开控还会接着往这个旧文件夹里记（begin_run 见 rec 开着就直接返回）
    c.was_active = true;
    if (c.rec->active()) note_event(ch, "core", "", "run.begin", {name});
}

std::string CoreApp::who_of(bool remote, const std::string& from) const {
    // 触摸屏上登录着人：记他的姓名（事件的 source 还是 touch，who 原来是空的，现在是人名）。
    // 主程序自己下的命令（from = core）不算在谁头上
    if (!remote) { const User* u = from == "core" ? nullptr : op(); return u ? u->name : std::string(); }
    auto it = pc_names_.find(from);
    return it != pc_names_.end() && !it->second.empty() ? it->second : from;
}

void CoreApp::check_tune_done(double t) {
    for (int c = 0; c < 2; c++) {
        const TuneStatus ts = station_->tune_status(c);
        if (ts.phase == TunePhase::Done && ts.result && !tune_saved_[c]) {
            tune_saved_[c] = true;
            GainTable t_new(ts.result->rows);
            if (!t_new.empty()) {
                t_new.save(gain_path_[c]);
                station_->locked([&] { table_[c] = t_new; });
            }
            ChannelTuneParams& tn = settings_.tune[c];
            // 制冷偏弱的那次只许往慢里改：高估刹车能力会收得太晚、冲过头；低估只是早点收、慢几分钟
            tn.rc_nom = ts.result->cool_weak ? std::min(tn.rc_nom, ts.result->rc_nom) : ts.result->rc_nom;
            tn.heater_mom_gain = ts.result->heater_mom_gain;
            if (ts.result->outer_identified) {
                tn.tw = ts.result->tw;
                tn.tau = ts.result->tau;
            }
            tn.tuned_at = now_stamp_short();
            settings_.fast_boost_max = settings_.tune[0].fast_boost_max;
            settings_.save(dir_);
            cfg_[c] = make_channel_cfg(c);
            station_->set_channel_config(c, cfg_[c]);
            if (ch_[c].rec->active()) {
                ch_[c].rec->event(t - ch_[c].rec_t0, "整定", ts.result->summary);
            }
            note_event(c, "core", "", "tune.done", {ts.result->summary});
        }
    }
}

// 自整定要靠冷水机把 TEC 的热带走。设置里启用了、实际却用不了的，开机时会被当成「没接」（见 RealDevices），
// 控温照走、也不报警；拿来整定就会整出一张错表（2026-12-22 现场那张，低温几行的加热比全顶在 4.5）。返回空 = 没毛病
Text CoreApp::chiller_problem() const {
    const DeviceComm* d = settings_.device("chiller");
    if (!d || !d->enabled) return {};
    for (const DeviceHealth& h : station_->health()) if (h.key == "chiller" && !h.ok) return Text{"冷水机通讯中断", {}};
    if (!comm_info) return {};
    const json x = json::parse(comm_info(), nullptr, false);
    if (!x.is_object() || x.value("sim", false) || !x.contains("status") || !x["status"].is_array()) return {};
    for (const json& s : x["status"]) {
        if (s.value("key", std::string()) != "chiller") continue;
        const std::string why = s.value("problem_t", std::string());
        if (!why.empty()) return Text{why, s.value("problem_args", std::vector<std::string>())};     // 起停方式是「本地」的也在这里：连得上但开不动
        if (!s.value("ok", true)) return Text{"没连上", {}};
    }
    return {};
}

// 检测要占住串口，那段时间一拍也不走，自整定的出力没人盯，所以这些在跑的时候都不许检测
bool CoreApp::scan_blocked() const {
    const StationSnapshot s = station_->snapshot();
    for (int c = 0; c < 2; c++) {
        const SeqState q = ch_[c].seq->status().state;
        if (s.ch[c].running || s.ch[c].tuning || q == SeqState::Running || q == SeqState::WaitingConfirm) return true;
    }
    return false;
}

void CoreApp::tick() {
    // 自动检测把串口全借走了：这段时间一拍也不问设备。问了只会一路报读不到，
    // 还会把一堆没有的读数记进趋势（扫描本来就要求两个通道都停着，停一会儿轮询没关系）
    if (scanning_) return;
    if (leaving_) {
        const StationSnapshot was = station_->snapshot();
        for (int c = 0; c < 2; c++) {
            if (was.ch[c].running || was.ch[c].tuning) station_->stop(c);
            aux_->stop_dose(c);           // 泵没人看着就不知道加到量该停，得赶在退出之前关
        }
    }
    station_->step();
    const StationSnapshot s = station_->snapshot();
    // 搅拌 / pH / 加料每秒一次。**要在拿锁之前走**：这一步是走串口的，有设备读不到就得等满超时，
    // 占着锁等于把界面一起拖住——界面每半秒问一次状态，问不到就卡在那儿，点菜单也没反应
    //（用户 2026-11-26 现场遇到的卡顿）。AuxRunner 自己有锁，它的读数不靠这把锁保护
    if (k_ % 2 == 0) aux_->step(s.t);
    std::lock_guard<std::mutex> g(m_);
    check_tune_done(s.t);
    if (!leaving_) {
        for (int c = 0; c < 2; c++) ch_[c].seq->tick(s.t);
        flow_watch(s.t);
    }
    for (auto& e : station_->take_events())
        if (e.ch >= 0 && ch_[e.ch].rec->active()) ch_[e.ch].rec->event(e.t - ch_[e.ch].rec_t0, e.text.find("安全联锁") != std::string::npos ? "报警" : "设备", e.text);
    drain_alarms();
    watch_changes();
    if (k_ % 2 == 0) record(s.t);
    k_++;
}

// 每秒记一行；序列换步时记一条执行记录；这一炉结束（控温停了、序列也不在跑）就收尾
void CoreApp::record(double t) {
    const StationSnapshot s = station_->snapshot();
    const AuxSnapshot a = aux_->snapshot();
    for (int c = 0; c < 2; c++) {
        Chan& ch = ch_[c];
        const SeqStatus q = ch.seq->status();
        // 暂停也算「这一炉还在进行」：关了记录文件，继续以后这一炉后半段就什么都不记了
        //（而且暂停中釜温怎么漂的，恰恰是该记下来的）。用户 2026-11-29 报的
        const bool seq_on = q.state == SeqState::Running || q.state == SeqState::WaitingConfirm || q.state == SeqState::Paused;
        const bool active = s.ch[c].running || s.ch[c].tuning || seq_on;
        if (k_ % 4 == 0) {
            const double nan = std::numeric_limits<double>::quiet_NaN();
            TrendPoint p;
            p.t = t; p.wall = static_cast<long long>(std::time(nullptr));
            const bool ch_on = s.ch[c].running || s.ch[c].tuning;
            p.tr = s.ch[c].tr.value_or(nan); p.tj = s.ch[c].tj; p.tj_sp = ch_on ? s.ch[c].jacket_sp : nan; p.sp = ch_on ? s.ch[c].setpoint_now : nan;
            p.ph = a.ph[c].ph.value_or(nan); p.rpm = a.stir[c].rpm; p.on = ch_on;
            ch.trend.push_back(p);
            if (ch.trend.size() > kTrendMax) ch.trend.pop_front();
        }
        if (!ch.rec->active()) { ch.was_active = active; continue; }
        const double rt = t - ch.rec_t0;
        if (seq_on && q.index != ch.last_step) {
            if (ch.last_step >= 0) ch.rec->step(ch.last_step + 1, "第 " + std::to_string(ch.last_step + 1) + " 步", ch.step_t0, rt, "完成");
            ch.last_step = q.index; ch.step_t0 = rt;
            ch.rec->event(rt, "步骤", "进入第 " + std::to_string(q.index + 1) + " 步");
        }
        Sample m;
        m.t_s = rt; m.sp = s.ch[c].setpoint; m.sp_now = s.ch[c].setpoint_now; m.tr = s.ch[c].tr; m.tj = s.ch[c].tj; m.tj_sp = s.ch[c].jacket_sp; m.duty = s.ch[c].duty;
        m.side = s.ch[c].side == HeatSide::Tec ? 'C' : 'H'; m.stir_set = a.stir_set_rpm[c]; m.stir_rpm = a.stir[c].rpm; m.ph = a.ph[c].ph; m.dosed_ml = a.dose[c].dosed_ml;
        m.step = seq_on ? q.index + 1 : 0;
        ch.rec->sample(m);
        if (!active && ch.was_active) {
            if (ch.last_step >= 0) ch.rec->step(ch.last_step + 1, "第 " + std::to_string(ch.last_step + 1) + " 步", ch.step_t0, rt, q.state == SeqState::Done ? "完成" : q.state == SeqState::Faulted ? "中断" : "结束");
            ch.rec->event(rt, "操作", "这一炉结束");
            note_event(c, "core", "", "run.end", {ch.run_name});
            ch.rec->end();
        }
        ch.was_active = active;
    }
}

std::string CoreApp::state_json() {
    const StationSnapshot s = station_->snapshot();
    const AuxSnapshot a = aux_->snapshot();
    json j = {{"ok", true}, {"t", s.t}, {"comm_ok", s.comm_ok}, {"problem", s.problem}, {"valve_open", s.valve_open}, {"chiller_run", s.chiller_run}, {"board_c", s.board_c}};
    j["coolant_c"] = opt(s.coolant_c);      // 冷媒温度 = 冷水机的冷却水温度；没接冷水机是空值
    j["offline"] = offline_reason;      // 不空 = 控温设备没连上，界面要醒目地说出来
    // 这会儿是不是 PC 在控制（它最近一分钟内下过会改东西的命令）。顶栏要把这件事摆出来
    j["pc"] = {{"control", s.t - pc_.t < 60.0}, {"who", pc_.who}};
    int unacked = 0;
    for (auto& al : station_->alarms()) unacked += !al.acked;
    j["alarms_unacked"] = unacked;
    j["auth"] = auth_json();            // 要不要登录、现在登录着谁（触摸屏每拍都看这一项）
    j["ch"] = json::array();
    for (int c = 0; c < 2; c++) {
        const ChannelSnapshot& x = s.ch[c];
        const SeqStatus q = ch_[c].seq->status();
        j["ch"].push_back({
            {"running", x.running}, {"tuning", x.tuning}, {"mode", x.tuning ? "tuning" : mode_name(x.mode)}, {"sp", x.setpoint}, {"sp_now", x.setpoint_now}, {"tj", num(x.tj)}, {"tr", opt(x.tr)},
            {"tj_sp", x.jacket_sp}, {"duty", x.duty}, {"side", x.side == HeatSide::Tec ? "tec" : "heater"}, {"output_on", x.output_on},
            {"b_hat", x.b_hat}, {"tau_hat", x.tau_hat}, {"boost", x.boost}, {"segment", x.segment}, {"segment_remaining_s", x.segment_remaining_s},
            {"ramp_done", x.ramp_done}, {"profile_done", x.profile_done}, {"vessel", settings_.vessel[c]}, {"lamp", ch_[c].lamp},
            // 这一路装没装 Tr 探头 / pH 电极：没装的，设备控制页上那一格不显示（屏上的事，不影响控温）
            {"show_tr", settings_.show_tr[c]}, {"show_ph", settings_.show_ph[c]},
            // 结晶曲线：正在按曲线控温时给的是正在走的那条（不管是手动开的还是序列里的结晶步骤），否则是存着的手动曲线
            {"profile", {{"active", !x.profile.empty()}, {"start", x.profile_start}, {"segments", profile_json(x.profile.empty() ? ch_[c].manual_profile : x.profile)}}},
            {"stir", {{"ok", a.stir[c].ok}, {"set", a.stir_set_rpm[c]}, {"rpm", a.stir[c].rpm}, {"current_a", a.stir[c].current_a}, {"fault", a.stir[c].fault_text}}},
            {"ph", opt(a.ph[c].ph)},
            {"dose", {{"active", a.dose[c].active}, {"done", a.dose[c].done}, {"pump", a.dose[c].pump}, {"dosed_ml", a.dose[c].dosed_ml}, {"target_ml", a.dose[c].target_ml}, {"note", a.dose[c].note}}},
            {"seq", {{"state", seq_state_name(q.state)}, {"index", q.index}, {"count", q.count}, {"step_progress", q.step_progress}, {"step_elapsed_s", q.step_elapsed_s},
                     {"total_elapsed_s", q.total_elapsed_s}, {"note", q.note}}},
            {"run", ch_[c].rec->active() ? json(ch_[c].run_name) : json(nullptr)},
            {"flow", flow_json(c, s.t)},
        });
    }
    j["feed"] = {{"ok", a.feed.ok}, {"total_ml", {a.feed.total_ml[0], a.feed.total_ml[1]}}, {"flow_ml_min", {a.feed.flow_ml_min[0], a.feed.flow_ml_min[1]}},
                 {"on", {a.feed.on[0], a.feed.on[1]}}, {"alarm", a.feed.alarm_text}};
    return j.dump();
}

// ── Helm 接管的工位：电脑断了怎么办（用户 2026-12-01 定的）──
// 超过「断线超时」（通信设置，默认 10 s）没收到那台电脑的任何东西：报警，设备做完手上这一步就保持着，等它重连。
// 等了这个流程自己的「等重连」时长（默认 5 min）还没连上：设备自己收尾——回到这个流程的安全温度。
// 电脑之后连回来，从 state 里的 flow.link = self_ended 知道设备已经收过尾，按「中途停止」处理，不会接着往下跑
void CoreApp::flow_watch(double t) {
    for (int c = 0; c < 2; c++) {
        Chan::Flow& F = ch_[c].flow;
        if (!F.on) continue;
        const std::string n = std::to_string(c + 1);
        if (F.link == Chan::Flow::Link::Ok && t - F.last_seen > settings_.tcp.timeout_s) {
            F.link = Chan::Flow::Link::Lost;
            F.lost_since = t;
            station_->raise_alarm(c, "pc:" + n, "电脑断开：Helm 的流程「{0}」保持在当前状态，等 {1} 分钟重连", {F.name, num_text(F.wait_s / 60.0)},
                                  "保持当前温度和搅拌，等电脑重连", false);
            note_event(c, "core", "", "flow.link_lost", {F.name, num_text(F.wait_s / 60.0)});
        }
        // 电脑断着的时候触摸屏上已经有人按过停、接过手：人在跟前管着，设备就不再自己把目标改去安全温度了（报警留着）
        else if (F.link == Chan::Flow::Link::Lost && F.local_action.empty() && t - F.lost_since >= F.wait_s) {
            F.ended_why = "电脑断开 " + num_text(F.wait_s / 60.0) + " min 没连上";
            flow_safe_stop(c, t, F.ended_why);
            F.link = Chan::Flow::Link::SelfEnded;
            station_->raise_alarm(c, "pcsafe:" + n, "电脑断开 {0} 分钟没连上：设备已回到安全温度 {1} ℃", {num_text(F.wait_s / 60.0), num_text(F.safe_temp)},
                                  "停加料，转到安全温度，搅拌保持", false);
        }
    }
}

void CoreApp::flow_safe_stop(int c, double t, const std::string& why) {
    Chan::Flow& F = ch_[c].flow;
    ch_[c].seq->abandon(t, why.empty() ? std::string("中途停止，已转到安全温度") : why);
    aux_->stop_dose(c);
    // 控温设备没连上、正在自整定：转不过去，就只停加料（报警和事件照记，人得来看）
    if (offline_reason.empty() && !station_->snapshot().ch[c].tuning && !table_[c].rows().empty()) station_->start(c, ControlMode::Reactor, Target{F.safe_temp});
    note_event(c, "core", "", "flow.safe_stop", {why, num_text(F.safe_temp)});
    if (ch_[c].rec->active()) ch_[c].rec->event(t - ch_[c].rec_t0, "设备", "收尾：转到安全温度 " + num_text(F.safe_temp) + " ℃");
}

json CoreApp::flow_json(int c, double t) const {
    const Chan::Flow& F = ch_[c].flow;
    if (!F.on) return nullptr;
    const char* link = F.link == Chan::Flow::Link::Ok ? "ok" : F.link == Chan::Flow::Link::Lost ? "lost" : "self_ended";
    json j = {{"name", F.name}, {"label", F.label}, {"owner", F.owner}, {"safe_temp", F.safe_temp}, {"reconnect_wait_s", F.wait_s}, {"link", link}};
    if (F.link == Chan::Flow::Link::Lost) { j["lost_s"] = t - F.lost_since; j["wait_left_s"] = std::max(0.0, F.wait_s - (t - F.lost_since)); }
    j["local"] = F.local_action.empty() ? json(nullptr) : json{{"action", F.local_action}, {"who", F.local_who}};
    j["ended_why"] = F.ended_why.empty() ? json(nullptr) : json(F.ended_why);
    return j;
}

// ── 命令清单 ──
//   state                                   整机状态（界面每秒问几次）
//   temp.start  ch mode(reactor|jacket) target [arrive rate_k_per_min duration_min] [name]
//   temp.reflux ch delta_k [name]           temp.profile ch segments[{target,minutes}] [name]
//   temp.setpoint ch target                 temp.stop ch
//   stir.set ch rpm                         dose.start ch dose{…}        dose.stop ch
//   lamp.set ch on（照明：只记状态）   mark.add ch [text]（时间标记）   trend.snapshot ch（把趋势数据存成 CSV 快照）
//   drives.list（插着的 U 盘）   export.copy [dest]（把导出目录拷到 U 盘）   runs.export 可带 from_min / to_min
//   sys.info（版本、已运行多久、数据目录、磁盘剩余、炉次数、配方数、设备证书指纹）
//   sys.exit（退出控制核心；只收本机的，两个通道都停着才收）
//   sys.cert.regen（重新生成设备证书；只收本机的）
//   comm.status（各设备通信参数和连接状态、连着的 PC、本机地址）
//   trend.get ch [after] [max]（最近 3 小时的读数，2 秒一点，趋势曲线用）
//   profile.get ch   profile.set ch segments[…]（手动结晶曲线，存盘；temp.profile 不带 segments 就用它）
//   seq.get ch    seq.load ch steps[…]      seq.start ch [name]          seq.end ch        seq.confirm ch
//   seq.pause ch  seq.resume ch   seq.finish_step ch [index]（提前结束这一步：停在当时的温度上，接着做下一步）
//   flow.begin ch name [safe_temp reconnect_wait_s]   flow.step ch step{…} [label]   flow.end ch [outcome(done|stopped) why]   flow.ack ch
//     Helm 接管这个工位跑带仪器 / 逻辑的流程：一次下一步，设备做完就保持；电脑断了先报警保持，等久了自己回安全温度（只收 PC 的）
//   recipe.list   recipe.get name           recipe.save name steps[…]    recipe.delete name
//   alarm.list    alarm.ack [id]            limits.get ch                limits.set ch tr_min tr_max rate_max_k_per_min
//   settings.get  settings.set {…}（通信参数改了要重启控制核心才生效）
//   runs.list     runs.export ids[…] interval_s [out_dir（只收本机的）]
//   runs.files run（这一炉有哪几个记录文件、多大、SHA-256）   runs.read run file offset length（读一段，base64）
//   events [after_id] [limit] [ch]（整机事件日志）   alarm.list [history before_id limit]（报警；history = 翻存盘的全部）
//   sys.set_name name（设备名称；只收本机的）
//   net.status（WiFi 和有线网口现在什么样、上次搜到哪些网络、正在做什么）
//   net.scan   net.connect ssid [password]   net.forget ssid   net.disconnect
//   net.wifi on            net.lan dhcp | ip mask [gw]        这几条都只收本机的
//   详细的请求 / 应答样子见 docs/通信协议.md
//   gains.get     gains.set rows[{temp,kp,ki,kd,steady_bias,heat_ratio}…]     gains.reload（从盘上重读）。后两条要两个通道都停着才收
// 不拿核心大锁的那几条（都是只读的）：读几兆的记录文件、算 SHA-256、翻几个月的事件日志都要些时间，
// 拿着大锁做的话节拍线程就跟着等——炉子那几百毫秒不刷输出、不查联锁。
// 返回 false = 不是这几条，交给下面拿锁的那一大段
bool CoreApp::handle_unlocked(const std::string& cmd, const json& q, json& r, bool remote, const std::string& from) {
    auto int_field = [&](const char* k, long long def, long long& out) {
        if (!q.contains(k) || q[k].is_null()) { out = def; return true; }
        if (!q[k].is_number_integer()) return false;
        out = q[k].get<long long>();
        return true;
    };
    // 正在记的那一炉：文件里还攒着十来行没落盘，先刷一下，PC 拿到的才是到「现在」为止的
    auto flush_if_running = [&](const std::string& run) {
        std::lock_guard<std::mutex> g(m_);
        bool running = false;
        for (auto& c : ch_) if (c.rec && c.rec->active() && c.rec->id() == run) { c.rec->flush(); running = true; }
        return running;
    };
    if (cmd == "runs.files") {
        if (!q.contains("run") || !q["run"].is_string()) { r = fail("没给炉号（run）"); return true; }
        const std::string run = q["run"].get<std::string>();
        const bool running = safe_component(run) && flush_if_running(run);
        std::vector<RunFile> files;
        std::string why;
        if (!run_files(dir_, run, files, &why)) { r = fail(why); return true; }
        r = {{"ok", true}, {"run", run}, {"running", running}, {"files", json::array()}};
        for (const RunFile& f : files) r["files"].push_back({{"name", f.name}, {"kind", f.kind}, {"size", f.size}, {"sha256", f.sha256}});
        return true;
    }
    if (cmd == "runs.read") {
        if (!q.contains("run") || !q["run"].is_string()) { r = fail("没给炉号（run）"); return true; }
        if (!q.contains("file") || !q["file"].is_string()) { r = fail("没给文件名（file）"); return true; }
        long long offset = 0, length = 0;
        if (!int_field("offset", 0, offset) || offset < 0) { r = fail("offset 要是不小于 0 的整数"); return true; }
        if (!int_field("length", static_cast<long long>(kRunReadMax), length) || length < 1 || length > static_cast<long long>(kRunReadMax)) { r = fail("length 要在 1 到 262144 之间"); return true; }
        const std::string run = q["run"].get<std::string>(), file = q["file"].get<std::string>();
        const bool running = safe_component(run) && flush_if_running(run);
        std::string data, why;
        unsigned long long size = 0;
        if (!run_read(dir_, run, file, static_cast<unsigned long long>(offset), static_cast<size_t>(length), data, size, &why)) { r = fail(why); return true; }
        r = {{"ok", true}, {"run", run}, {"file", file}, {"offset", offset}, {"length", data.size()}, {"size", size},
             {"eof", static_cast<unsigned long long>(offset) + data.size() >= size}, {"running", running}, {"data", base64_encode(data)}};
        return true;
    }
    if (cmd == "events") {
        long long after = 0, limit = 200, chf = 0;
        if (!int_field("after_id", -1, after)) { r = fail("after_id 要是整数"); return true; }
        if (!int_field("limit", 200, limit)) { r = fail("limit 要是整数"); return true; }
        if (!int_field("ch", 0, chf) || chf < 0 || chf > 2 || (q.contains("ch") && !q["ch"].is_null() && chf == 0)) { r = fail("通道只能是 1 或 2（不给 = 全部）"); return true; }
        limit = std::max(1LL, std::min(500LL, limit));
        const std::optional<long long> aid = q.contains("after_id") && !q["after_id"].is_null() ? std::optional<long long>(after) : std::nullopt;
        const EventLog::Page pg = events_->query(aid, static_cast<size_t>(limit), static_cast<int>(chf));
        r = {{"ok", true}, {"events", json::array()}, {"last_id", pg.last_id}, {"more", pg.more}};
        for (const EventRec& e : pg.events) {
            json j = json::parse(EventLog::to_json_line(e), nullptr, false);
            if (!j.is_discarded()) r["events"].push_back(j);
        }
        return true;
    }
    if (cmd == "alarm.list" && q.contains("history") && q["history"].is_boolean() && q["history"].get<bool>()) {
        long long before = 0, limit = 100;
        if (!int_field("before_id", 0, before) || !int_field("limit", 100, limit)) { r = fail("before_id / limit 要是整数"); return true; }
        limit = std::max(1LL, std::min(500LL, limit));
        bool more = false;
        const std::vector<Alarm> list = alarm_store_->history(static_cast<int>(std::max(0LL, std::min(before, 2000000000LL))), static_cast<size_t>(limit), &more);
        const double now_t = station_->snapshot().t, now_w = wall_now();
        r = {{"ok", true}, {"alarms", json::array()}, {"more", more}};
        for (const Alarm& a : list) r["alarms"].push_back(alarm_json(a, now_t, now_w, true));
        r["next_before_id"] = more && !list.empty() ? json(list.back().id) : json(nullptr);
        return true;
    }
    // ── 这台机器自己的网络：连 WiFi、给有线网口写死一个 IP ──
    // 为什么和别的命令分开摆在这儿（不拿核心大锁）：搜一次 WiFi 三四秒、连上十几秒、netsh 一两秒，
    // 拿着大锁做的话节拍线程就跟着等，炉子那几秒不刷输出、不查联锁。
    // 为什么只收本机的：地址改错了 PC 自己就连不上来了，改完没人能再改回去——
    // 得站在机器跟前的人改（和设备名称、换证书一个道理）
    if (cmd.rfind("net.", 0) == 0) {
        if (!net) { r = fail("这台机器上改不了网络设置"); return true; }
        if (cmd == "net.status") {
            const NetStatus st = net.status();
            std::string doing, last_error;
            bool last_ok = true;
            net.progress(doing, last_ok, last_error);
            r = {{"ok", true},
                 {"wifi", {{"present", st.wifi_present}, {"on", st.wifi_on}, {"connected", st.wifi_connected},
                           {"ssid", st.wifi_ssid}, {"quality", st.wifi_quality}, {"level", st.wifi_level},
                           {"ip", st.wifi_ip}}},
                 {"lan", {{"present", st.lan_present}, {"plugged", st.lan_plugged}, {"dhcp", st.lan_dhcp},
                          {"ip", st.lan_ip}, {"mask", st.lan_mask}, {"gw", st.lan_gw}, {"name", st.lan_name}}},
                 {"busy", !doing.empty()}, {"doing", doing},
                 {"last_ok", last_ok}, {"last_error", last_error},
                 {"networks", json::array()}};
            for (const WifiAp& a : net.networks())
                r["networks"].push_back({{"ssid", a.ssid}, {"quality", a.quality}, {"level", a.level},
                                         {"secured", a.secured}, {"saved", a.saved}});
            return true;
        }
        if (remote) { r = fail("网络设置只能在触摸屏上改"); return true; }

        NetJob job;
        if (cmd == "net.scan") job.kind = NetJob::Scan;
        else if (cmd == "net.disconnect") job.kind = NetJob::Disconnect;
        else if (cmd == "net.connect" || cmd == "net.forget") {
            if (!q.contains("ssid") || !q["ssid"].is_string() || q["ssid"].get<std::string>().empty()) { r = fail("没给网络名字（ssid）"); return true; }
            job.ssid = q["ssid"].get<std::string>();
            if (job.ssid.size() > 32) { r = fail("网络名字太长"); return true; }     // 802.11 的 SSID 最多 32 字节
            job.kind = cmd == "net.connect" ? NetJob::Connect : NetJob::Forget;
            if (job.kind == NetJob::Connect && q.contains("password") && !q["password"].is_null()) {
                if (!q["password"].is_string()) { r = fail("密码要是一串字"); return true; }
                job.password = q["password"].get<std::string>();
                // WPA 的口令是 8..63 个字符。空着 = 这是个不要密码的网络
                if (!job.password.empty() && (job.password.size() < 8 || job.password.size() > 63)) { r = fail("WiFi 密码是 8 到 63 位"); return true; }
            }
        }
        else if (cmd == "net.wifi") {
            if (!q.contains("on") || !q["on"].is_boolean()) { r = fail("没说开还是关（on）"); return true; }
            job.kind = q["on"].get<bool>() ? NetJob::WifiOn : NetJob::WifiOff;
        }
        else if (cmd == "net.lan") {
            if (q.value("dhcp", false)) job.kind = NetJob::LanDhcp;
            else {
                job.kind = NetJob::LanStatic;
                job.ip = q.value("ip", std::string());
                job.mask = q.value("mask", std::string("255.255.255.0"));
                job.gw = q.value("gw", std::string());
                if (!valid_ipv4(job.ip)) { r = fail("IP 地址填得不对"); return true; }
                if (!valid_mask(job.mask)) { r = fail("子网掩码填得不对（要像 255.255.255.0 这样，前面一串 1、后面一串 0）"); return true; }
                if (!job.gw.empty() && !valid_ipv4(job.gw)) { r = fail("默认网关填得不对"); return true; }
                if (!same_subnet(job.ip, job.gw, job.mask)) { r = fail("网关和本机不在一个网段，填了也出不去"); return true; }
                if (job.gw == job.ip) { r = fail("网关不能就是本机地址"); return true; }
            }
        }
        else return false;      // net. 打头但不认得的，照旧交给下面那一大段去回「不认识的命令」

        std::string why;
        if (!net.submit(job, &why)) { r = fail(why.empty() ? "正忙着，等一下再试" : why); return true; }
        r = {{"ok", true}};
        // 事件日志记一笔。只有本机能走到这儿，所以 source 就是触摸屏。
        // 搜一下不算改了什么，不记（人可能连点好几次）。
        // 那几句话写在 core_events.cpp 里：这个文件里的中文会被界面的词表工具当成「屏上要翻的话」收走，
        // 而日志里的句子是拼出来的，收进去翻不了
        if (job.kind != NetJob::Scan) {
            std::vector<std::string> a;
            switch (job.kind) {
                case NetJob::Connect: case NetJob::Forget: a.push_back(job.ssid); break;
                case NetJob::WifiOn: a.push_back("on"); break;
                case NetJob::WifiOff: a.push_back("off"); break;
                case NetJob::LanStatic: a = {job.ip, job.mask, job.gw}; break;
                default: break;
            }
            note_event(-1, from == "core" ? "core" : "touch", std::string(), cmd, a);
        }
        return true;
    }
    return false;
}

std::string CoreApp::handle(const std::string& line, bool remote, const std::string& from) {
    const json q = json::parse(line, nullptr, false);
    if (q.is_discarded() || !q.is_object()) return fail("不是一条合法的 json 命令").dump();
    const std::string cmd = q.value("cmd", "");
    json r;
    try {
        // Helm 接管着工位时，那台电脑说的任何一句（读状态也算）都说明它还在。
        // 认的是地址，不是「远程」：仿真套件里 Helm 和设备在同一台机器上，走的是本机回环，在核心看来是「本机」
        if (!from.empty() && from != "core") {
            std::lock_guard<std::mutex> g(m_);
            const double now = station_->snapshot().t;
            for (int k = 0; k < 2; k++) {
                Chan::Flow& F = ch_[k].flow;
                if (!F.on || F.owner != from) continue;
                F.last_seen = now;
                if (F.link == Chan::Flow::Link::Ok) continue;
                station_->clear_alarm("pc:" + std::to_string(k + 1));
                if (F.link == Chan::Flow::Link::Lost) {
                    F.link = Chan::Flow::Link::Ok;
                    note_event(k, "core", "", "flow.link_back", {F.name});
                }
            }
        }
        // PC 自报家门：之后顶栏那块牌子上写的就是这个名字，没报过就写它的地址
        if (cmd == "hello") {
            std::lock_guard<std::mutex> g(m_);
            if (!from.empty()) pc_names_[from] = q.value("name", std::string());
            r = {{"ok", true}, {"version", kVersion}, {"name", settings_.device_name}};
            r["features"] = json::array();
            for (const char* f : kFeatures) r["features"].push_back(f);
            if (q.contains("id")) r["id"] = q["id"];      // 和别的命令一样带回 id：PC 那边是按 id 对应答的
            return r.dump();
        }
        // PC 下了一条会改东西的命令：记一笔「这会儿是它在控制」。只读的命令不算（PC 一直在读状态）
        if (remote && !kReadOnly.count(cmd)) {
            std::lock_guard<std::mutex> g(m_);
            pc_.t = station_->snapshot().t;
            auto it = pc_names_.find(from);
            pc_.who = it != pc_names_.end() && !it->second.empty() ? it->second : from;
        }
        // PC 管账号：管理员密码先在大锁外面验（见 pc_admin_check），下面拿着锁只做改账号那一下
        std::optional<AdminCheck> pre;
        if (remote && cmd.rfind("user.", 0) == 0) pre = pc_admin_check(q, from);
        if (cmd == "state") { std::lock_guard<std::mutex> g(m_); r = json::parse(state_json()); }
        else if (leaving_ && from != "core" && !kReadOnly.count(cmd)) r = fail("控制核心正在退出，不收命令了");
        // user.* 不归「允许远程控制」管：它管的是账号，不是这台设备在干什么，而且每一条自己带着管理员的账号密码
        else if (remote && !settings_.tcp.allow_remote_control && !kReadOnly.count(cmd) && cmd.rfind("user.", 0) != 0) r = fail("触摸屏上关了「允许远程控制」，PC 只能看");
        // 要登录、角色够不够：在分给下面两处之前先问一遍（改网络那几条走的是不拿锁的那一处，也得管住）
        else if (const Text deny = [&]() { std::lock_guard<std::mutex> g(m_); return login_refusal(cmd, q, remote, from); }(); !deny.t.empty()) r = fail(deny);
        else if (handle_unlocked(cmd, q, r, remote, from)) {}
        else {
            std::lock_guard<std::mutex> g(m_);
            const int c = q.value("ch", 1) - 1;                       // 命令里通道从 1 数
            const bool needs_ch = cmd.rfind("temp.", 0) == 0 || cmd.rfind("stir.", 0) == 0 || cmd.rfind("dose.", 0) == 0 || cmd.rfind("seq.", 0) == 0 || cmd.rfind("limits.", 0) == 0 || cmd.rfind("tune.", 0) == 0 || cmd.rfind("flow.", 0) == 0 || (q.contains("ch") && cmd.rfind("gains.", 0) == 0);
            const double t = station_->snapshot().t;
            // 这一炉自己的记录里那句「谁：做了什么」：触摸屏上登录着人就写他的姓名
            const std::string who = remote ? "PC" : (from != "core" && op()) ? op()->name : "触摸屏";
            // 事件日志里记「谁做的」：PC 记它的名字（hello 报过的）或地址；主程序自己下的（退出前停机）记成核心
            const std::string ev_src = remote ? "pc" : from == "core" ? "core" : "touch";
            const std::string ev_who = who_of(remote, from);
            // 下命令之前的样子：停控温、停加料、结束序列这几条，本来就没在做的话不记（退出时主程序挨个停一遍，不该记一串空操作）
            const bool was_running = c >= 0 && c < 2 && (station_->snapshot().ch[c].running || station_->snapshot().ch[c].tuning);
            const bool was_dosing = c >= 0 && c < 2 && aux_->snapshot().dose[c].active;
            const bool was_remote_ok = settings_.tcp.allow_remote_control;
            auto note = [&](const std::string& text) { if (c >= 0 && c < 2 && ch_[c].rec->active()) ch_[c].rec->event(t - ch_[c].rec_t0, "操作", who + "：" + text); };
            const SeqState ss = needs_ch && c >= 0 && c < 2 ? ch_[c].seq->status().state : SeqState::Idle;
            // 暂停中也算序列占着这个通道：这时控温是停的，但序列还记着走到哪儿，
            // 手动再去开控温两边就打架了（点「继续」或者「结束序列」才算交回来）
            const bool seq_busy = ss == SeqState::Running || ss == SeqState::WaitingConfirm || ss == SeqState::Paused;
            const bool tune_busy = c >= 0 && c < 2 && station_->snapshot().ch[c].tuning;
            r = {{"ok", true}};
            // 凡是带了 ch 的命令都要查范围，不只是「需要通道」的那几类：
            // trend.get / profile.set / mark.add 这些也拿 ch 当下标使，ch:99 会越界——
            // 而且它们是只读命令，关了「允许远程控制」也挡不住，局域网里谁发一条都能把核心打死
            //（用户 2026-11-29 报的，照着发了一条，核心当场退出）
            if (cmd.rfind("auth.", 0) == 0 || cmd.rfind("user.", 0) == 0) r = handle_auth(cmd, q, remote, from, pre ? &*pre : nullptr);
            else if ((needs_ch || q.contains("ch")) && (c < 0 || c > 1)) r = fail("通道只能是 1 或 2");
            // 序列或自整定在跑的时候，手动的控温 / 搅拌 / 加料命令要受控
            // Helm 接管着这个工位、电脑也连着：触摸屏上不能另起炉灶（步骤在 Helm 里改），但「停」照样能按（安全优先）。
            // 电脑断了、或者已经有人在屏上按过停 / 接过手，就不拦了——不能让一台连不上的电脑把现场锁死
            else if (!remote && from != "core" && c >= 0 && c < 2 && ch_[c].flow.on && from != ch_[c].flow.owner && ch_[c].flow.link == Chan::Flow::Link::Ok && ch_[c].flow.local_action.empty() &&
                     (cmd == "seq.load" || cmd == "seq.start" || cmd == "seq.resume" || cmd == "temp.start" || cmd == "temp.reflux" || cmd == "temp.profile" ||
                      cmd == "temp.setpoint" || cmd == "dose.start" || cmd == "tune.start"))
                r = fail(compose("Helm 正在控制这个工位（「{0}」）：步骤在 Helm 里改；要停就点「停止」", {val(ch_[c].flow.name)}));
            else if (!offline_reason.empty() && (cmd == "temp.start" || cmd == "temp.reflux" || cmd == "temp.profile" || cmd == "seq.start" || cmd == "tune.start" || cmd == "flow.step"))
                r = fail(offline_reason);
            else if (c >= 0 && c < 2 && table_[c].rows().empty() && (cmd == "temp.start" || cmd == "temp.reflux" || cmd == "temp.profile" || cmd == "seq.start" || cmd == "flow.step"))
                r = fail("增益表一行都没读到：内环没有 PID 参数，出力会一直是 0。先在「PID 整定」页自整定或导入增益表");
            else if (tune_busy && (cmd == "temp.start" || cmd == "temp.reflux" || cmd == "temp.profile" || cmd == "temp.setpoint" || cmd == "temp.stop" || cmd == "seq.start" || cmd == "flow.begin" || cmd == "flow.step"))
                r = fail("这个通道正在做 PID 自整定，先中止自整定再操作");
            else if (seq_busy && (cmd == "temp.start" || cmd == "temp.reflux" || cmd == "temp.profile" || cmd == "temp.setpoint" || cmd == "temp.stop" || cmd == "dose.start" || cmd == "tune.start"))
                r = fail("这个通道正在跑序列，先结束序列再手动操作");
            else if (cmd == "temp.start") {
                const std::string m = q.value("mode", "reactor");
                const Target tg = target_from(q);
                begin_run(c, q.value("name", std::string("手动控温")), t);
                station_->start(c, m == "jacket" ? ControlMode::Jacket : ControlMode::Reactor, tg);
                note("开始控温，目标 " + std::to_string(tg.value));
            } else if (cmd == "temp.reflux") { begin_run(c, q.value("name", std::string("蒸回流")), t); station_->start_reflux(c, q.value("delta_k", 8.0)); note("开始蒸回流"); }
            else if (cmd == "temp.profile") {
                // 带了 segments 就按带来的走，并且记成这个通道的手动曲线；没带就用存着的那一条
                std::vector<ProfileSegment> segs = ch_[c].manual_profile;
                const bool given = q.contains("segments");
                if (given) { segs.clear(); for (auto& s : q["segments"]) segs.push_back({s.value("target", 0.0), s.value("minutes", 0.0)}); }
                if (segs.empty() || segs.size() > 12) r = fail("结晶曲线要 1 到 12 段");
                else {
                    if (given) { ch_[c].manual_profile = segs; recipes_.save_profile(c, segs); }
                    begin_run(c, q.value("name", std::string("结晶")), t); station_->start_profile(c, segs); note("开始结晶曲线");
                }
            }
            else if (cmd == "trend.get") {
                // 趋势曲线的数据：给出 after 之后的点（界面先要一次全的，以后每次只要新增的）。按列给，省字节
                const double after = q.value("after", -1.0);
                const size_t max = static_cast<size_t>(std::max(1, q.value("max", static_cast<int>(kTrendMax))));
                const auto& tr = ch_[c].trend;
                size_t i0 = 0;
                while (i0 < tr.size() && tr[i0].t <= after) i0++;
                if (tr.size() - i0 > max) i0 = tr.size() - max;
                for (const char* k : {"t", "wall", "tr", "tj", "tj_sp", "sp", "ph", "rpm", "on"}) r[k] = json::array();
                for (size_t i = i0; i < tr.size(); i++) {
                    const TrendPoint& p = tr[i];
                    r["t"].push_back(p.t); r["wall"].push_back(p.wall); r["tr"].push_back(num(p.tr)); r["tj"].push_back(num(p.tj)); r["tj_sp"].push_back(num(p.tj_sp));
                    r["sp"].push_back(num(p.sp)); r["ph"].push_back(num(p.ph)); r["rpm"].push_back(num(p.rpm)); r["on"].push_back(p.on ? 1 : 0);
                }
                r["marks"] = json::array();
                for (auto& m : ch_[c].marks) r["marks"].push_back({{"t", m.t}, {"wall", m.wall}, {"text", m.text}});
                r["now"] = t;
                r["run_start"] = ch_[c].rec->active() ? json(ch_[c].rec_t0) : json(nullptr);      // 这一炉是什么时候开始的（「实验时间」从这里算起）
            }
            else if (cmd == "profile.get") r["segments"] = profile_json(ch_[c].manual_profile);
            else if (cmd == "profile.set") {
                std::vector<ProfileSegment> segs;
                if (q.contains("segments") && q["segments"].is_array()) for (auto& s : q["segments"]) segs.push_back({s.value("target", 0.0), s.value("minutes", 0.0)});
                if (segs.size() > 12) r = fail("结晶曲线最多 12 段");
                else if (!recipes_.save_profile(c, segs)) r = fail("曲线没存进去");
                else ch_[c].manual_profile = segs;
            }
            else if (cmd == "temp.setpoint") { station_->set_setpoint(c, q.value("target", 0.0)); note("改目标为 " + std::to_string(q.value("target", 0.0))); }
            else if (cmd == "temp.stop") { note("停止控温"); station_->stop(c); }
            else if (cmd == "stir.set") {
                // 搅拌没连上就别装作开起来了。停（0 rpm）任何时候都收，要开之前先看这一秒读得到读数没有。
                // 为什么拦在核心这儿：触摸屏和 PC 端走的是同一条命令，拦在这里两边都不会出现「点了有反应、机器没动」
                const double rpm = q.value("rpm", 0.0);
                const auto sr = aux_->snapshot().stir[c];
                if (rpm > 0 && !sr.ok) r = sr.fault_text.empty() ? fail("搅拌电机没连上，开不了") : fail(compose("搅拌电机开不了：{0}", {val(sr.fault_text)}));
                else { aux_->set_stir(c, rpm); note("搅拌设为 " + std::to_string(static_cast<int>(rpm)) + " rpm"); }
            }
            else if (cmd == "dose.start") {
                std::vector<Step> one;
                json st = {{"kind", "dose"}, {"dose", q.value("dose", json::object())}};
                if (!steps_from_json(json::array({st}).dump(), one)) r = fail("加料参数不对");
                else if (!aux_->start_dose(c, one[0].dose)) r = fail(aux_->snapshot().dose[c].note);
                else note("开始加料");
            }
            else if (cmd == "dose.stop") { aux_->stop_dose(c); note("停止加料"); }
            else if (cmd == "seq.get") r["steps"] = json::parse(steps_to_json(ch_[c].seq->steps()));
            else if (cmd == "seq.load") {
                std::vector<Step> steps;
                if (!q.contains("steps") || !steps_from_json(q["steps"].dump(), steps)) r = fail("步骤不对，或者超过了 6 步");
                else if (const char* why = ch_[c].seq->load_refusal(steps)) r = fail(why);
                else if (ss == SeqState::Paused) {
                    // 暂停着改序列（用户 2026-12-01 定的）：只许动还没开始的步，上面 load_refusal 已经验过前面几步没变。
                    // 新换上去的每一步再过一遍数的范围——暂停着改完一点「继续」就直接照着做了，
                    // 不像没开始的序列，开始之前人还会再看一眼
                    const std::vector<Step> before = ch_[c].seq->steps();
                    const int first = ch_[c].seq->status().index + 1;         // 第一个还没开始的步（从 0 数）
                    const SafetyLimits L = station_->limits(c);
                    Text bad;
                    for (int i = first; i < static_cast<int>(steps.size()) && bad.t.empty(); i++) bad = step_out_of_range(steps[i], i + 1, L);
                    std::string what = seq_edit_text(before, steps, first);
                    // 修改原因：选填（用户 2026-12-01 定的）。给了就跟在后面一起记，没给不硬凑一句
                    const std::string reason = q.contains("reason") && q["reason"].is_string() ? q["reason"].get<std::string>() : std::string();
                    if (!what.empty() && !reason.empty()) what += "。原因：" + reason;
                    if (!bad.t.empty()) r = fail(bad);
                    else if (what.empty()) {}                                  // 送回来的和原来一模一样：什么都没改，不记
                    else if (!ch_[c].seq->load(steps)) r = fail("序列改不了");
                    else {
                        recipes_.save_channel(c, steps);
                        // 谁、什么时候、把第几步从什么改成了什么：整机事件日志一条，这一炉自己的记录里也一条
                        log_event(c, ev_src, ev_who, "seq.edit", what);
                        note(what);
                    }
                }
                else if (!ch_[c].seq->load(steps)) r = fail("序列改不了");
                else recipes_.save_channel(c, steps);
            }
            else if (cmd == "seq.start") {
                // 暂停中不能「从头再开」：那会把前面几步重做一遍，加料步就是再加一遍料（用户 2026-11-29 报的）
                if (seq_busy) r = fail(ss == SeqState::Paused ? "序列正暂停着：点「继续」接着做，或者先「结束序列」再重开" : "这个通道的序列已经在跑了");
                else if (ch_[c].seq->steps().empty()) r = fail("序列是空的");
                else if (station_->snapshot().ch[c].running) r = fail("这个通道正在手动控温，先停止控温再开始序列");
                else { begin_run(c, q.value("name", std::string("未命名序列")), t); if (!ch_[c].seq->start(t)) r = fail("序列开始不了"); else note("开始序列"); }
            }
            else if (cmd == "seq.end") { note("结束序列"); ch_[c].seq->end(t); }
            // 暂停 / 继续：停的时候连控温一起停（用户 2026-11-29 定的），时间冻住，这一步没做完的部分等「继续」再接着做
            else if (cmd == "seq.pause") { if (!ch_[c].seq->pause(t)) r = fail("这个通道的序列没在跑，暂停不了"); else note("暂停序列"); }
            else if (cmd == "seq.resume") { if (!ch_[c].seq->resume(t)) r = fail("这个通道的序列没有暂停着"); else note("继续序列"); }
            else if (cmd == "seq.confirm") { ch_[c].seq->confirm(); note("确认继续"); }
            // 提前结束这一步（Helm 的条件成立了）：带了 index 就核一下，免得电脑那边慢了一拍、这一步早就过去了，结果把下一步给结束了
            else if (cmd == "seq.finish_step") {
                const SeqStatus qs = ch_[c].seq->status();
                if (q.contains("index") && q["index"].is_number_integer() && q["index"].get<int>() != qs.index) r = fail("要结束的那一步已经过去了");
                else if (!ch_[c].seq->finish_step(t)) r = fail("这个通道的序列没在跑，没有可以结束的步");
                else note("提前结束第 " + std::to_string(qs.index + 1) + " 步");
            }
            // ── Helm 接管工位（用户 2026-12-01 定的）──
            else if (cmd == "flow.begin") {
                Chan::Flow& F = ch_[c].flow;
                const SafetyLimits L = station_->limits(c);
                const double safe = q.contains("safe_temp") && q["safe_temp"].is_number() ? q["safe_temp"].get<double>() : settings_.safe_temp[c];
                const double wait = q.contains("reconnect_wait_s") && q["reconnect_wait_s"].is_number() ? q["reconnect_wait_s"].get<double>() : static_cast<double>(settings_.tcp.reconnect_wait_s);
                const std::string name = q.contains("name") && q["name"].is_string() ? q["name"].get<std::string>() : std::string();
                // 触摸屏（核心里直接调、不带地址）和主程序自己不接管；从网口来的（含仿真时本机回环上的 Helm）才行
                if (from.empty() || from == "core") r = fail("流程只能由电脑上的 Helm 接管");
                else if (name.empty()) r = fail("没给流程名（name）");
                else if (F.on && F.owner != from && F.link == Chan::Flow::Link::Ok) r = fail("这个工位正被另一台电脑上的 Helm 接管着");
                else if (seq_busy) r = fail("这个通道正在跑序列，先结束再交给 Helm");
                else if (!std::isfinite(safe) || safe < L.tr_min || safe > L.tr_max)
                    r = fail(compose("安全温度 {0} ℃ 不在这个工位的限值 {1} … {2} ℃ 之内", {val(num_text(safe)), val(num_text(L.tr_min)), val(num_text(L.tr_max))}));
                else if (!std::isfinite(wait) || wait < 10 || wait > 3600) r = fail("电脑断开后等重连要在 10 秒到 60 分钟之间");
                else {
                    station_->clear_alarm("pc:" + std::to_string(c + 1));
                    F = Chan::Flow();
                    F.on = true; F.name = name; F.owner = from; F.safe_temp = safe; F.wait_s = wait; F.last_seen = t;
                    begin_run(c, name, t);
                    note_event(c, ev_src, ev_who, "flow.begin", {name, num_text(safe), num_text(wait / 60.0)});
                }
            }
            else if (cmd == "flow.step") {
                Chan::Flow& F = ch_[c].flow;
                std::vector<Step> one;
                if (!F.on || F.owner != from) r = fail("这个工位没有被这台电脑上的 Helm 接管（先 flow.begin）");
                else if (F.link == Chan::Flow::Link::SelfEnded) r = fail("电脑断开太久，设备已经自己收尾了；先 flow.ack 再重新开始");
                else if (!F.local_action.empty()) r = fail("触摸屏上有人停过或接过手；先 flow.ack 再重新开始");
                else if (seq_busy) r = fail("上一步还没做完（要提前结束用 seq.finish_step）");
                else if (!q.contains("step") || !q["step"].is_object() || !steps_from_json(json::array({q["step"]}).dump(), one) || one.size() != 1) r = fail("步骤不对");
                else if (const Text bad = step_out_of_range(one[0], 1, station_->limits(c)); !bad.t.empty()) r = fail(bad);
                else if (!ch_[c].seq->load(one)) r = fail("序列改不了");
                else {
                    // 上一步做完以后控温是保持着的：这一步要是等待 / 加料，靠的就是它，要从第一拍起就盯着它别被停了
                    const ChannelSnapshot cs = station_->snapshot().ch[c];
                    const bool hold = cs.running;
                    // 记下这会儿在跑的控温：这一步中间被暂停的话，继续时靠它接回来（结晶曲线就停在当时的温度上）
                    std::optional<Step> carried;
                    if (hold) {
                        Step k;
                        if (cs.mode == ControlMode::Reflux) { k.kind = StepKind::Reflux; k.reflux_delta_k = cs.setpoint; }
                        else if (cs.mode == ControlMode::Jacket) { k.kind = StepKind::Jacket; k.target.value = cs.setpoint; }
                        else { k.kind = StepKind::Reactor; k.target.value = cs.mode == ControlMode::Crystal ? cs.setpoint_now : cs.setpoint; }
                        carried = k;
                    }
                    begin_run(c, F.name, t);           // 平时这一炉一直开着，这句什么都不做；中间控温停过、收了尾的话接着开一炉
                    if (!ch_[c].seq->start(t, hold, carried)) r = fail("这一步开始不了");
                    else {
                        F.label = q.contains("label") && q["label"].is_string() ? q["label"].get<std::string>() : step_line(one[0]);
                        note_event(c, ev_src, ev_who, "flow.step", {F.label, step_line(one[0])});
                    }
                }
            }
            else if (cmd == "flow.end") {
                Chan::Flow& F = ch_[c].flow;
                const std::string outcome = q.value("outcome", std::string("done"));
                if (!F.on) r = fail("这个工位没有被 Helm 接管");
                else if (F.owner != from) r = fail("这个工位是另一台电脑上的 Helm 接管的");
                else if (outcome != "done" && outcome != "stopped") r = fail("outcome 只能是 done 或 stopped");
                else if (outcome == "done" && seq_busy) r = fail("还有一步在跑：等它做完，或者先 seq.finish_step");
                else {
                    if (outcome == "stopped") flow_safe_stop(c, t, q.contains("why") && q["why"].is_string() ? q["why"].get<std::string>() : std::string());
                    note_event(c, ev_src, ev_who, "flow.end", {F.name, outcome, num_text(F.safe_temp)});
                    station_->clear_alarm("pc:" + std::to_string(c + 1));
                    F = Chan::Flow();
                }
            }
            // Helm 连回来以后看到设备自己收过尾、或者触摸屏上有人停过 / 接过手：确认一下，交还工位（任何一台电脑都可以确认）
            else if (cmd == "flow.ack") {
                Chan::Flow& F = ch_[c].flow;
                if (!F.on) r = fail("这个工位没有被 Helm 接管");
                else if (from.empty() || from == "core") r = fail("在 Helm 里确认");
                else {
                    note_event(c, ev_src, ev_who, "flow.ack", {F.name});
                    station_->clear_alarm("pc:" + std::to_string(c + 1));
                    F = Chan::Flow();
                }
            }
            else if (cmd == "recipe.list") {
                r["recipes"] = json::array();
                for (auto& x : recipes_.list()) r["recipes"].push_back({{"name", x.name}, {"steps", x.steps}, {"est_minutes", x.est_minutes}, {"saved", x.saved}});
            }
            else if (cmd == "recipe.get") { std::vector<Step> steps; if (!recipes_.load(q.value("name", ""), steps)) r = fail("没有这个配方"); else r["steps"] = json::parse(steps_to_json(steps)); }
            else if (cmd == "recipe.save") { std::vector<Step> steps; if (!q.contains("steps") || !steps_from_json(q["steps"].dump(), steps) || !recipes_.save(q.value("name", ""), steps)) r = fail("存不了：名字是空的，或者步骤不对"); }
            else if (cmd == "recipe.delete") { if (!recipes_.remove(q.value("name", ""))) r = fail("没有这个配方"); }
            else if (cmd == "alarm.list") {
                r["alarms"] = json::array();
                // title 是填好数的中文（记录、PC 端直接用）；title_t + args 是「原句 + 数」，
                // 触摸屏换了别的语言时按原句查词表、再把数填回去。
                // 这里是内存里那份：没了结的全在，加上最近了结的，最多 200 条（重启以前的也在）。翻更早的用 history
                const double now_w = wall_now();
                for (auto& al : station_->alarms()) r["alarms"].push_back(alarm_json(al, t, now_w, false));
            }
            else if (cmd == "alarm.ack") {
                // 谁确认的记进报警记录：touch = 触摸屏；pc:名字或地址
                const std::string by = remote ? "pc:" + ev_who : ev_src;
                // 确认哪一条：alarm_id（新，PC 用这个）/ all:true（全部）。
                // 老写法拿 id 当报警号——可 id 同时是「请求编号」（应答原样带回），PC 每条请求都带它，
                // 于是「全部确认」永远做不到、带着请求编号 7 来确认就确认了 7 号报警。老写法留着给触摸屏的老版本用
                int which = -1;
                if (q.contains("alarm_id")) {
                    if (!q["alarm_id"].is_number_integer()) { r = fail("alarm_id 要是整数"); which = -2; }
                    else which = q["alarm_id"].get<int>();
                }
                else if (q.contains("all") && q["all"].is_boolean() && q["all"].get<bool>()) which = -1;
                else if (q.contains("id") && q["id"].is_number_integer()) which = q["id"].get<int>();
                const std::vector<int> ids = which == -2 ? std::vector<int>() : station_->ack_alarm(which, by);
                drain_alarms(ev_src, ev_who);
                r["acked"] = ids;
            }
            else if (cmd == "limits.get") { const SafetyLimits L = station_->limits(c); r["limits"] = {{"tr_min", L.tr_min}, {"tr_max", L.tr_max}, {"tj_min", L.tj_min}, {"tj_max", L.tj_max}, {"rate_max_k_per_min", L.rate_max_k_per_min}, {"tc_max", L.tc_max}}; }
            else if (cmd == "limits.set") {
                if (seq_busy) r = fail("序列运行中不能改安全限值");
                else {
                    SafetyLimits L = station_->limits(c);
                    L.tr_min = q.value("tr_min", L.tr_min); L.tr_max = q.value("tr_max", L.tr_max); L.rate_max_k_per_min = std::max(0.0, q.value("rate_max_k_per_min", L.rate_max_k_per_min));
                    // 操作人只能在设备底线之内收紧：釜内范围不许超出 −40…180
                    const SafetyLimits base;
                    if (L.tr_min < base.tr_min || L.tr_max > base.tr_max || L.tr_min >= L.tr_max) r = fail("限值只能在设备底线（−40 … 180 ℃）之内，而且下限要小于上限");
                    else { station_->set_limits(c, L); settings_.limits[c] = L; settings_.save(dir_); }
                }
            }
            else if (cmd == "settings.get") {
                r["tcp"] = {{"enabled", settings_.tcp.enabled}, {"port", settings_.tcp.port}, {"timeout_s", settings_.tcp.timeout_s}, {"allow_remote_control", settings_.tcp.allow_remote_control}, {"reconnect_wait_s", settings_.tcp.reconnect_wait_s}};
                r["safe_temp"] = {settings_.safe_temp[0], settings_.safe_temp[1]};
                r["fast_boost_max"] = settings_.tune[0].fast_boost_max;
                r["tune"] = json::array({tune_params_json(settings_.tune[0]), tune_params_json(settings_.tune[1])});
                r["ui_lang"] = settings_.ui_lang;
                r["devices"] = json::array();
                for (auto& d : settings_.devices) r["devices"].push_back({{"key", d.key}, {"label", d.label}, {"enabled", d.enabled}, {"port", d.port}, {"usb_id", d.usb_id}, {"usb_name", d.usb_name}, {"baud", d.baud}, {"parity", std::string(1, d.parity)}, {"stop_bits", d.stop_bits}, {"station", d.station}, {"poll_ms", d.poll_ms}});
            }
            else if (cmd == "settings.set") {
                if (remote) r = fail("通信和系统设置只能在触摸屏上改");     // PC 把触摸屏的端口改掉，自己就再也连不上了
                else if (q.contains("device_name")) r = fail("设备名称用 sys.set_name 改");
                else {
                    if (q.contains("tcp")) { const json& tj = q["tcp"]; TcpSettings& T = settings_.tcp; T.enabled = tj.value("enabled", T.enabled); T.port = tj.value("port", T.port); T.timeout_s = tj.value("timeout_s", T.timeout_s); T.allow_remote_control = tj.value("allow_remote_control", T.allow_remote_control);
                        T.reconnect_wait_s = std::max(10, std::min(3600, tj.value("reconnect_wait_s", T.reconnect_wait_s))); }
                    if (q.contains("ui_lang")) settings_.ui_lang = q.value("ui_lang", settings_.ui_lang);
                    const bool has_ch = q.contains("ch") && q["ch"].is_number_integer();
                    const int k_ch = has_ch ? (std::max(1, std::min(2, q.value("ch", 1))) - 1) : -1;
                    if (has_ch) {
                        if (q.contains("show_tr")) settings_.show_tr[k_ch] = q.value("show_tr", settings_.show_tr[k_ch]);
                        if (q.contains("show_ph")) settings_.show_ph[k_ch] = q.value("show_ph", settings_.show_ph[k_ch]);
                        // 默认安全温度：要在这个工位的 Tr 限值之内，不然收尾的时候转过去就是一次联锁
                        if (q.contains("safe_temp") && q["safe_temp"].is_number()) {
                            const double v = q["safe_temp"].get<double>();
                            const SafetyLimits L = station_->limits(k_ch);
                            if (v < L.tr_min || v > L.tr_max) r = fail(compose("安全温度 {0} ℃ 不在这个工位的限值 {1} … {2} ℃ 之内", {val(num_text(v)), val(num_text(L.tr_min)), val(num_text(L.tr_max))}));
                            else settings_.safe_temp[k_ch] = v;
                        }
                    }
                    auto apply_tune_json = [&](int idx, const json& src) {
                        ChannelTuneParams& T = settings_.tune[idx];
                        if (src.contains("fast_boost_max")) T.fast_boost_max = std::min(80.0, std::max(0.0, src.value("fast_boost_max", T.fast_boost_max)));
                        if (src.contains("tw")) T.tw = std::min(300.0, std::max(10.0, src.value("tw", T.tw)));
                        if (src.contains("tau")) T.tau = std::min(3000.0, std::max(200.0, src.value("tau", T.tau)));
                        if (src.contains("rc_nom")) T.rc_nom = std::min(0.60, std::max(0.06, src.value("rc_nom", T.rc_nom)));
                        if (src.contains("heater_mom_gain")) T.heater_mom_gain = std::min(12.0, std::max(0.5, src.value("heater_mom_gain", T.heater_mom_gain)));
                        cfg_[idx] = make_channel_cfg(idx);
                        station_->set_channel_config(idx, cfg_[idx]);
                    };
                    if (q.contains("fast_boost_max") || q.contains("tw") || q.contains("tau") || q.contains("rc_nom") || q.contains("heater_mom_gain")) {
                        if (k_ch >= 0) apply_tune_json(k_ch, q);
                        else { apply_tune_json(0, q); apply_tune_json(1, q); }
                    }
                    if (q.contains("tune") && q["tune"].is_object() && k_ch >= 0) apply_tune_json(k_ch, q["tune"]);
                    settings_.fast_boost_max = settings_.tune[0].fast_boost_max;
                    if (q.contains("device")) {
                        const json& dj = q["device"]; bool found = false;
                        for (auto& d : settings_.devices) if (d.key == dj.value("key", "")) {
                            found = true;
                            d.enabled = dj.value("enabled", d.enabled); d.port = dj.value("port", d.port); d.baud = dj.value("baud", d.baud);
                            const std::string par = dj.value("parity", std::string(1, d.parity)); if (!par.empty()) d.parity = par[0];
                            d.stop_bits = dj.value("stop_bits", d.stop_bits); d.station = dj.value("station", d.station); d.poll_ms = dj.value("poll_ms", d.poll_ms);
                        }
                        if (!found) r = fail("没有这台设备");
                    }
                    if (r.value("ok", false) && !settings_.save(dir_)) r = fail("设置存不了盘");
                    else if (r.value("ok", false)) r["restart_needed"] = q.contains("device") || (q.contains("tcp") && q["tcp"].contains("port"));
                }
            }
            // ── 自动检测：这台设备接在哪个串口 ──
            // 平时根本用不到它：设备配置里记了 usb_id，开机就按 USB 口反查出今天的 COM 号（resolve_device_ports）。
            // 线被挪到别的插口、或者第一次装机还没标定过，才来这里真的问一遍。
            else if (cmd == "ports.list") {
                r["ports"] = json::array();
                for (const SerialPortInfo& p : list_serial_ports())
                    r["ports"].push_back({{"port", p.port}, {"name", p.name}, {"usb_id", p.usb_id}, {"slot", p.slot}});
            }
            else if (cmd == "ports.scan") {
                std::lock_guard<std::mutex> lk(scan_.mu);
                if (remote) r = fail("自动检测只能在触摸屏上做");
                else if (scan_.running) r = fail("正在检测，等它扫完");
                else if (!open_serial) r = fail("这台机器上没有真串口可扫（仿真模式）");
                else if (scan_blocked()) r = fail("有通道正在控制中。检测要占住串口、会打断轮询，先把两个通道都停下来再检测");
                // 泵关没关成也算：检测的时候没人去关它。进料系统已经读不到了就不拦，不然线换了插口也没法重新认
                else if (const AuxSnapshot a = aux_->snapshot(); a.dose[0].active || a.dose[1].active || (a.feed.ok && aux_->pump_unsettled()))
                    r = fail("正在加料。检测的时候没人盯着加了多少，等加完、泵停了再检测");
                else {
                    if (scan_.th.joinable()) scan_.th.join();
                    scan_.running = true; scan_.want_stop = false; scan_.has_result = false;
                    scan_.done = 0; scan_.total = 0; scan_.now_port.clear(); scan_.hits.clear();
                    scan_.started = t;
                    ScanOptions opt;
                    if (q.contains("timeout_ms")) opt.timeout_ms = std::max(80, std::min(2000, q.value("timeout_ms", 300)));
                    // 设置里给每个口写好的参数：扫到那个口时先按它问一枪。现场九成是「线换了插口」，
                    // 参数一个没变，第一枪就中，不用把波特率 × 帧格式 × 站号全试一遍
                    for (const DeviceComm& d : settings_.devices)
                        if (!d.port.empty()) opt.guesses.push_back(ScanGuess{d.port, d.baud, d.parity, d.stop_bits, d.station});
                    // 只找「通信设置」里开着的那几类。关掉的（现在是冷水机、进料）不找：
                    // 那些设备没接，留在名单里只会把别的设备认成它们，或者报「认不准」
                    for (const DeviceComm& d : settings_.devices) {
                        if (!d.enabled) continue;
                        const std::string ty = scan_type_of_key(d.key);
                        if (std::find(opt.types.begin(), opt.types.end(), ty) == opt.types.end()) opt.types.push_back(ty);
                    }
                    // 串口现在都在主程序手上开着，不还回来扫描只会看见一片「打不开」
                    scanning_ = true;
                    if (lend_ports) lend_ports(true);
                    scan_.th = std::thread([this, opt]() {
                        std::vector<ScanHit> hits;
                        try {
                            hits = scan_serial_ports(opt, open_serial, [this](int done, int total, const ScanHit& last) {
                                std::lock_guard<std::mutex> g(scan_.mu);
                                scan_.done = done; scan_.total = total; scan_.now_port = last.port;
                                scan_.hits.push_back(last);
                            });
                        } catch (const std::exception&) {}
                        if (lend_ports) lend_ports(false);      // 口还回去，轮询接着跑
                        scanning_ = false;
                        std::lock_guard<std::mutex> g(scan_.mu);
                        if (!hits.empty()) scan_.hits = hits;
                        scan_.running = false; scan_.has_result = true;
                    });
                }
            }
            else if (cmd == "ports.scan.status") {
                std::lock_guard<std::mutex> lk(scan_.mu);
                r["running"] = scan_.running;
                r["done"] = scan_.done; r["total"] = scan_.total; r["port"] = scan_.now_port;
                r["elapsed_s"] = scan_.running || scan_.has_result ? std::max(0.0, t - scan_.started) : 0.0;
                r["hits"] = json::array();
                for (const ScanHit& h : scan_.hits)
                    r["hits"].push_back({{"port", h.port}, {"usb_id", h.usb_id}, {"usb_name", h.usb_name}, {"slot", h.slot},
                                         {"type", h.type}, {"type_label", scan_type_label(h.type)}, {"model", h.model}, {"firmware", h.firmware},
                                         {"baud", h.baud}, {"parity", std::string(1, h.parity)}, {"stop_bits", h.stop_bits},
                                         {"station", h.station}, {"problem", h.problem.filled()},
                                         {"problem_t", h.problem.t}, {"problem_args", h.problem.args}});
            }
            else if (cmd == "ports.apply") {
                // 人在检测结果那一屏点了「应用」：把选中的几行写进设备配置。
                // 一起记下 usb_id——这才是重点，记住了以后 COM 号再变就不用再来检测一次了。
                if (remote) r = fail("自动检测只能在触摸屏上做");
                else if (!q.contains("devices") || !q["devices"].is_array()) r = fail("没给要改哪几台");
                else {
                    int n = 0;
                    std::string missing;
                    for (const json& dj : q["devices"]) {
                        const std::string key = dj.value("key", "");
                        DeviceComm* d = nullptr;
                        for (auto& x : settings_.devices) if (x.key == key) d = &x;
                        if (!d) { if (!missing.empty()) missing += "、"; missing += key; continue; }
                        d->port = dj.value("port", d->port);
                        d->usb_id = dj.value("usb_id", d->usb_id);
                        d->usb_name = dj.value("usb_name", d->usb_name);
                        d->baud = dj.value("baud", d->baud);
                        // 校验和停止位也要跟着写：搅拌驱动是 8N2，别的是 8N1，写错了照样连不上
                        const std::string par = dj.value("parity", std::string(1, d->parity));
                        if (!par.empty()) d->parity = par[0];
                        d->stop_bits = dj.value("stop_bits", d->stop_bits) == 2 ? 2 : 1;
                        d->station = dj.value("station", d->station);
                        n++;
                    }
                    if (!missing.empty()) r = fail(compose("设置里没有这些设备：{0}", {val(missing)}));
                    else if (!settings_.save(dir_)) r = fail("设置存不了盘");
                    else { r["applied"] = n; r["restart_needed"] = n > 0; }
                }
            }
            else if (cmd == "lamp.set") ch_[c].lamp = q.value("on", !ch_[c].lamp);      // 只记状态，不动任何输出
            else if (cmd == "mark.add") {
                // 时间标记：趋势图上竖一道线；这一炉在跑的话同时记进它的事件日志
                Chan::Mark m{t, static_cast<long long>(std::time(nullptr)), q.value("text", std::string("标记"))};
                ch_[c].marks.push_back(m);
                if (ch_[c].marks.size() > 200) ch_[c].marks.pop_front();
                if (ch_[c].rec->active()) ch_[c].rec->event(t - ch_[c].rec_t0, "操作", "时间标记：" + m.text);
                r["count"] = ch_[c].marks.size();
            }
            else if (cmd == "trend.snapshot") {
                // 拍快照：把趋势图现在手上这段数据（最近 3 小时）原样存成一个 CSV，放进导出目录的「快照」文件夹
                const std::time_t w = std::time(nullptr); std::tm tm{};
#ifdef _WIN32
                localtime_s(&tm, &w);
#else
                localtime_r(&w, &tm);
#endif
                char stamp[32]; std::strftime(stamp, sizeof stamp, "%Y%m%d-%H%M%S", &tm);
                const std::filesystem::path dir = std::filesystem::u8path(dir_) / "Exports" / std::filesystem::u8path("快照");
                std::error_code ec;
                std::filesystem::create_directories(dir, ec);
                const std::string name = std::string(stamp) + "-通道" + std::to_string(c + 1) + ".csv";
                std::ofstream o(dir / std::filesystem::u8path(name), std::ios::binary);
                if (!o) r = fail("快照存不了（导出目录写不进去）");
                else {
                    o << "\xEF\xBB\xBF" << "时刻,釜内Tr(℃),夹套Tj(℃),夹套目标(℃),当前目标(℃),pH,搅拌(rpm),在控温\n";
                    for (auto& p : ch_[c].trend) {
                        const std::time_t pw = static_cast<std::time_t>(p.wall); std::tm ptm{};
#ifdef _WIN32
                        localtime_s(&ptm, &pw);
#else
                        localtime_r(&pw, &ptm);
#endif
                        char ts[32]; std::strftime(ts, sizeof ts, "%Y-%m-%d %H:%M:%S", &ptm);
                        auto cell = [&](double v) { if (std::isfinite(v)) o << v; };
                        o << ts << ','; cell(p.tr); o << ','; cell(p.tj); o << ','; cell(p.tj_sp); o << ','; cell(p.sp); o << ','; cell(p.ph); o << ','; cell(p.rpm); o << ',' << (p.on ? 1 : 0) << "\n";
                    }
                    r["file"] = name; r["rows"] = ch_[c].trend.size();
                }
            }
            else if (cmd == "drives.list") { r["drives"] = json::array(); for (auto& d : removable_drives()) r["drives"].push_back(d); }
            else if (cmd == "export.copy") {
                // 把导出目录整个拷到 U 盘（或者命令里给的目录）下的「TEC导出」文件夹里。
                // 指定目录只收本机的：PC 给一个路径就能让设备往盘上任意地方写文件，那是个洞
                std::string dest = q.value("dest", std::string());
                if (remote && q.contains("dest")) r = fail("PC 不能指定拷到哪里：只能拷到插在设备上的 U 盘");
                else if (dest.empty()) { const auto ds = removable_drives(); if (!ds.empty()) dest = ds.front(); }
                if (!r.value("ok", false)) {}
                else if (dest.empty()) r = fail("没找到 U 盘：插上以后再点一次");
                else {
                    std::string why;
                    const std::string to = (std::filesystem::u8path(dest) / std::filesystem::u8path("TEC导出")).u8string();
                    const int n = copy_tree(dir_ + "/Exports", to, &why);
                    if (n < 0) r = fail(why); else { r["files"] = n; r["to"] = to; }
                }
            }
            else if (cmd == "sys.info") {
                // 系统设置页要看的：版本、开了多久、数据放哪、盘还剩多少、存了多少炉和配方
                json extra = json::object();
                if (comm_info) { const json x = json::parse(comm_info(), nullptr, false); if (x.is_object()) extra = x; }
                r["version"] = kVersion;
                r["name"] = settings_.device_name;
                r["uptime_s"] = std::chrono::duration<double>(std::chrono::steady_clock::now() - started_).count();
                r["sim"] = extra.value("sim", false);
                r["data_dir"] = dir_;
                r["gains_path"] = gain_path_[0];
                std::error_code ec;
                const auto sp = std::filesystem::space(std::filesystem::u8path(dir_), ec);
                r["disk_free_gb"] = ec ? json(nullptr) : json(static_cast<double>(sp.available) / 1e9);
                r["disk_total_gb"] = ec ? json(nullptr) : json(static_cast<double>(sp.capacity) / 1e9);
                r["runs"] = RunRecorder::list(dir_).size();
                r["recipes"] = recipes_.list().size();
                r["gain_rows"] = table_[0].rows().size();
                // 设备证书：指纹是 PC 认这台设备的唯一凭据，所以摆在设置页上给人对（用户 2026-11-29）。
                // 证书在主程序手里，这里从它给的那份 json 里取
                r["cert"] = extra.contains("cert") ? extra["cert"] : json(nullptr);
            }
            else if (cmd == "sys.set_name") {
                // 设备名称：PC 的设备列表里显示的就是它。只在触摸屏上改——人站在机器跟前，对着机器上的贴纸起名字
                std::string name, why;
                if (remote) r = fail("设备名称只能在触摸屏上改");
                else if (!q.contains("name") || !q["name"].is_string()) r = fail("没给名字");
                else if (!clean_device_name(q["name"].get<std::string>(), name, why)) r = fail(why);
                else {
                    const std::string old = settings_.device_name;
                    settings_.device_name = name;
                    if (!settings_.save(dir_)) { settings_.device_name = old; r = fail("设置存不了盘"); }
                    else { r["name"] = name; if (name != old) note_event(-1, ev_src, ev_who, "sys.set_name", {name, old}); }
                }
            }
            else if (cmd == "sys.cert.regen") {
                // 换一张新证书。换完各台 PC 都要重新认一次指纹，所以只让站在机器跟前的人操作
                if (remote) r = fail("只有触摸屏上能重新生成证书");
                else if (!regen_cert) r = fail("这台机器上没有证书可换");
                else {
                    std::string why;
                    const std::string fp = regen_cert(&why);
                    if (fp.empty()) r = fail(why.empty() ? "证书没换成" : why);
                    else r["fingerprint"] = fp;
                }
            }
            else if (cmd == "sys.exit") {
                const StationSnapshot snap = station_->snapshot();
                bool busy = snap.ch[0].running || snap.ch[1].running || snap.ch[0].tuning || snap.ch[1].tuning;
                for (int k = 0; k < 2; k++) { const SeqState q2 = ch_[k].seq->status().state; busy = busy || q2 == SeqState::Running || q2 == SeqState::WaitingConfirm; }
                if (remote) r = fail("只有触摸屏上能退出控制核心");
                else if (busy) r = fail("有通道正在控温、跑序列或自整定，停下来才能退出");
                else if (!on_exit) r = fail("这个程序不支持退出");
                else on_exit();
            }
            else if (cmd == "sys.restart") {
                const StationSnapshot snap = station_->snapshot();
                bool busy = snap.ch[0].running || snap.ch[1].running || snap.ch[0].tuning || snap.ch[1].tuning;
                for (int k = 0; k < 2; k++) { const SeqState q2 = ch_[k].seq->status().state; busy = busy || q2 == SeqState::Running || q2 == SeqState::WaitingConfirm; }
                if (remote) r = fail("只有触摸屏上能重启控制核心");
                else if (busy) r = fail("有通道正在控温、跑序列或自整定，停下来才能重启");
                else if (!on_restart) r = fail("这个程序不支持重启");
                else on_restart();
            }
            else if (cmd == "comm.status") {
                // 各设备的通信参数 + 开机时连没连上；连着的 PC；本机地址。后面三样由主程序提供，没接（测试里）就只有参数
                json extra = json::object();
                if (comm_info) { const json x = json::parse(comm_info(), nullptr, false); if (x.is_object()) extra = x; }
                r["sim"] = extra.value("sim", false);
                r["address"] = extra.value("address", std::string());
                r["clients"] = extra.contains("clients") ? extra["clients"] : json::array();
                // 设备证书：通信设置页上「设备证书」那一行要显示指纹（系统设置页走 sys.info，那边也有一份）
                r["cert"] = extra.contains("cert") ? extra["cert"] : json(nullptr);
                // 把每台 PC 自报的名字（hello）配到它的地址上：顶栏只写「PC 控制中」，
                // 是哪台在这张表里看（用户 2026-11-29）
                for (json& cj : r["clients"]) {
                    auto it = pc_names_.find(cj.value("address", std::string()));
                    cj["name"] = it != pc_names_.end() ? it->second : std::string();
                    cj["control"] = station_->snapshot().t - pc_.t < 60.0 && !pc_.who.empty() &&
                                    (pc_.who == cj.value("address", std::string()) || pc_.who == cj.value("name", std::string()));
                }
                r["devices"] = json::array();
                const std::vector<DeviceHealth> live = station_->health();
                for (auto& d : settings_.devices) {
                    json one = {{"key", d.key}, {"label", d.label}, {"enabled", d.enabled}, {"port", d.port}, {"usb_id", d.usb_id}, {"usb_name", d.usb_name}, {"baud", d.baud}, {"parity", std::string(1, d.parity)}, {"stop_bits", d.stop_bits}, {"station", d.station}, {"poll_ms", d.poll_ms},
                                {"state", !d.enabled ? "off" : r["sim"].get<bool>() ? "sim" : "unknown"}, {"problem", ""}, {"problem_t", ""}, {"problem_args", json::array()}};
                    // 开机以后改过这台的参数：开机时连没连上说的是旧参数，不能再拿来当现在的状态
                    bool retouched = false;
                    for (const DeviceComm& b : boot_devices_)
                        if (b.key == d.key)
                            retouched = b.enabled != d.enabled || b.port != d.port || b.baud != d.baud || b.parity != d.parity ||
                                        b.stop_bits != d.stop_bits || b.station != d.station;
                    if (retouched) { one["state"] = "restart"; one["problem"] = ""; one["problem_t"] = ""; }
                    else if (extra.contains("status")) for (auto& s2 : extra["status"]) if (s2.value("key", "") == d.key && d.enabled) { one["state"] = !s2.value("ok", false) ? "fail" : s2.value("problem", std::string()).empty() ? "ok" : "warn";
                                                                                                        one["problem"] = s2.value("problem", "");
                                                                                   one["problem_t"] = s2.value("problem_t", ""); one["problem_args"] = s2.contains("problem_args") ? s2["problem_args"] : json::array(); }
                    // 开机时连上了、跑着跑着不答话了：这一行要说现在的事。原来只有开机那一刻的结果，
                    // 所以线松了、设备断电了，屏上照样写着「正常」（用户 2026-11-30）
                    if (!retouched)
                        for (const DeviceHealth& h : live)
                            if (h.key == d.key && !h.ok && one["state"] == "ok") { one["state"] = "lost"; one["why"] = h.why; }
                    r["devices"].push_back(one);
                }
            }
            else if (cmd == "runs.list") {
                r["runs"] = json::array();
                const double now_t = station_->snapshot().t;
                for (auto& x : RunRecorder::list(dir_)) {
                    // 还在跑的那一炉，记录文件里还没有总时长：按「现在 − 这一炉开始」现算
                    double dur = x.duration_s;
                    const int rc = x.channel - 1;
                    if (x.running && rc >= 0 && rc < 2 && ch_[rc].rec->active()) dur = std::max(0.0, now_t - ch_[rc].rec_t0);
                    r["runs"].push_back({{"id", x.id}, {"name", x.name}, {"channel", x.channel}, {"running", x.running}, {"duration_s", dur}, {"started", x.started}});
                }
            }
            else if (cmd == "runs.export") {
                // 两个洞堵上（2026-11-29）：
                //   · out_dir 原来谁给什么路径就往哪儿写——PC 发一条就能让设备往盘上任意地方写文件。
                //     现在 PC 不许给 out_dir，只能导到数据目录下的 Exports；本机（触摸屏）照旧可以指定
                //   · ids 原来直接拼进路径，「../../别处」能把数据目录外面的东西读出来再导出去。现在必须是 runs.list 列得出来的炉号
                std::vector<std::string> ids;
                std::string bad;
                if (q.contains("ids") && q["ids"].is_array()) for (auto& x : q["ids"]) {
                    if (!x.is_string() || !run_exists(dir_, x.get<std::string>())) { bad = x.is_string() ? x.get<std::string>() : x.dump(); break; }
                    ids.push_back(x.get<std::string>());
                }
                const std::string out = q.value("out_dir", dir_ + "/Exports");
                // from_min / to_min：只导每一炉里这一段（从那一炉开始算的分钟）；不给就是整炉
                const double from_s = q.value("from_min", 0.0) * 60.0, to_s = q.contains("to_min") ? q.value("to_min", 0.0) * 60.0 : -1.0;
                if (remote && q.contains("out_dir")) r = fail("PC 不能指定导出目录：只能导到设备自己的导出目录（数据目录下的 Exports），再用 runs.files / runs.read 取走");
                else if (!bad.empty()) r = fail(compose("没有这一炉：{0}", {val(bad)}));
                else if (to_s >= 0 && to_s <= from_s) { r = fail("导出范围不对：结束要比开始晚"); }
                else { r["exported"] = RunRecorder::export_runs(dir_, ids, q.value("interval_s", 10), out, from_s, to_s); r["out_dir"] = out; }
            }
            else if (cmd == "gains.get") {
                const int gc = std::max(0, std::min(1, c));
                r["ch"] = gc + 1;
                r["tune"] = tune_params_json(settings_.tune[gc]);
                r["rows"] = json::array();
                for (auto& row : table_[gc].rows()) r["rows"].push_back({{"temp", row.temp}, {"kp", row.kp}, {"ki", row.ki}, {"kd", row.kd}, {"steady_bias", opt(row.steady_bias)}, {"heat_ratio", opt(row.heat_ratio)}});
            }
            else if (cmd == "gains.set" || cmd == "gains.reload") {
                const int gc = std::max(0, std::min(1, c));
                const StationSnapshot snap = station_->snapshot();
                bool busy = snap.ch[0].running || snap.ch[1].running || snap.ch[0].tuning || snap.ch[1].tuning;
                for (int k = 0; k < 2; k++) { const SeqState q2 = ch_[k].seq->status().state; busy = busy || q2 == SeqState::Running || q2 == SeqState::WaitingConfirm; }
                if (busy) r = fail("有通道正在控温、跑序列或自整定，停下来才能换增益表");
                else if (cmd == "gains.reload") {
                    GainTable t2 = GainTable::load(gain_path_[gc]);
                    if (t2.empty()) r = fail("盘上的增益表读不出来");
                    else station_->locked([&] { table_[gc] = t2; });
                } else {
                    std::vector<GainRow> rows;
                    std::string why;
                    if (!q.contains("rows") || !q["rows"].is_array() || q["rows"].empty() || q["rows"].size() > 16) why = "增益表要 1 到 16 行";
                    else for (auto& x : q["rows"]) {
                        GainRow g2;
                        g2.temp = x.value("temp", 0.0); g2.kp = x.value("kp", 0.0); g2.ki = x.value("ki", 0.0); g2.kd = x.value("kd", 0.0);
                        if (x.contains("steady_bias") && x["steady_bias"].is_number()) g2.steady_bias = x["steady_bias"].get<double>();
                        if (x.contains("heat_ratio") && x["heat_ratio"].is_number()) g2.heat_ratio = x["heat_ratio"].get<double>();
                        if (g2.temp < -60 || g2.temp > 250) why = "温度要在 −60 … 250 ℃ 之间";
                        else if (!(g2.kp > 0) || g2.ki < 0 || g2.kd < 0) why = "Kp 要大于 0，Ki、Kd 不能是负的";
                        else if (g2.heat_ratio && !(*g2.heat_ratio > 0)) why = "加热比要大于 0";
                        for (auto& o : rows) if (std::fabs(o.temp - g2.temp) < 0.05) why = "有两行是同一个温度";
                        rows.push_back(g2);
                    }
                    if (!why.empty()) r = fail(why);
                    else {
                        GainTable t2(rows);
                        if (!t2.save(gain_path_[gc])) r = fail("增益表没存进去（文件写不了）");
                        else station_->locked([&] { table_[gc] = t2; });
                    }
                }
            }
            else if (cmd == "tune.start") {
                const StationSnapshot snap = station_->snapshot();
                bool any_busy = snap.ch[0].running || snap.ch[1].running || snap.ch[0].tuning || snap.ch[1].tuning;
                for (int k = 0; k < 2; k++) { const SeqState q2 = ch_[k].seq->status().state; any_busy = any_busy || q2 == SeqState::Running || q2 == SeqState::WaitingConfirm; }
                const double cur_tj = snap.ch[c].tj;
                TuneOptions opt_t;
                opt_t.t_high = q.value("t_high", 65.0);
                opt_t.t_low = q.value("t_low", 10.0);
                opt_t.heat_duty = q.value("heat_duty", 60.0);
                opt_t.cool_duty = q.value("cool_duty", 80.0);
                opt_t.max_duty = cfg_[c].max_duty;
                opt_t.chiller_stop_delay_s = q.value("chiller_stop_delay_s", cfg_[c].sw.chiller_stop_delay_s);
                const SafetyLimits L = station_->limits(c);
                const Text chiller_why = chiller_problem();
                if (any_busy) r = fail("有通道正在运行（两个工位共用冷却水路，先把两个通道都停下来再开始自整定）");
                else if (!snap.comm_ok || !std::isfinite(cur_tj)) r = fail("当前读不到夹套温度，无法开始自整定");
                else if (!chiller_why.t.empty()) r = fail(compose("冷水机用不了，低温会整错：{0}（手动开的冷水机，请在「通信设置」里停用它再整定）", {chiller_why}));
                else if (opt_t.t_high < cur_tj + 10.0) r = fail("最高整定温度至少要比当前夹套温度高 10 ℃");
                else if (opt_t.t_high > L.tj_max - 10.0 || opt_t.t_high > 140.0) r = fail("最高整定温度过高（请设在 140 ℃ 以内且留 10 ℃ 安全余量）");
                else if (opt_t.t_low < L.tj_min + 5.0 || opt_t.t_low < -25.0 || opt_t.t_low > opt_t.t_high - 20.0) r = fail("最低制冷温度范围不对（需低于最高温度至少 20 ℃）");
                else {
                    tune_saved_[c] = false;
                    begin_run(c, "PID自整定", t);
                    station_->start_tune(c, opt_t, table_[c], settings_.tune[c].tw, settings_.tune[c].tau);
                    note("开始两段式硬件自整定");
                }
            }
            else if (cmd == "tune.stop") {
                station_->stop_tune(c);
                note("中止自整定");
            }
            else if (cmd == "tune.status") {
                const TuneStatus ts = station_->tune_status(c);
                r["ch"] = c + 1;
                r["phase"] = ts.phase_code;
                r["active"] = ts.active;
                r["progress"] = ts.progress;
                r["elapsed_s"] = ts.elapsed_s;
                r["tj"] = num(ts.tj);
                r["tr"] = opt(ts.tr);
                r["duty"] = ts.duty;
                r["side"] = ts.side == HeatSide::Tec ? "tec" : "heater";
                r["valve_open"] = ts.valve_open;
                r["note"] = ts.note;
                r["tune"] = tune_params_json(settings_.tune[c]);
                if (ts.result) {
                    json rows_j = json::array();
                    for (auto& row : ts.result->rows) rows_j.push_back({{"temp", row.temp}, {"kp", row.kp}, {"ki", row.ki}, {"kd", row.kd}, {"steady_bias", opt(row.steady_bias)}, {"heat_ratio", opt(row.heat_ratio)}});
                    r["result"] = {{"lh_s", ts.result->lh_s}, {"tau_h_s", ts.result->tau_h_s}, {"kh_mid", ts.result->kh_mid}, {"kc_mid", ts.result->kc_mid},
                                   {"rc_nom", ts.result->rc_nom}, {"heater_mom_gain", ts.result->heater_mom_gain},
                                   {"outer_identified", ts.result->outer_identified}, {"tw", ts.result->tw}, {"tau", ts.result->tau},
                                   {"outer_rmse", ts.result->outer_rmse}, {"cool_weak", ts.result->cool_weak}, {"summary", ts.result->summary}, {"rows", rows_j}};
                }
            }
            else r = fail(compose("不认识的命令：{0}", {val(cmd)}));
            // ── 记事件日志：做成了的、会改东西的命令，记一笔「谁、什么时候、做了什么」（话怎么写见 core_events.cpp）──
            if (r.value("ok", false) && !remote && from != "core" && c >= 0 && c < 2 && ch_[c].flow.on && from != ch_[c].flow.owner) {
                Chan::Flow& F = ch_[c].flow;
                const bool stop = cmd == "seq.end" || cmd == "seq.pause" || cmd == "temp.stop" || cmd == "dose.stop";
                const bool take = cmd == "seq.load" || cmd == "seq.start" || cmd == "seq.resume" || cmd == "temp.start" || cmd == "temp.reflux" ||
                                  cmd == "temp.profile" || cmd == "temp.setpoint" || cmd == "dose.start" || cmd == "tune.start";
                if ((stop || take) && F.local_action.empty()) {
                    F.local_action = stop ? cmd : "takeover"; F.local_who = who;
                    note_event(c, ev_src, ev_who, "flow.local", {F.local_action, F.name});
                }
            }
            if (r.value("ok", false)) {
                CmdCtx x;
                x.was_running = was_running; x.was_dosing = was_dosing; x.seq_busy = seq_busy; x.needs_ch = needs_ch;
                x.was_remote_ok = was_remote_ok; x.ss = ss;
                log_command(cmd, q, r, c, x, ev_src, ev_who);
            }
        }
    } catch (const std::exception& e) {
        r = fail(compose("处理命令时出错：{0}", {text_of(e)}));
    }
    if (q.contains("id")) r["id"] = q["id"];
    return r.dump();
}

// ── 账号：谁登录着、这条命令让不让下 ──
// 只管触摸屏这一头。PC 那头不在这儿拦：工作站有它自己的登录，它下的命令记的是它报上来的名字（hello），
// 能不能动这台设备由「允许远程控制」那个开关管。主程序自己下的（from = core，退出前停机）也不拦

const User* CoreApp::op() const {
    if (op_id_.empty()) return nullptr;
    const User* u = users_->find(op_id_);
    return u && !u->disabled ? u : nullptr;
}

json CoreApp::auth_json() const {
    json j = {{"required", require_login_}, {"user", nullptr}};
    if (const User* u = op()) j["user"] = {{"id", u->id}, {"name", u->name}, {"role", u->role}, {"must_change", u->must_change}};
    return j;
}

Text CoreApp::login_refusal(const std::string& cmd, const json& q, bool remote, const std::string& from) const {
    if (!require_login_ || remote || from == "core") return Text{};
    if (kReadOnly.count(cmd) || cmd.rfind("auth.", 0) == 0 || cmd.rfind("user.", 0) == 0) return Text{};
    // 不登录也能做的两件：确认报警（报警响着不能因为没人登录就按不掉），换界面语言（登录页上就要看得懂）
    const bool lang_only = cmd == "settings.set" && q.contains("ui_lang") && q.size() == 2;
    if (cmd == "alarm.ack" || lang_only) return Text{};
    const User* u = op();
    if (!u) return Text{"先登录才能操作", {}};
    if (u->must_change) return Text{"先把初始密码改掉才能操作", {}};
    if (u->role == "viewer") return Text{"这个账号只能查看，不能操作", {}};
    if (u->role == "admin") return Text{};
    // 操作员：能运行、编序列和配方、加料、导出；下面这些要管理员——安全限值、PID、通信和网络、设备名称、退出和重启
    static const std::set<std::string> admin_only = {"limits.set", "gains.set", "gains.reload", "tune.start", "sys.set_name", "sys.cert.regen",
                                                     "sys.exit", "sys.restart", "ports.scan", "ports.apply"};
    const bool admin_setting = cmd == "settings.set" && (q.contains("device") || q.contains("tcp") || q.contains("fast_boost_max") || q.contains("tune") || q.contains("limits"));
    if (admin_only.count(cmd) || cmd.rfind("net.", 0) == 0 || admin_setting) return Text{"这一项要管理员账号才能改", {}};
    return Text{};
}

static std::string lim1(double v) { char b[32]; std::snprintf(b, sizeof b, "%.1f", v); return b; }

// 暂停着改序列：新换上去的一步里的数出没出范围（写在这个文件里而不是 core_events.cpp：这几句要上屏，词表只扫这个文件）。温度看这个通道现在的安全限值（釜内那两条操作人收紧过的话按收紧后的算），
// 别的数照触摸屏编辑框的范围（ui/src/seq_page.inc 那张表）——PC 端走的是同一条命令，拦在核心这儿两边都管得住
Text CoreApp::step_out_of_range(const Step& s, int n, const SafetyLimits& lim) {
    const std::string no = std::to_string(n);
    auto out = [&](double v, double lo, double hi) { return !std::isfinite(v) || v < lo || v > hi; };
    if (s.kind == StepKind::Reactor && out(s.target.value, lim.tr_min, lim.tr_max))
        return compose("第 {0} 步的目标温度超出了安全限值（{1} … {2} ℃）", {val(no), val(lim1(lim.tr_min)), val(lim1(lim.tr_max))});
    if (s.kind == StepKind::Jacket && out(s.target.value, lim.tj_min, lim.tj_max))
        return compose("第 {0} 步的目标温度超出了安全限值（{1} … {2} ℃）", {val(no), val(lim1(lim.tj_min)), val(lim1(lim.tj_max))});
    if (s.kind == StepKind::Reactor || s.kind == StepKind::Jacket) {
        if (s.target.arrive == Arrive::Rate && out(s.target.rate_k_per_min, 0.01, 20)) return compose("第 {0} 步的升降温速率要在 0.01 … 20 ℃/min 之间", {val(no)});
        if (s.target.arrive == Arrive::Duration && out(s.target.duration_min, 1, 600)) return compose("第 {0} 步的到达用时要在 1 … 600 min 之间", {val(no)});
        // 速率还不能比这个通道的变温速率上限快：照着跑就是自己把联锁触发了
        if (s.target.arrive == Arrive::Rate && lim.rate_max_k_per_min > 0 && s.target.rate_k_per_min > lim.rate_max_k_per_min)
            return compose("第 {0} 步的升降温速率超过了变温速率上限 {1} K/min", {val(no), val(lim1(lim.rate_max_k_per_min))});
    }
    if (s.kind == StepKind::Crystal) {
        if (s.profile.empty() || s.profile.size() > 12) return compose("第 {0} 步的结晶曲线要 1 到 12 段", {val(no)});
        for (const ProfileSegment& g : s.profile) {
            if (out(g.target, lim.tr_min, lim.tr_max)) return compose("第 {0} 步的目标温度超出了安全限值（{1} … {2} ℃）", {val(no), val(lim1(lim.tr_min)), val(lim1(lim.tr_max))});
            if (out(g.minutes, 0, 6000)) return compose("第 {0} 步的结晶曲线里有一段的用时不对", {val(no)});
        }
    }
    if (s.kind == StepKind::Reflux && out(s.reflux_delta_k, 1, 30)) return compose("第 {0} 步的「夹套比釜内高」要在 1 … 30 K 之间", {val(no)});
    if ((s.kind == StepKind::Reflux || s.kind == StepKind::Wait) && out(s.minutes, 1, 600)) return compose("第 {0} 步的时长要在 1 … 600 min 之间", {val(no)});
    // 搅拌：温度步上 < 0 是「不变」；搅拌步自己必须给个数
    const bool has_stir = s.kind == StepKind::Reactor || s.kind == StepKind::Jacket || s.kind == StepKind::Reflux || s.kind == StepKind::Crystal || s.kind == StepKind::Stir;
    if (has_stir && (!std::isfinite(s.stir_rpm) || s.stir_rpm > 1000 || (s.kind == StepKind::Stir && s.stir_rpm < 0))) return compose("第 {0} 步的搅拌转速要在 0 … 1000 rpm 之间", {val(no)});
    if (s.kind == StepKind::Dose) {
        const DoseParams& d = s.dose;
        if (d.pump != 1 && d.pump != 2) return compose("第 {0} 步的加料泵只能是 1 或 2", {val(no)});
        if (d.mode == DoseMode::PhHold) {
            if (out(d.ph_target, 0, 14) || out(d.ph_band, 0.05, 2) || out(d.max_rate_ml_min, 0.01, 50) || out(d.max_volume_ml, 0.1, 500) || out(d.hold_min, 1, 600))
                return compose("第 {0} 步的 pH 反馈加料参数超出了范围", {val(no)});
        } else {
            if (out(d.volume_ml, 0.1, 500)) return compose("第 {0} 步的加料体积要在 0.1 … 500 mL 之间", {val(no)});
            if (d.mode == DoseMode::Rate && out(d.rate_ml_min, 0.01, 50)) return compose("第 {0} 步的加料流量要在 0.01 … 50 mL/min 之间", {val(no)});
        }
    }
    return Text{};
}

}  // namespace tec
