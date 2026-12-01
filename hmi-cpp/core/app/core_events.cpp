// 整机事件日志（events 命令）里每一条「给人看的那句话」怎么写，都在这个文件里。
//
// 为什么单拎出来：这些话只进日志、给 PC 和事后查的人看，触摸屏上不显示；而界面的词表工具
// （ui/tools/strings.py）会把 core_app.cpp 里所有的中文字面量都当成「屏上要翻的话」收进去——
// 「，目标 」「 步）」这种拼句子的碎片收进去了翻不了，还会把英文界面的「译完几成」拉低。
// 放在这个它不扫的文件里，两边都干净。
#include "core_app.hpp"
#include "../../third_party/nlohmann/json.hpp"
#include <algorithm>
#include <cmath>
#include <cstdio>

using json = nlohmann::json;

namespace tec {

namespace {
std::string f1s(double v) { char b[32]; std::snprintf(b, sizeof b, "%.1f", v); return b; }
std::string f0s(double v) { char b[32]; std::snprintf(b, sizeof b, "%.0f", v); return b; }

const char* step_kind_name(StepKind k) {
    switch (k) {
        case StepKind::Reactor: return "釜内温度"; case StepKind::Jacket: return "夹套温度"; case StepKind::Reflux: return "蒸回流";
        case StepKind::Crystal: return "结晶"; case StepKind::Stir: return "搅拌转速"; case StepKind::Wait: return "等待";
        case StepKind::Dose: return "加料"; default: return "暂停确认";
    }
}

std::string f2s(double v) { char b[32]; std::snprintf(b, sizeof b, "%.2f", v); return b; }

// 一步写成一句话，改序列的事件里用：「釜内温度 60.0 ℃，按 1.00 ℃/min」「加料 泵 1，20.0 mL，0.50 mL/min」。
// 这种步骤用得着的数都要写出来——事件是拿来回答「从什么改成了什么」的，只写个步骤类型等于没记
std::string step_text(const Step& s) {
    std::string t = step_kind_name(s.kind);
    auto stir = [&]() { return s.stir_rpm >= 0 ? "，搅拌 " + f0s(s.stir_rpm) + " rpm" : std::string(); };
    switch (s.kind) {
        case StepKind::Reactor: case StepKind::Jacket:
            t += " " + f1s(s.target.value) + " ℃";
            if (s.target.arrive == Arrive::Rate) t += "，按 " + f2s(s.target.rate_k_per_min) + " ℃/min";
            else if (s.target.arrive == Arrive::Duration) t += "，" + f0s(s.target.duration_min) + " min 内到";
            else t += "，尽快到达";
            return t + stir();
        case StepKind::Reflux: return t + " 夹套比釜内高 " + f1s(s.reflux_delta_k) + " K，" + f0s(s.minutes) + " min" + stir();
        case StepKind::Crystal: {
            t += " " + std::to_string(s.profile.size()) + " 段：";
            for (size_t i = 0; i < s.profile.size(); i++) t += (i ? " → " : "") + f1s(s.profile[i].target) + " ℃ / " + f0s(s.profile[i].minutes) + " min";
            return t + stir();
        }
        case StepKind::Stir: return t + " " + f0s(std::max(0.0, s.stir_rpm)) + " rpm";
        case StepKind::Wait: return t + " " + f0s(s.minutes) + " min";
        case StepKind::Dose: {
            const DoseParams& d = s.dose;
            t += " 泵 " + std::to_string(d.pump) + (d.liquid.empty() ? std::string() : "（" + d.liquid + "）");
            if (d.mode == DoseMode::PhHold) return t + "，pH 反馈 " + f2s(d.ph_target) + " ± " + f2s(d.ph_band) + "，最大 " + f2s(d.max_rate_ml_min) + " mL/min、" + f1s(d.max_volume_ml) + " mL，维持 " + f0s(d.hold_min) + " min";
            if (d.mode == DoseMode::AtOnce) return t + "，一次加入 " + f1s(d.volume_ml) + " mL";
            return t + "，" + f1s(d.volume_ml) + " mL，" + f2s(d.rate_ml_min) + " mL/min";
        }
        default: return t + (s.message.empty() ? std::string() : "「" + s.message + "」");
    }
}
}  // namespace

void CoreApp::log_event(int ch0, const std::string& source, const std::string& who, const std::string& kind, const std::string& text, int alarm_id, const std::string& alarm_key) {
    if (!events_) return;
    EventRec e;
    e.ch = ch0 >= 0 && ch0 < 2 ? ch0 + 1 : 0;
    e.source = source; e.who = who; e.kind = kind; e.text = text;
    if (ch0 >= 0 && ch0 < 2 && ch_[ch0].rec && ch_[ch0].rec->active()) e.run = ch_[ch0].rec->id();
    e.alarm_id = alarm_id; e.alarm_key = alarm_key;
    events_->add(e);
}

std::string CoreApp::step_line(const Step& s) { return step_text(s); }
std::string CoreApp::num_text(double v) { return f1s(v); }

void CoreApp::note_event(int ch0, const std::string& source, const std::string& who, const std::string& kind, const std::vector<std::string>& a) {
    auto at = [&](size_t i) { return i < a.size() ? a[i] : std::string(); };
    std::string text;
    if (kind == "run.begin") text = "这一炉开始记录：" + at(0);
    else if (kind == "run.end") text = "这一炉结束记录：" + at(0);
    else if (kind == "tune.done") text = "自整定完成：" + at(0);
    else if (kind == "sys.set_name") text = "设备名称改为「" + at(0) + "」（原来是「" + at(1) + "」）";
    // 网络那一页上做的事（只有站在机器跟前的人能做，所以 who 一直是触摸屏）
    else if (kind == "net.connect") text = "连接无线网络「" + at(0) + "」";
    else if (kind == "net.forget") text = "忘记无线网络「" + at(0) + "」";
    else if (kind == "net.disconnect") text = "断开无线网络";
    else if (kind == "net.wifi") text = at(0) == "on" ? "打开无线网卡" : "关闭无线网卡";
    else if (kind == "net.lan") text = a.size() < 2 ? "有线网口改成自动获取地址"
                                                    : "有线网口地址改为 " + at(0) + " / " + at(1) +
                                                      (at(2).empty() ? std::string() : "，网关 " + at(2));
    // Helm 接管工位（用户 2026-12-01 定的）
    else if (kind == "flow.begin") text = "Helm 接管工位：「" + at(0) + "」，安全温度 " + at(1) + " ℃，电脑断开后等 " + at(2) + " min 重连";
    else if (kind == "flow.step") text = "Helm 下发一步：" + at(0) + (at(1).empty() || at(1) == at(0) ? std::string() : "（" + at(1) + "）");
    else if (kind == "flow.end") text = at(1) == "stopped" ? "Helm 交还工位：「" + at(0) + "」中途停止，已转到安全温度 " + at(2) + " ℃" : "Helm 交还工位：「" + at(0) + "」跑完了";
    else if (kind == "flow.ack") text = "Helm 确认了「" + at(0) + "」的结果，交还工位";
    else if (kind == "flow.local") text = at(0) == "takeover" ? "电脑断开时触摸屏接手了这个工位（原来 Helm 在跑「" + at(1) + "」）"
                                                               : "Helm 在跑「" + at(1) + "」时触摸屏上按了停（" + at(0) + "）：Helm 连回来会看到，按「中途停止」处理";
    else if (kind == "flow.link_lost") text = "电脑断开：Helm 的流程「" + at(0) + "」保持在当前状态，等 " + at(1) + " min 重连";
    else if (kind == "flow.link_back") text = "电脑连回来了，Helm 接着控制「" + at(0) + "」";
    else if (kind == "flow.safe_stop") text = "收尾：" + (at(0).empty() ? std::string("Helm 走了「中途停止」") : at(0)) + "；停加料，转到安全温度 " + at(1) + " ℃，搅拌保持";
    else text = at(0);
    log_event(ch0, source, who, kind, text);
}

void CoreApp::drain_alarms(const std::string& source, const std::string& who) {
    for (const AlarmChange& c : station_->take_alarm_changes()) {
        alarm_store_->record(c);
        const Alarm& a = c.alarm;
        if (c.op == AlarmOp::Raise) log_event(a.ch, "core", "", "alarm.raised", a.title, a.id, a.key);
        else if (c.op == AlarmOp::Clear) log_event(a.ch, "core", "", "alarm.cleared", "报警的情况已经没了：" + a.title, a.id, a.key);
        else log_event(a.ch, source, who, "alarm.ack", "确认报警：" + a.title, a.id, a.key);
    }
}

void CoreApp::watch_changes() {
    const AuxSnapshot a = aux_->snapshot();
    for (int c = 0; c < 2; c++) {
        const SeqStatus q = ch_[c].seq->status();
        const SeqState prev = seen_seq_[c];
        const bool live = q.state == SeqState::Running || q.state == SeqState::WaitingConfirm;
        const bool was_live = prev == SeqState::Running || prev == SeqState::WaitingConfirm || prev == SeqState::Paused;
        const auto& steps = ch_[c].seq->steps();
        // 换步：从头开始（不在跑 → 在跑）或者走到了下一步。暂停以后继续不算换步
        if (live && (!was_live || q.index != seen_step_[c]) && q.index >= 0 && q.index < static_cast<int>(steps.size()))
            log_event(c, "core", "", "seq.step", "进入第 " + std::to_string(q.index + 1) + " 步（" + step_kind_name(steps[q.index].kind) + "）");
        if (q.state == SeqState::WaitingConfirm && prev != SeqState::WaitingConfirm && prev != SeqState::Paused)
            log_event(c, "core", "", "seq.wait_confirm", "等操作人确认：" + q.note);
        if (q.state == SeqState::Done && prev != SeqState::Done) log_event(c, "core", "", "seq.done", "序列做完了（共 " + std::to_string(q.count) + " 步），温度保持中");
        if (q.state == SeqState::Faulted && prev != SeqState::Faulted) log_event(c, "core", "", "seq.fault", q.note);
        seen_seq_[c] = q.state;
        seen_step_[c] = q.index;
        // 加料开始 / 结束：不管是手动下的还是序列里的加料步，泵真的开了、停了都记
        const DoseStatus& d = a.dose[c];
        if (d.active && !seen_dose_[c])
            log_event(c, "core", "", "dose.started", d.mode == DoseMode::PhHold ? "开始 pH 反馈加料：泵 " + std::to_string(d.pump) + "，最多 " + f1s(d.target_ml) + " mL"
                                                                              : "开始加料：泵 " + std::to_string(d.pump) + "，" + f1s(d.target_ml) + " mL");
        if (!d.active && seen_dose_[c])
            log_event(c, "core", "", "dose.done", "加料结束：加了 " + f1s(d.dosed_ml) + " mL" + (d.note.empty() ? std::string() : "（" + d.note + "）"));
        seen_dose_[c] = d.active;
    }
}

// 做成了的、会改东西的命令记一条。本来就没在做的「停」（停控温、停加料、结束序列）不记：
// 退出时主程序挨个停一遍，不该记一串空操作
void CoreApp::log_command(const std::string& cmd, const json& q, const json& r, int c, const CmdCtx& x, const std::string& src, const std::string& who) {
    std::string text;
    auto num_or = [&](const char* k, double d) { return q.contains(k) && q[k].is_number() ? q[k].get<double>() : d; };
    const bool chan = c >= 0 && c < 2;
    if (cmd == "temp.start") {
        const std::string arrive = q.contains("arrive") && q["arrive"].is_string() ? q["arrive"].get<std::string>() : "fast";
        const std::string mode = q.contains("mode") && q["mode"].is_string() ? q["mode"].get<std::string>() : "reactor";
        text = std::string(mode == "jacket" ? "开始夹套控温" : "开始釜内控温") + "，目标 " + f1s(num_or("target", 0.0)) + " ℃" +
               (arrive == "rate" ? "，按 " + f1s(num_or("rate_k_per_min", 0.0)) + " K/min" : arrive == "duration" ? "，" + f1s(num_or("duration_min", 0.0)) + " min 内到" : std::string());
    }
    else if (cmd == "temp.reflux") text = "开始蒸回流，夹套比釜内高 " + f1s(num_or("delta_k", 8.0)) + " K";
    else if (cmd == "temp.profile" && chan) text = "开始结晶曲线（" + std::to_string(ch_[c].manual_profile.size()) + " 段）";
    else if (cmd == "temp.setpoint") text = "目标改为 " + f1s(num_or("target", 0.0)) + " ℃";
    else if (cmd == "temp.stop" && x.was_running) text = "停止控温";
    else if (cmd == "stir.set") text = num_or("rpm", 0.0) > 0 ? "搅拌设为 " + f0s(num_or("rpm", 0.0)) + " rpm" : "停止搅拌";
    else if (cmd == "dose.start" && chan) { const DoseStatus d = aux_->snapshot().dose[c]; text = "手动加料：泵 " + std::to_string(d.pump) + "，" + f1s(d.target_ml) + " mL"; }
    else if (cmd == "dose.stop" && x.was_dosing) text = "停止加料";
    // 暂停着改序列那一种已经在命令那儿记过一条 seq.edit 了（带着改了什么），这里不再记一条「装入」
    else if (cmd == "seq.load" && chan && x.ss != SeqState::Paused) text = "装入序列（" + std::to_string(ch_[c].seq->steps().size()) + " 步）";
    else if (cmd == "seq.start" && chan) text = "开始序列「" + (q.contains("name") && q["name"].is_string() ? q["name"].get<std::string>() : std::string("未命名序列")) + "」（" + std::to_string(ch_[c].seq->steps().size()) + " 步）";
    else if (cmd == "seq.pause" && chan) text = "暂停序列（第 " + std::to_string(ch_[c].seq->status().index + 1) + " 步）";
    else if (cmd == "seq.resume" && chan) text = "继续序列（第 " + std::to_string(ch_[c].seq->status().index + 1) + " 步）";
    else if (cmd == "seq.end" && (x.seq_busy || x.ss == SeqState::Done)) text = "结束序列";
    else if (cmd == "seq.finish_step" && chan) text = "提前结束这一步（第 " + std::to_string(ch_[c].seq->status().index + (ch_[c].seq->status().state == SeqState::Done ? 1 : 0)) + " 步结束）";
    else if (cmd == "seq.confirm" && x.ss == SeqState::WaitingConfirm && chan) text = "确认继续（第 " + std::to_string(ch_[c].seq->status().index + 1) + " 步）";
    else if (cmd == "mark.add" && chan && !ch_[c].marks.empty()) text = "时间标记：" + ch_[c].marks.back().text;
    else if (cmd == "lamp.set" && chan) text = ch_[c].lamp ? "开照明" : "关照明";
    else if (cmd == "limits.set" && chan) { const SafetyLimits L = station_->limits(c); text = "安全限值改为：Tr " + f1s(L.tr_min) + " … " + f1s(L.tr_max) + " ℃，变温速率上限 " + f1s(L.rate_max_k_per_min) + " K/min"; }
    else if (cmd == "tune.start") text = "开始 PID 自整定";
    else if (cmd == "tune.stop") text = "中止 PID 自整定";
    else if (cmd == "gains.set") text = "改了增益表";
    else if (cmd == "gains.reload") text = "从盘上重读增益表";
    else if (cmd == "recipe.save") text = "存配方「" + q.value("name", std::string()) + "」";
    else if (cmd == "recipe.delete") text = "删配方「" + q.value("name", std::string()) + "」";
    else if (cmd == "profile.set" && chan) text = "改手动结晶曲线（" + std::to_string(ch_[c].manual_profile.size()) + " 段）";
    else if (cmd == "ports.apply") text = "按自动检测的结果改了设备串口";
    else if (cmd == "sys.cert.regen") text = "重新生成了设备证书";
    else if (cmd == "runs.export") text = "导出 " + std::to_string(r.value("exported", 0)) + " 炉记录";
    else if (cmd == "export.copy") text = "导出目录拷到了 " + r.value("to", std::string());
    if (!text.empty()) {
        // 带通道的命令记到那个通道上；gains.* 不带 ch 时是整机的事
        const bool per_ch = q.contains("ch") || x.needs_ch;
        log_event(per_ch && chan ? c : -1, src, who, cmd, text);
    }
    if (cmd == "settings.set" && settings_.tcp.allow_remote_control != x.was_remote_ok)
        log_event(-1, src, who, "remote.allow", settings_.tcp.allow_remote_control ? "打开了「允许远程控制」：PC 可以下命令了" : "关掉了「允许远程控制」：PC 只能看");
    else if (cmd == "settings.set") {
        std::string keys;
        for (auto it = q.begin(); it != q.end(); ++it) if (it.key() != "cmd" && it.key() != "id") keys += (keys.empty() ? "" : "、") + it.key();
        log_event(-1, src, who, "settings.set", "改了设置：" + keys);
    }
}

// 暂停着改序列这件事写成一句话：第几步从什么改成了什么、加了哪步、删了哪步。按位置一格一格比——
// 在中间插一步，后面几步都会写成「改」，啰嗦一点，但每一句都是真的；猜「这其实是插入」猜错了反而是假话。
// first = 第一个还没开始的步（从 0 数），它前面的不许动，不用比。一处都没变返回空
std::string CoreApp::seq_edit_text(const std::vector<Step>& before, const std::vector<Step>& after, int first) {
    std::string out;
    auto add = [&](const std::string& one) { out += (out.empty() ? "" : "；") + one; };
    const int n = static_cast<int>(std::max(before.size(), after.size()));
    for (int i = std::max(0, first); i < n; i++) {
        const bool was = i < static_cast<int>(before.size()), now = i < static_cast<int>(after.size());
        const std::string no = "第 " + std::to_string(i + 1) + " 步";
        if (was && now) { if (!same_step(before[i], after[i])) add(no + "从「" + step_text(before[i]) + "」改成「" + step_text(after[i]) + "」"); }
        else if (now) add("新增" + no + "「" + step_text(after[i]) + "」");
        else add("删掉原来的" + no + "「" + step_text(before[i]) + "」");
    }
    if (out.empty()) return out;
    return "暂停中改序列（现在共 " + std::to_string(after.size()) + " 步）：" + out;
}

}  // namespace tec
