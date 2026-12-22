// 执行机构这一层：加热棒和 TEC 之间怎么切、冷却水什么时候开关。一个工位一个。
//
// 硬件安全铁律（所有模式共同遵守）：
//   · 接 TEC 之前先通水：开冷却水阀（有冷水机就一起开）→ 等 5 s → 关输出、断加热棒、合 TEC、开输出
//   · 扳继电器前必须关断温控器输出 1 s（不带载扳继电器），加热棒与 TEC 绝不同时吸合
//   · 收水：先停冷水机 → 等冷水机停稳（30 s）才关阀，绝不憋泵
//   · 冷水机两次冷启动之间至少隔 60 s
//   · 使能继电器 DO2 / DO3 程序绝不去碰；继电器只一路一路写（FC05）
//
// 室温附近保温时冷却水常开（用户 2026-12-22 定的）：这时候需要的功率在零上下，靠加热棒和 TEC 来回倒，釜内会偏 0.3 ~ 0.5 K、
// 继电器也一直扳。水通着当负载，继电器就能一直留在加热棒侧，由加热棒细调。代价是保温时冷水机一直转
#pragma once
#include <string>
#include <vector>

namespace tec {

struct SwitchParams {
    double chiller_start_delay_s = 30.0;   // 冷水机从下令到真转起来；接了冷水机串口读得到状态时用读到的
    double chiller_stop_delay_s = 30.0;
    double sign_dwell_s = 3.0;
    double sign_deadband_pct = 1.0;
    double water_lead_s = 5.0;
    double chiller_min_gap_s = 60.0;
    double min_cool_after_hold_s = 60.0;
    double switch_s = 1.0;
    double band_k = 2.0;                   // 下发目标时目标比釜内低超过这么多，起步就先合 TEC

    // 室温附近保温时冷却水常开（只用于 EasyMax 串级；目标正在走斜坡 / 结晶曲线时不用，慢降温时用了反而跟得更差）
    bool hold_water = true;
    double hold_water_tj_max = 35.0;       // 夹套目标低于这个温度才算「室温附近」；水已经通着的话放宽 5 ℃，免得目标正好在边上来回开关
    double keep_water_tj_max = 28.0;       // 从 TEC 切回加热棒时，夹套目标低于这个温度水就接着通（再高的话水只会让降温末尾多冲一点）
    double over_k = 0.04;                  // 加热棒零出力时釜内还高过目标这么多，算「偏热」
    double hold_water_on_s = 20.0;         // 连续偏热这么久就通水
    double glide_s = 300.0;                // 按现在的势头，这么久以内釜内自己就能落到目标：先不通水（通了反而多冲下去）
    double glide_wait_s = 600.0;           // 但最多等这么久——预计会落、实际老不落的，照样通
    double over_to_tec_s = 150.0;          // 通着水还连续偏热这么久，才合 TEC
    double under_k = 0.07;                 // TEC 侧釜内低过目标这么多、持续 20 s，就回加热棒（水接着通）
    // 加热棒连续 release_s 都要出到这么多，说明水是多余的负载，收水。水冷（7 ~ 12 ℃）的时候，光抵掉水带走的热就要 12 ~ 19 %，
    // 门槛定低了就会收了又热、热了又开，没完没了
    double hold_water_release_pct = 25.0;
    double hold_water_release_s = 600.0;
    double hold_water_reopen_s = 3600.0;   // 收了水、这么久以内又得重新开：说明不该收，之后不再因为出力大收水（棒的功率、水温各台不一样，光靠上面那个门槛不够）
};

enum class HeatSide { Heater, Tec };
enum class ChillerState { Idle = 0, Starting = 1, Running = 2, Stopping = 3 };

struct SwitchEvent { double t; std::string text; };

class HeatSourceSwitch {
public:
    explicit HeatSourceSwitch(const SwitchParams& p = {}) : p_(p) {}
    // 独立模式（夹套直接控温 / 对拍基准 golden_switch）
    void start(double t, double sp, double tr);
    bool pre(double t);
    void post(double t, double demand);

    // EasyMax 串级三阶段水路与热源协同模式
    void start_coordinated(double t, double sp, double tr, bool is_ramp);
    int pre_coordinated(double t);   // −1 未完成切换，0 刚切到加热棒，1 刚切到 TEC
    void post_coordinated(double t, double sp_cur, double tr_val, double tj, double tj_sp,
                          double xr, double w2, double b_ctrl, double tw, double tau,
                          double d_filt, double last_p_plus_i, double demand,
                          bool in_boost, bool in_brake, bool ramping = false);

    HeatSide side() const { return side_; }
    bool output_enabled() const { return enabled_; }   // false = 正在扳继电器，这一拍别算 PID、输出给 0
    bool heat_only() const { return heat_only_; }      // true = 要 TEC 但还在等，回路按只加热算
    bool valve_open() const { return valve_open_; }
    ChillerState chiller() const { return chiller_; }
    int flips() const { return flips_; }
    int valve_opens() const { return valve_opens_; }
    bool in_lead() const { return phase_ == Phase::Lead; }
    double lead_until() const { return lead_until_; }
    double chiller_since() const { return chiller_since_; }
    std::vector<SwitchEvent> take_events() { auto e = std::move(events_); events_.clear(); return e; }

private:
    enum class Phase { None, Lead, Switch };
    void tick_water(double t);
    bool cold_start_needed() const;
    bool cold_start_too_soon(double t) const;          // 现在接 TEC 要冷启动冷水机，而离上次冷启动还不到最短间隔
    void open_water(double t);
    void ensure_water(double t);
    void release_water(double t);
    int signed_side(double t, double d);               // −1 不表态，0 加热棒，1 TEC
    void begin_to_tec(double t, bool from_hold);
    void begin_switch(double t, HeatSide to, bool keep_water = false);
    void tick_hold_water(double t, double over_s, double demand, bool near_ambient, bool in_boost, bool want_tec, bool gliding);
    bool gate_tec(double t);
    void hold(double t);

    SwitchParams p_;
    HeatSide side_ = HeatSide::Heater;
    bool enabled_ = true, heat_only_ = false, holding_ = false;
    int sign_side_ = -1;
    double sign_since_ = 0;
    bool have_heat_since_ = false; double heat_since_ = 0;
    bool have_ep_ = false; double ep_since_ = 0;
    Phase phase_ = Phase::None;
    HeatSide seq_to_ = HeatSide::Tec; double seq_until_ = 0; bool seq_from_hold_ = false, seq_fresh_ = false;
    bool valve_open_ = false, water_closing_ = false;
    ChillerState chiller_ = ChillerState::Idle;
    double chiller_since_ = 0;
    bool have_cold_start_ = false; double last_cold_start_ = 0;
    bool have_to_heater_ = false; double last_to_heater_t_ = -1e9;
    double lead_until_ = -1e9;
    double over_since_ = -1, under_since_ = -1;      // 釜内持续偏热 / 偏冷从什么时候算起；−1 = 没有
    bool hold_water_on_ = false;                     // 水正当负载通着（继电器在加热棒侧）
    double hold_water_since_ = 0, hold_water_release_since_ = -1;
    double hold_water_released_ = -1e9;              // 上一次因为出力大把水收掉是什么时候
    bool hold_water_keep_ = false;                   // 收过一次发现收错了：不再因为出力大收水
    int flips_ = 0;
    int valve_opens_ = 0;
    std::vector<SwitchEvent> events_;
};

}  // namespace tec
