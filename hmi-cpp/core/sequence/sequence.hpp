// 任务序列：一个通道最多 6 步，一步一步往下走。
// 八种步骤（设计稿「步骤类型」弹窗定的）：釜内温度、夹套温度、蒸回流、结晶、搅拌转速、等待、加料、暂停确认。
//
// 每种步骤怎么算「做完了」：
//   釜内 / 夹套温度  斜坡走完（尽快到达没有斜坡），而且实测温度连续 30 s 待在目标 ± 到达容差以内
//   蒸回流           维持够设定的时长
//   结晶             分段曲线全部走完
//   搅拌转速         下发了就算完
//   等待             等够时长（期间温度和搅拌保持上一步的状态）
//   加料             加够体积；pH 反馈加料是维持够时长
//   暂停确认         操作人点了确认
// 最后一步做完以后序列停在「已完成」，温度和搅拌保持着不停——料还在釜里，自己停掉控温反而危险；要停由操作人点「结束序列」。
//
// 它不直接碰设备：要做的动作都经 ChannelOps 这个接口，测试里换成假的。
#pragma once
#include "../station/channel_controller.hpp"
#include <string>
#include <optional>
#include <vector>

namespace tec {

enum class StepKind { Reactor, Jacket, Reflux, Crystal, Stir, Wait, Dose, Pause };
enum class DoseMode { AtOnce, Rate, PhHold };     // 一次加入 / 按速率 / pH 反馈（用户 2026-11-24：pH 反馈是加料的一种加入方式，不单独成步骤）

struct DoseParams {
    int pump = 1;                  // 1 或 2
    DoseMode mode = DoseMode::Rate;
    std::string liquid;
    double volume_ml = 10;         // 一次加入 / 按速率：加多少
    double rate_ml_min = 0.5;      // 按速率：流量
    bool sync_with_temp = true;
    // pH 反馈
    double ph_target = 7, ph_band = 0.2, max_rate_ml_min = 1, max_volume_ml = 50, hold_min = 60;
};

struct Step {
    StepKind kind = StepKind::Wait;
    Target target;                         // 釜内 / 夹套温度
    double stir_rpm = -1;                  // 温度步顺带设的搅拌；< 0 = 不动。搅拌步用它当目标转速
    double minutes = 0;                    // 等待 / 蒸回流的时长
    double reflux_delta_k = 8;
    std::vector<ProfileSegment> profile;   // 结晶
    DoseParams dose;
    std::string message;                   // 暂停确认：给操作人看的提示
};

bool same_step(const Step& a, const Step& b);     // 两步是不是一回事（只比这种步骤用得着的那几项）

class ChannelOps {
public:
    virtual ~ChannelOps() = default;
    virtual void start_temp(ControlMode mode, const Target& t) = 0;
    virtual void start_reflux(double delta_k) = 0;
    virtual void start_profile(const std::vector<ProfileSegment>& segs) = 0;
    virtual void stop_temp() = 0;
    virtual bool temp_running() const = 0;       // 控温还在跑吗（被安全联锁停掉就是 false）
    virtual double temp_pv(ControlMode mode) const = 0;   // 被控量这一拍的读数；读不到给 NaN
    virtual bool ramp_done() const = 0;
    virtual bool profile_done() const = 0;
    virtual void set_stir(double rpm) = 0;
    virtual void start_dose(const DoseParams& d) = 0;
    virtual bool dose_done() const = 0;
    virtual double dose_progress() const = 0;    // 0…1
    virtual void stop_dose() = 0;
};

// Paused：操作人按了「暂停」。用户 2026-11-29 定的语义是「连控温一起停」——
// 暂停时像按了一次停止（切输出、回安全位、停加料），只是序列记着走到哪一步、走了多久；
// 按「继续」再把这一步接着做下去，暂停的那段时间不计进步骤用时
enum class SeqState { Idle, Running, WaitingConfirm, Paused, Done, Aborted, Faulted };

struct SeqStatus {
    SeqState state = SeqState::Idle;
    int index = 0;                 // 正在做第几步（从 0 数）
    int count = 0;
    double step_elapsed_s = 0;
    double step_progress = 0;      // 这一步做了多少（0…1），界面上当前步圆环用
    double total_elapsed_s = 0;
    std::string note;              // 出错 / 等确认时给人看的话
};

class SequenceRunner {
public:
    static constexpr int kMaxSteps = 6;
    explicit SequenceRunner(ChannelOps& ops) : ops_(ops) {}
    // 换步骤。没开始 / 做完了 / 结束了：整份换，从头算。暂停着：只许动还没开始的步（改、增、删），进度的账留着。
    // 跑着、等确认时不许；超过 6 步不许。不许就返回 false，为什么不许问 load_refusal
    bool load(const std::vector<Step>& steps);
    const char* load_refusal(const std::vector<Step>& steps) const;   // nullptr = 换得上；否则是一句给人看的整话
    const std::vector<Step>& steps() const { return steps_; }
    // temp_on：开始时这个通道的控温已经在跑着（上一段留下的「保持」）。Helm 一步一步下发流程时用：
    // 第二步往后一开始，釜就该在上一步的温度上控着——这一步是等待 / 加料的话，靠的就是它，
    // 所以从第一拍起就要盯着「控温是不是被停了」（不带这个，等待步里控温被联锁停了序列也看不出来）
    // carried：Helm 一次只给一步时，开始那一刻已经在跑的控温（上一步留下的），按一个温度步记着。
    // 这一步是等待 / 加料、中间被暂停过的话，继续时要靠它把控温接回来（序列里没有更早的温度步可找）
    bool start(double t, bool temp_on = false, std::optional<Step> carried = std::nullopt);
    void end(double t);                            // 操作人点「结束序列」：停控温、停加料
    // 「提前结束这一步」（Helm 的条件成立了，比如浊度到了）：这一步不再往下做，釜停在当时的温度上保持，
    // 接着做下一步；已经是最后一步就算做完（温度保持中）。跑着、等确认时才收，别的状态返回 false
    bool finish_step(double t);
    // 收尾时用（电脑断开太久、Helm 走「中途停止」）：停加料、序列记成结束，但**不停控温**——
    // 紧接着核心要把这个通道转去安全温度，中间停一下控温只会让釜白白漂一段
    void abandon(double t, const std::string& why);
    // 「暂停」：停控温、停加料，时间冻住；「继续」：把这一步没做完的那部分接着做
    //（结晶接着走剩下的段，加料接着加没加完的量，恒温步原样再下一次目标）
    bool pause(double t);
    bool resume(double t);
    void confirm();                                // 暂停确认那一步，操作人点了确认
    void tick(double t);                           // 每个节拍调一次
    SeqStatus status() const { return st_; }

    double arrive_band_k = 0.5;                    // 到达容差
    double arrive_hold_s = 30.0;                   // 要连续待在容差内这么久才算到

private:
    void enter(double t);
    void advance(double t);                        // 这一步做完了：下一步，或者整份做完
    void apply_step(double done_s);                // 把这一步要做的动作发出去；done_s = 这一步已经做掉了多少秒（继续时用）
    void hold_last_temp();                         // 把「上一个温度步」的目标再下一次，让釜保持住（继续等待 / 加料 / 搅拌步时用）
    ChannelOps& ops_;
    std::vector<Step> steps_;
    SeqStatus st_;
    double t_start_ = 0, step_t0_ = 0, in_band_since_ = -1, start_pv_ = 0;
    double paused_at_ = 0;                         // 按下暂停的那一刻
    double grace_until_ = 0;                       // 刚继续那两秒不查「控温是不是被停了」：控温要下一拍才真正起来
    SeqState before_pause_ = SeqState::Running;    // 暂停前是在跑还是在等人确认
    // 序列这会儿认为「釜应该在控着温」。温度步下发之后一直是真，直到序列结束。
    // 等待 / 加料 / 搅拌这些步本身不下控温，但前一步的控温还在跑着——它要是停了（安全联锁、通信断），
    // 序列不能装作没事往下走，更不能往一个没控温的釜里泵料
    bool temp_expected_ = false;
    std::optional<Step> carried_;                  // 见 start()
    // 加料步跨暂停的账：dosed_ml_ 是这一步已经加进去的总量，dose_asked_ml_ 是最近一次下给泵的量。
    // 泵自己的进度每下一次命令就从 0 重来，所以剩多少必须由这边记
    double dosed_ml_ = 0, dose_asked_ml_ = 0;
    bool dose_skip_ = false;                       // 剩余量已经加完了，这一步不用再下一次
    bool confirmed_ = false, have_start_pv_ = false;
};

}  // namespace tec
