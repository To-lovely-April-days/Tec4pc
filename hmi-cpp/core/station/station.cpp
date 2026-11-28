#include "station.hpp"
#include "../util/clock_text.hpp"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <thread>

namespace tec {

Station::Station(ReactorHardware& hw, const GainTable& table, const ChannelConfig& cfg)
    : Station(hw, table, table, cfg, cfg) {}

Station::Station(ReactorHardware& hw, const GainTable& table0, const GainTable& table1, const ChannelConfig& cfg0, const ChannelConfig& cfg1)
    : hw_(hw), cfg_{cfg0, cfg1}, ctl_{ChannelController(table0, cfg0), ChannelController(table1, cfg1)} {}

void Station::set_channel_config(int ch, const ChannelConfig& cfg) {
    if (ch < 0 || ch > 1) return;
    std::lock_guard<std::mutex> g(m_);
    cfg_[ch] = cfg;
    if (!ctl_[ch].running()) ctl_[ch].set_config(cfg);
}

void Station::start_tune(int ch, const TuneOptions& opt, const GainTable& existing_table, double fb_tw, double fb_tau) {
    if (ch < 0 || ch > 1) return;
    std::lock_guard<std::mutex> g(m_);
    ctl_[ch].stop();
    tuner_[ch].start(opt, existing_table, fb_tw, fb_tau);
    started_locked(ch, "开始硬件自整定");
}

void Station::stop_tune(int ch) {
    if (ch < 0 || ch > 1) return;
    std::lock_guard<std::mutex> g(m_);
    if (!tuner_[ch].active()) return;
    tuner_[ch].abort();
    events_.push_back({snap_.t, ch, "中止自整定"});
}

TuneStatus Station::tune_status(int ch) const {
    if (ch < 0 || ch > 1) return {};
    std::lock_guard<std::mutex> g(m_);
    return tuner_[ch].status();
}

void Station::started_locked(int ch, const char* what) {
    begun_[ch] = false;              // 设备那边的开控动作放到下一拍在节拍线程里做：串口只让一个线程碰
    tr_missing_since_[ch] = -1;
    tr_hist_[ch].clear();
    snap_.ch[ch].running = ctl_[ch].running();
    snap_.ch[ch].tuning = tuner_[ch].active();
    events_.push_back({snap_.t, ch, what});
}

void Station::start(int ch, ControlMode mode, double setpoint) {
    Target t; t.value = setpoint;
    start(ch, mode, t);
}

void Station::start(int ch, ControlMode mode, const Target& target) {
    std::lock_guard<std::mutex> g(m_);
    ctl_[ch].start(mode, target);
    started_locked(ch, mode == ControlMode::Reactor ? "开始釜内控温" : "开始夹套控温");
}

void Station::start_reflux(int ch, double delta_k) {
    std::lock_guard<std::mutex> g(m_);
    ctl_[ch].start_reflux(delta_k);
    started_locked(ch, "开始蒸回流");
}

void Station::start_profile(int ch, const std::vector<ProfileSegment>& segs) {
    std::lock_guard<std::mutex> g(m_);
    ctl_[ch].start_profile(segs);
    started_locked(ch, "开始结晶曲线");
}

void Station::set_limits(int ch, const SafetyLimits& lim) { std::lock_guard<std::mutex> g(m_); lim_[ch] = lim; }
SafetyLimits Station::limits(int ch) const { std::lock_guard<std::mutex> g(m_); return lim_[ch]; }

std::vector<Alarm> Station::alarms() const {
    std::lock_guard<std::mutex> g(m_);
    std::vector<Alarm> out;
    for (auto& a : alarms_) if (!a.acked) out.push_back(a);
    for (auto& a : alarms_) if (a.acked) out.push_back(a);
    return out;
}

std::vector<int> Station::ack_alarm(int id, const std::string& by) {
    std::lock_guard<std::mutex> g(m_);
    std::vector<int> done;
    const double w = wall();
    for (auto& a : alarms_) if ((id < 0 || a.id == id) && !a.acked) {
        a.acked = true; a.ack_wall = w; a.ack_by = by;
        alarm_changes_.push_back({AlarmOp::Ack, a});
        done.push_back(a.id);
    }
    return done;
}

std::vector<AlarmChange> Station::take_alarm_changes() {
    std::lock_guard<std::mutex> g(m_);
    std::vector<AlarmChange> out;
    out.swap(alarm_changes_);
    return out;
}

void Station::restore_alarms(const std::vector<Alarm>& list, int next_id) {
    std::lock_guard<std::mutex> g(m_);
    const double w = wall();
    alarms_ = list;
    // 重启以前报的：核心的时间从 0 重新数了，按墙上的钟折算成「现在的核心时间」往前推多少秒，
    // 界面拿「现在 − (核心现在 − 报警那一刻)」算钟点，照样对得上
    for (auto& a : alarms_) a.t = snap_.t - std::max(0.0, w - a.raised_wall);
    next_alarm_ = std::max(next_alarm_, next_id);
    for (auto& a : alarms_) next_alarm_ = std::max(next_alarm_, a.id + 1);
}

double Station::wall() const { return wall_clock ? wall_clock() : wall_now(); }

static std::string f1(double v) { char b[32]; std::snprintf(b, sizeof b, "%.1f", v); return b; }

// 把 {0} {1} … 换成给的数。核心只用它拼中文那一份；界面那边拿原句查完词表再填一遍
static std::string fill(const std::string& tmpl, const std::vector<std::string>& args) {
    std::string out = tmpl;
    for (size_t i = 0; i < args.size(); i++) {
        const std::string mark = "{" + std::to_string(i) + "}";
        for (size_t p = out.find(mark); p != std::string::npos; p = out.find(mark, p + args[i].size()))
            out.replace(p, mark.size(), args[i]);
    }
    return out;
}

// 报警的话分成「原句 + 数」两件交出去：屏上换了语言，界面按原句查词表、把数填回去。
// 不这么分的话，拼好的整句对不上任何一条词条，德语界面上也只能看见一句中文
void Station::trip(int ch, double t, const std::string& key, const std::string& title_t, const std::vector<std::string>& args) {
    raise_locked(ch, t, key, title_t, args, "停止控温，搅拌保持");
    stop_locked(ch, "安全联锁：" + alarms_.back().title);
}

void Station::raise_locked(int ch, double t, const std::string& key, const std::string& title_t, const std::vector<std::string>& args, const std::string& action) {
    Alarm a;
    a.id = next_alarm_++; a.t = t; a.ch = ch; a.key = key;
    a.title_t = title_t; a.args = args; a.title = fill(title_t, args);
    a.action = action;
    a.raised_wall = wall();
    alarms_.push_back(a);
    alarm_changes_.push_back({AlarmOp::Raise, a});
    // 内存里最多留 200 条（全部的在盘上，见 core/data/alarm_store）。先丢最早的、已经了结的那些；
    // 没了结的不丢——丢了弹窗就再也叫不出来了
    if (alarms_.size() > 200) {
        auto it = alarms_.begin();
        while (it != alarms_.end() && it->active()) ++it;
        alarms_.erase(it != alarms_.end() ? it : alarms_.begin());
    }
}

// 报警的「情况没了」：读数回到限值以内（温度留 0.5 K 的余量，免得读数在限值上下抖，一会儿没了一会儿又有）、
// 读数又有了、通信恢复了。只记一次，之后不再变回去——同样的情况再出现是另一条新报警
void Station::check_cleared(bool ok, const ReactorReadings& r) {
    const double w = wall();
    for (auto& a : alarms_) {
        if (a.cleared) continue;
        bool gone = false;
        if (a.key == "comm:rd105") gone = ok;
        else if (ok && a.ch >= 0 && a.ch < 2) {
            const int c = a.ch;
            const std::string n = std::to_string(c + 1);
            const SafetyLimits& L = lim_[c];
            const auto& tr = r.tr[c];
            const double tj = r.tj[c];
            if (a.key == "ot:" + n) gone = tr && *tr <= L.tr_max - 0.5;
            else if (a.key == "ut:" + n) gone = tr && *tr >= L.tr_min + 0.5;
            else if (a.key == "ot:tj:" + n) gone = !std::isnan(tj) && tj <= L.tj_max - 0.5;
            else if (a.key == "ut:tj:" + n) gone = !std::isnan(tj) && tj >= L.tj_min + 0.5;
            else if (a.key == "sensor:tr:" + n) gone = tr.has_value();
            else if (a.key == "coolant:" + n) gone = r.coolant_c && *r.coolant_c <= L.tc_max - 0.5;
            else if (a.key == "rate:" + n) {
                const auto& h = rate_hist_[c];
                if (L.rate_max_k_per_min <= 0) gone = true;
                else if (h.size() >= 2 && h.back().first - h.front().first >= 30.0) {
                    const double rate = (h.back().second - h.front().second) / (h.back().first - h.front().first) * 60.0;
                    gone = std::fabs(rate) <= L.rate_max_k_per_min;
                }
            }
        }
        if (gone) { a.cleared = true; a.cleared_wall = w; alarm_changes_.push_back({AlarmOp::Clear, a}); }
    }
}

// 安全层：和控温算法分开，只看读数和限值。算法出了错、目标给错了，这一层照样拦得住。
void Station::check_safety(int ch, double t, const ReactorReadings& r) {
    const bool ctl_on = ctl_[ch].running();
    const bool tune_on = tuner_[ch].active();
    if (!ctl_on && !tune_on) return;
    const SafetyLimits& L = lim_[ch];
    const double tj = r.tj[ch];
    // 冷媒过热只在这一路正用 TEC 制冷时才算数：加热棒升温用不着冷却水，水温高低和它没关系
    if (r.coolant_c && *r.coolant_c > L.tc_max && snap_.ch[ch].side == HeatSide::Tec && snap_.ch[ch].output_on && snap_.ch[ch].duty > 0)
        return trip(ch, t, "coolant:" + std::to_string(ch + 1), "冷媒温度过高 {0} ℃（上限 {1} ℃，TEC 的热排不出去）", {f1(*r.coolant_c), f1(L.tc_max)});
    if (tj > L.tj_max) return trip(ch, t, "ot:tj:" + std::to_string(ch + 1), "Tj 超过上限 {0} ℃（实测 {1} ℃）", {f1(L.tj_max), f1(tj)});
    if (tj < L.tj_min) return trip(ch, t, "ut:tj:" + std::to_string(ch + 1), "Tj 低于下限 {0} ℃（实测 {1} ℃）", {f1(L.tj_min), f1(tj)});
    if (r.tr[ch]) {
        const double tr = *r.tr[ch];
        tr_missing_since_[ch] = -1;
        if (tr > L.tr_max) return trip(ch, t, "ot:" + std::to_string(ch + 1), "Tr 超过上限 {0} ℃（实测 {1} ℃）", {f1(L.tr_max), f1(tr)});
        if (tr < L.tr_min) return trip(ch, t, "ut:" + std::to_string(ch + 1), "Tr 低于下限 {0} ℃（实测 {1} ℃）", {f1(L.tr_min), f1(tr)});
        auto& hst = tr_hist_[ch];
        hst.push_back({t, tr});
        while (hst.front().first < t - 60.0) hst.pop_front();
        if (ctl_on && L.rate_max_k_per_min > 0 && t - hst.front().first >= 30.0) {      // 至少攒够 30 s 才算，免得一两个读数的抖动就跳
            const double rate = (tr - hst.front().second) / (t - hst.front().first) * 60.0;
            if (std::fabs(rate) > L.rate_max_k_per_min) return trip(ch, t, "rate:" + std::to_string(ch + 1), "釜内变温速率超过上限 {0} K/min（实测 {1} K/min）", {f1(L.rate_max_k_per_min), f1(rate)});
        }
    } else if (ctl_on && ctl_[ch].mode() != ControlMode::Jacket) {
        // 釜内控温、蒸回流、结晶都要釜内读数；夹套控温与自整定（允许空釜整内环）不要
        if (tr_missing_since_[ch] < 0) tr_missing_since_[ch] = t;
        else if (t - tr_missing_since_[ch] >= L.tr_lost_grace_s) return trip(ch, t, "sensor:tr:" + std::to_string(ch + 1), "釜内温度连续 {0} s 读不到", {f1(L.tr_lost_grace_s)});
    }
}

void Station::set_setpoint(int ch, double setpoint) {
    std::lock_guard<std::mutex> g(m_);
    ctl_[ch].set_setpoint(setpoint);
}

void Station::stop(int ch) {
    std::lock_guard<std::mutex> g(m_);
    stop_locked(ch, "停止控温");
}

void Station::stop_locked(int ch, const std::string& why) {
    const bool was_ctl = ctl_[ch].running();
    const bool was_tune = tuner_[ch].active();
    if (!was_ctl && !was_tune) return;
    if (was_ctl) ctl_[ch].stop();
    if (was_tune) tuner_[ch].force_stop(why);
    events_.push_back({snap_.t, ch, why});
}

StationSnapshot Station::snapshot() const {
    std::lock_guard<std::mutex> g(m_);
    return snap_;
}

std::vector<StationEvent> Station::take_events() {
    std::lock_guard<std::mutex> g(m_);
    std::vector<StationEvent> out(events_.begin(), events_.end());
    events_.clear();
    return out;
}

void Station::step() {
    std::lock_guard<std::mutex> g(m_);
    const double t = k_ * cfg_[0].inner_period_s;
    snap_.t = t;
    ReactorReadings r;
    bool ok = true;
    try {
        r = hw_.read();
        fails_ = 0;
    } catch (const std::exception& e) {
        ok = false;
        fails_++;
        snap_.problem = std::string("读不到温控器：") + e.what();
        if (fails_ == max_comm_failures) {
            // 读不到温度还继续出力是不能接受的：停控。真有通道被这一下停掉，就报一条整机的报警——
            // 原来只记一条事件，屏上看着就是「控温自己停了」，人不知道为什么（两个通道都闲着时不报，免得一开机没接线就弹窗）
            const bool was = ctl_[0].running() || ctl_[1].running() || tuner_[0].active() || tuner_[1].active();
            for (int ch = 0; ch < 2; ch++) stop_locked(ch, "连续读不到温控器，已停止控温");
            if (was) raise_locked(-1, t, "comm:rd105", "温控器连续 {0} s 读不到，已停止控温", {f1(max_comm_failures * cfg_[0].inner_period_s)}, "停止控温，搅拌保持");
        }
    }
    snap_.comm_ok = ok;
    if (ok) { snap_.problem = r.problem; snap_.board_c = r.board_c; snap_.coolant_c = r.coolant_c; }
    for (int ch = 0; ch < 2; ch++) {
        auto& h = rate_hist_[ch];
        if (ok && r.tr[ch]) { h.push_back({t, *r.tr[ch]}); while (h.front().first < t - 60.0) h.pop_front(); }
        else h.clear();       // 断过一下就从头攒，别拿隔着空档的两点算斜率
    }
    check_cleared(ok, r);
    bool valve = false, chiller = false;
    for (int ch = 0; ch < 2; ch++) {
        ChannelSnapshot& s = snap_.ch[ch];
        if (ok) { s.tj = r.tj[ch]; s.tr = r.tr[ch]; }
        if (ok && !std::isnan(r.tj[ch])) check_safety(ch, t, r);
        const bool run = ctl_[ch].running();
        const bool tuning = tuner_[ch].active();
        try {
            if (run && ok && !std::isnan(r.tj[ch])) {
                if (!begun_[ch]) { hw_.begin_control(ch); begun_[ch] = true; }
                const ChannelCommand cmd = ctl_[ch].tick(r.tj[ch], r.tr[ch]);
                hw_.apply(ch, cmd);
                for (auto& n : cmd.notes) events_.push_back({t, ch, n});
                s.jacket_sp = cmd.jacket_sp; s.duty = cmd.device_duty; s.side = cmd.side; s.output_on = cmd.output_on;
                if (const OuterLoop* o = ctl_[ch].outer()) { s.b_hat = o->b(); s.tau_hat = o->tau(); s.boost = o->boost(); s.peak = o->peak(); }
                valve = valve || cmd.valve_open;
                chiller = chiller || cmd.chiller == ChillerState::Starting || cmd.chiller == ChillerState::Running;
            } else if (tuning && ok && !std::isnan(r.tj[ch])) {
                if (!begun_[ch]) { hw_.begin_control(ch); begun_[ch] = true; }
                const TuneStepOut ts = tuner_[ch].tick(cfg_[ch].inner_period_s, r.tj[ch], r.tr[ch]);
                ChannelCommand cmd;
                cmd.device_duty = ts.device_duty;
                cmd.output_on = ts.output_on;
                cmd.side = ts.side;
                cmd.valve_open = ts.valve_open;
                cmd.chiller = ts.chiller;
                cmd.jacket_sp = ts.target_preview;
                hw_.apply(ch, cmd);
                for (auto& n : ts.notes) events_.push_back({t, ch, n});
                s.jacket_sp = cmd.jacket_sp; s.duty = cmd.device_duty; s.side = cmd.side; s.output_on = cmd.output_on;
                valve = valve || cmd.valve_open;
                chiller = chiller || cmd.chiller == ChillerState::Starting || cmd.chiller == ChillerState::Running;
            } else if (!run && !tuning && begun_[ch]) {
                hw_.end_control(ch);         // 刚停下来的这一拍：关输出、断开这一路的两只继电器
                begun_[ch] = false;
                s.duty = 0; s.output_on = false;
            }
            // 在控但这一拍没读到数：什么都不写，设备保持上一拍的输出；连续读不到由上面的计数停控
        } catch (const std::exception& e) {
            snap_.problem = std::string("写设备出错：") + e.what();
            snap_.comm_ok = false;
        }
        s.running = ctl_[ch].running();
        s.tuning = tuner_[ch].active();
        s.mode = ctl_[ch].mode();
        s.setpoint = s.tuning ? s.jacket_sp : ctl_[ch].setpoint();
        s.setpoint_now = s.tuning ? s.jacket_sp : ctl_[ch].setpoint_now();
        s.segment = ctl_[ch].segment_index();
        s.segment_remaining_s = ctl_[ch].segment_remaining_s();
        s.ramp_done = ctl_[ch].ramp_done();
        s.profile_done = ctl_[ch].profile_done();
        if (s.running && s.mode == ControlMode::Crystal) { s.profile = ctl_[ch].profile(); s.profile_start = ctl_[ch].profile_start(); }
        else s.profile.clear();
    }
    try {
        hw_.set_water(valve, chiller);
        snap_.valve_open = valve; snap_.chiller_run = chiller;
    } catch (const std::exception& e) {
        snap_.problem = std::string("写冷却水出错：") + e.what();
        snap_.comm_ok = false;
    }
    k_++;
}

void Station::run(const std::atomic<bool>& quit) {
    using clock = std::chrono::steady_clock;
    const auto period = std::chrono::duration_cast<clock::duration>(std::chrono::duration<double>(cfg_[0].inner_period_s));
    auto next = clock::now();
    while (!quit.load()) {
        step();
        next += period;                       // 按固定的时刻表走，不是「干完再睡 0.5 s」：通信慢了不会让节拍越拖越长
        const auto now = clock::now();
        if (next < now) next = now;           // 这一拍超时了：不补拍，从现在重新排
        std::this_thread::sleep_until(next);
    }
    stop(0); stop(1);
    step();                                   // 再跑一拍，把「停控」真正写到设备上
}

}  // namespace tec
