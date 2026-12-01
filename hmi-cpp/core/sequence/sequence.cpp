#include "sequence.hpp"
#include <algorithm>
#include <cmath>

namespace tec {

// 序列还占着这个通道：跑着、等人确认、或者暂停着。这三种状态下不许从头再开；换步骤只有暂停着时许，见 load_refusal
static bool seq_holds_channel(SeqState s) {
    return s == SeqState::Running || s == SeqState::WaitingConfirm || s == SeqState::Paused;
}

static bool near(double a, double b) { return std::fabs(a - b) < 1e-9; }

// 只比这种步骤用得着的那几项：界面把序列要回去、改完再送回来，用不着的项它可能照默认值填，
// 那不算「改了」（和 store.cpp 里存盘时每种步骤只写自己那几项是同一张表）
bool same_step(const Step& a, const Step& b) {
    if (a.kind != b.kind) return false;
    switch (a.kind) {
        case StepKind::Reactor: case StepKind::Jacket:
            return near(a.target.value, b.target.value) && a.target.arrive == b.target.arrive && near(a.target.rate_k_per_min, b.target.rate_k_per_min) &&
                   near(a.target.duration_min, b.target.duration_min) && near(a.stir_rpm, b.stir_rpm);
        case StepKind::Reflux: return near(a.reflux_delta_k, b.reflux_delta_k) && near(a.minutes, b.minutes) && near(a.stir_rpm, b.stir_rpm);
        case StepKind::Crystal:
            if (a.profile.size() != b.profile.size() || !near(a.stir_rpm, b.stir_rpm)) return false;
            for (size_t i = 0; i < a.profile.size(); i++)
                if (!near(a.profile[i].target, b.profile[i].target) || !near(a.profile[i].minutes, b.profile[i].minutes)) return false;
            return true;
        case StepKind::Stir: return near(a.stir_rpm, b.stir_rpm);
        case StepKind::Wait: return near(a.minutes, b.minutes);
        case StepKind::Dose: {
            const DoseParams& x = a.dose; const DoseParams& y = b.dose;
            return x.pump == y.pump && x.mode == y.mode && x.liquid == y.liquid && near(x.volume_ml, y.volume_ml) && near(x.rate_ml_min, y.rate_ml_min) &&
                   x.sync_with_temp == y.sync_with_temp && near(x.ph_target, y.ph_target) && near(x.ph_band, y.ph_band) &&
                   near(x.max_rate_ml_min, y.max_rate_ml_min) && near(x.max_volume_ml, y.max_volume_ml) && near(x.hold_min, y.hold_min);
        }
        case StepKind::Pause: return a.message == b.message;
    }
    return false;
}

// 这一份步骤现在换不换得上去；换得上是 nullptr，换不上给一句整话（界面拿去查词表，所以不拼句子）。
//
// 暂停着时许改，但只许动还没开始的那些步（用户 2026-12-01 定的）：做完的和正在做的这一步一个字都不能变。
// 理由和「暂停中不许从头再开」是同一个——这一步做到一半的账（加了多少毫升、走了多少秒）是按原来那一步记的，
// 把它换掉再「继续」，加料步就会照新的量再加一遍。
// 跑着的时候照旧不许：换的那一下和节拍线程走到下一步是同一刻的话，改的到底是「下一步」还是「这一步」说不清
const char* SequenceRunner::load_refusal(const std::vector<Step>& steps) const {
    if (static_cast<int>(steps.size()) > kMaxSteps) return "序列最多 6 步";
    if (st_.state == SeqState::Running || st_.state == SeqState::WaitingConfirm) return "序列正在运行，先暂停再改";
    if (st_.state != SeqState::Paused) return nullptr;
    const size_t kept = static_cast<size_t>(st_.index) + 1;          // 做完的 + 正在做的这一步
    if (steps.size() < kept) return "已经做完的步骤和正在做的这一步不能删";
    for (size_t i = 0; i < kept; i++)
        if (!same_step(steps[i], steps_[i])) return "已经做完的步骤和正在做的这一步不能改，只能改后面还没开始的";
    return nullptr;
}

bool SequenceRunner::load(const std::vector<Step>& steps) {
    if (load_refusal(steps)) return false;
    if (st_.state == SeqState::Paused) {
        // 暂停着改：走到哪一步、这一步做了多久、加了多少料的账全都原样留着，只是后面的步骤换了。
        // 前面那几步验过是一模一样的，整份换上去也就等于只换了后面
        steps_ = steps;
        st_.count = static_cast<int>(steps_.size());
        return true;
    }
    steps_ = steps;
    st_ = SeqStatus();
    st_.count = static_cast<int>(steps_.size());
    return true;
}

bool SequenceRunner::start(double t, bool temp_on, std::optional<Step> carried) {
    // 暂停着也不许「从头再来」：那会把前面几步重做一遍——加料步就是再加一遍料
    if (steps_.empty() || seq_holds_channel(st_.state)) return false;
    st_ = SeqStatus();
    st_.count = static_cast<int>(steps_.size());
    st_.state = SeqState::Running;
    temp_expected_ = temp_on;        // 新的一炉，前面那些账一概不带过来；只有「控温本来就在跑」这一件要接着认
    carried_ = temp_on ? carried : std::nullopt;
    t_start_ = t;
    enter(t);
    return true;
}

void SequenceRunner::end(double) {
    if (st_.state == SeqState::Idle) return;
    ops_.stop_dose();
    ops_.stop_temp();
    st_.state = SeqState::Aborted;
    st_.note = "操作人结束了序列";
}

void SequenceRunner::abandon(double, const std::string& why) {
    if (st_.state == SeqState::Idle) return;
    ops_.stop_dose();
    st_.state = SeqState::Aborted;
    st_.note = why;
}

// 提前结束这一步。温度步（升降温、结晶曲线、蒸回流）停在「当时的釜温」上保持：
// 条件成立的那一刻就是要的那个点（比如浊度刚到、刚析出），再往下走就过头了。
// 读不到釜温的话不动控温——宁可让原来的目标接着控，也不能把控温停掉
bool SequenceRunner::finish_step(double t) {
    if (st_.state != SeqState::Running && st_.state != SeqState::WaitingConfirm) return false;
    const Step& s = steps_[st_.index];
    switch (s.kind) {
        case StepKind::Reactor: case StepKind::Jacket: case StepKind::Crystal: case StepKind::Reflux: {
            const ControlMode m = s.kind == StepKind::Jacket ? ControlMode::Jacket : ControlMode::Reactor;
            const double pv = ops_.temp_pv(m);
            if (!std::isnan(pv)) { ops_.start_temp(m, Target{pv}); temp_expected_ = true; grace_until_ = t + 2.0; }
            break;
        }
        case StepKind::Dose:
            if (s.dose.mode != DoseMode::PhHold) dosed_ml_ += std::min(1.0, std::max(0.0, ops_.dose_progress())) * dose_asked_ml_;
            ops_.stop_dose();
            break;
        case StepKind::Pause: confirmed_ = true; break;
        case StepKind::Stir: case StepKind::Wait: break;
    }
    st_.state = SeqState::Running;
    advance(t);
    if (st_.state == SeqState::Done) st_.note = "这一步提前结束了，温度保持中";
    return true;
}

void SequenceRunner::confirm() { confirmed_ = true; }

// 进入第 index 步：从头开始做
void SequenceRunner::enter(double t) {
    step_t0_ = t; in_band_since_ = -1; confirmed_ = false; have_start_pv_ = false;
    dosed_ml_ = 0; dose_asked_ml_ = 0; dose_skip_ = false;      // 换了一步，加料的账从头记
    st_.step_elapsed_s = 0; st_.step_progress = 0; st_.note.clear();
    apply_step(0);
}

// 把这一步要做的动作发出去。done_s = 这一步已经做掉了多少秒：
// 从头进来是 0；从「暂停」里继续时是暂停前已经走掉的时间，按它把剩下的那部分接着做
void SequenceRunner::apply_step(double done_s) {
    const Step& s = steps_[st_.index];
    switch (s.kind) {
        case StepKind::Reactor: case StepKind::Jacket:
            if (s.stir_rpm >= 0) ops_.set_stir(s.stir_rpm);
            ops_.start_temp(s.kind == StepKind::Reactor ? ControlMode::Reactor : ControlMode::Jacket, s.target);
            temp_expected_ = true;
            break;
        case StepKind::Reflux:
            if (s.stir_rpm >= 0) ops_.set_stir(s.stir_rpm);
            ops_.start_reflux(s.reflux_delta_k);
            temp_expected_ = true;
            break;
        case StepKind::Crystal: {
            if (s.stir_rpm >= 0) ops_.set_stir(s.stir_rpm);
            // 继续时只把没走完的段下下去：第一段本来就是「从当时的釜温走起」，
            // 所以截一段剩下的交给它，接得上（从头进来时 done_s = 0，就是原来那条曲线）
            std::vector<ProfileSegment> left;
            double acc = 0;
            for (const ProfileSegment& g : s.profile) {
                const double sec = g.minutes * 60.0;
                if (acc + sec <= done_s) { acc += sec; continue; }          // 这一段早走完了
                ProfileSegment one = g;
                if (done_s > acc) one.minutes = (acc + sec - done_s) / 60.0;  // 走了一半的那一段：只剩这么点
                left.push_back(one);
                acc += sec;
            }
            if (!left.empty()) ops_.start_profile(left);
            else if (!s.profile.empty()) ops_.start_temp(ControlMode::Reactor, Target{s.profile.back().target});   // 曲线早走完了：保持在最后那个温度
            temp_expected_ = true;
            break;
        }
        case StepKind::Stir: ops_.set_stir(std::max(0.0, s.stir_rpm)); break;
        case StepKind::Dose: {
            // 继续时只加没加完的那些毫升。剩多少按「这一步总共加进去了多少」算，
            // 不能按泵自己报的进度算——每下一次加料命令，泵的进度就从 0 重新数，
            // 于是暂停第二次时「剩下 60 %」说的是上一次那 12 mL 的 60 %，不是原来 20 mL 的
            //（现场真跑出来 20 mL 加成了 35 mL，用户 2026-11-29 报的）
            DoseParams d = s.dose;
            if (d.mode != DoseMode::PhHold) {
                const double left = std::max(0.0, s.dose.volume_ml - dosed_ml_);
                if (done_s > 0) {
                    if (left <= 1e-6) { dose_skip_ = true; dose_asked_ml_ = 0; break; }   // 早加够了，别再下一次
                    d.volume_ml = left;
                }
            }
            dose_asked_ml_ = d.volume_ml;
            ops_.start_dose(d);
            break;
        }
        case StepKind::Pause: st_.state = SeqState::WaitingConfirm; st_.note = s.message.empty() ? "等待操作人确认" : s.message; break;
        case StepKind::Wait: break;
    }
}

// 等待 / 加料 / 搅拌这些步本身不下控温，靠的是前一个温度步还在控着。
// 从暂停里继续时那一下已经被停掉了，所以要把最近那个温度步的目标再下一次，让釜保持住——
// 不然就会往一个没控温的釜里泵料，而状态还写着「运行中」（用户 2026-11-29 报的）
void SequenceRunner::hold_last_temp() {
    for (int i = st_.index; i >= 0; i--) {
        const Step& s = steps_[i];
        if (s.kind == StepKind::Reactor || s.kind == StepKind::Jacket) {
            // 保持用「尽快到达」，不照抄原来那段斜坡：这一步早走完了，釜就在那个温度上，
            // 再按原来的时长重走一遍斜坡没有意义
            ops_.start_temp(s.kind == StepKind::Reactor ? ControlMode::Reactor : ControlMode::Jacket, Target{s.target.value});
            temp_expected_ = true;
            return;
        }
        if (s.kind == StepKind::Reflux) { ops_.start_reflux(s.reflux_delta_k); temp_expected_ = true; return; }
        if (s.kind == StepKind::Crystal && !s.profile.empty()) {
            ops_.start_temp(ControlMode::Reactor, Target{s.profile.back().target});    // 曲线走完停在最后那个温度
            temp_expected_ = true;
            return;
        }
    }
    // 这份序列里没有更早的温度步（Helm 一次只给一步）：接回开始那一刻就在跑的控温
    if (carried_) {
        const Step& s = *carried_;
        if (s.kind == StepKind::Reflux) ops_.start_reflux(s.reflux_delta_k);
        else ops_.start_temp(s.kind == StepKind::Jacket ? ControlMode::Jacket : ControlMode::Reactor, Target{s.target.value});
        temp_expected_ = true;
    }
}

// 暂停：像按了一次停止（切输出、回安全位、停加料），但记着走到哪一步、走了多久
bool SequenceRunner::pause(double t) {
    if (st_.state != SeqState::Running && st_.state != SeqState::WaitingConfirm) return false;
    before_pause_ = st_.state;
    paused_at_ = t;
    // 停泵之前先把这一下加了多少记到账上：泵的进度说的是「最近这一次命令完成了几成」
    const Step& s = steps_[st_.index];
    if (s.kind == StepKind::Dose && s.dose.mode != DoseMode::PhHold)
        dosed_ml_ += std::min(1.0, std::max(0.0, ops_.dose_progress())) * dose_asked_ml_;
    ops_.stop_dose();
    ops_.stop_temp();
    st_.state = SeqState::Paused;
    st_.note = "已暂停，控温和加料都停了；点「继续」接着做这一步";
    return true;
}

// 继续：暂停的那段时间不算进用时，这一步没做完的部分接着做
bool SequenceRunner::resume(double t) {
    if (st_.state != SeqState::Paused) return false;
    const double gap = t - paused_at_;
    t_start_ += gap;
    step_t0_ += gap;
    in_band_since_ = -1;          // 停过一会儿，「到了并稳住」要重新算
    have_start_pv_ = false;
    st_.note.clear();
    st_.state = before_pause_;
    grace_until_ = t + 2.0;       // 控温要下一拍才真起来，这两秒别把它当成「控温被停了」
    // 这一步本身不下控温（等待 / 加料 / 搅拌 / 暂停确认）的话，暂停那一下把前一步的控温也停了，
    // 得先把它接回来，再做这一步
    const StepKind k = steps_[st_.index].kind;
    const bool temp_step = k == StepKind::Reactor || k == StepKind::Jacket || k == StepKind::Reflux || k == StepKind::Crystal;
    if (!temp_step && temp_expected_) hold_last_temp();
    apply_step(st_.step_elapsed_s);
    return true;
}

void SequenceRunner::tick(double t) {
    if (st_.state != SeqState::Running && st_.state != SeqState::WaitingConfirm) return;
    st_.total_elapsed_s = t - t_start_;
    st_.step_elapsed_s = t - step_t0_;
    const Step& s = steps_[st_.index];
    bool done = false;
    // 控温被停了（安全联锁、通信断）：序列不能假装没事接着往下走。
    // 这一条不只管温度步——等待 / 加料这些步靠的是前一步的控温还在跑着，
    // 它停了而序列照样往下走，就会往一个没控温的釜里泵料
    if (temp_expected_ && st_.step_elapsed_s > 1.0 && t >= grace_until_ && !ops_.temp_running()) {
        ops_.stop_dose();
        st_.state = SeqState::Faulted;
        st_.note = "控温被停止，序列中断在第 " + std::to_string(st_.index + 1) + " 步";
        return;
    }
    switch (s.kind) {
        case StepKind::Reactor: case StepKind::Jacket: {
            const double pv = ops_.temp_pv(s.kind == StepKind::Reactor ? ControlMode::Reactor : ControlMode::Jacket);
            if (!std::isnan(pv)) {
                if (!have_start_pv_) { have_start_pv_ = true; start_pv_ = pv; }
                const double span = std::fabs(s.target.value - start_pv_);
                st_.step_progress = span > 1e-6 ? std::min(1.0, std::max(0.0, 1.0 - std::fabs(s.target.value - pv) / span)) : 1.0;
                const bool in = ops_.ramp_done() && std::fabs(pv - s.target.value) <= arrive_band_k;
                if (!in) in_band_since_ = -1;
                else if (in_band_since_ < 0) in_band_since_ = t;
                done = in && t - in_band_since_ >= arrive_hold_s;
            }
            break;
        }
        case StepKind::Reflux: case StepKind::Wait: {
            const double dur = s.minutes * 60.0;
            st_.step_progress = dur > 0 ? std::min(1.0, st_.step_elapsed_s / dur) : 1.0;
            done = st_.step_elapsed_s >= dur;
            break;
        }
        case StepKind::Crystal: {
            double total = 0;
            for (auto& g : s.profile) total += g.minutes * 60.0;
            st_.step_progress = total > 0 ? std::min(1.0, st_.step_elapsed_s / total) : 1.0;
            done = ops_.profile_done();
            break;
        }
        case StepKind::Stir: st_.step_progress = 1.0; done = true; break;
        case StepKind::Dose: {
            // 进度按「这一步总共加了多少 / 要加多少」算：泵的进度每下一次命令就从 0 重来，
            // 直接拿它当进度，暂停继续以后圆环会往回跳
            const bool by_volume = s.dose.mode != DoseMode::PhHold && s.dose.volume_ml > 1e-6;
            st_.step_progress = by_volume
                ? std::min(1.0, (dosed_ml_ + std::min(1.0, std::max(0.0, ops_.dose_progress())) * dose_asked_ml_) / s.dose.volume_ml)
                : ops_.dose_progress();
            done = dose_skip_ || ops_.dose_done();
            break;
        }
        case StepKind::Pause: done = confirmed_; break;
    }
    if (!done) return;
    st_.state = SeqState::Running;
    advance(t);
}

void SequenceRunner::advance(double t) {
    if (st_.index + 1 >= static_cast<int>(steps_.size())) {
        st_.step_progress = 1.0;
        st_.state = SeqState::Done;          // 温度和搅拌保持着，见文件头
        st_.note = "序列已完成，温度保持中";
        return;
    }
    st_.index++;
    enter(t);
}

}  // namespace tec
