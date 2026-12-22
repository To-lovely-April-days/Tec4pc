// 闭环验收测试（EasyMax / RC1 级三阶段串级与水路协调算法）：
// 在真机标定的双节点物理反应器模型（含加热棒死区/双阶滞后、TEC 帕尔贴温差衰减与焦耳热、冷水机流量建立滞后、
// 釜壁纯滞后 + 一阶热阻、传感器高斯噪声与 0.01 ℃ 量化）上，直接驱动 C++ ChannelController 跑完 18 组全温域与参数失配工况
// 及连续变温、中途降目标测试，核验：
//   1. 全部工况釜内最大超调 ≤ +0.10 K，稳态精度 ≤ 0.05 K
//   2. 升温制动全程单次开水、单次切 TEC 再切回加热棒（flips ≤ 2, valve_opens ≤ 1）
//   3. 硬件安全不变量：切继电器前必须先关断输出；TEC 出力时冷却水阀必处于打开状态
// 第 20 项起是近室温保温、放热和忘开搅拌：核验放热时不反过来加热、制冷不会被锁死、水路不来回启停
#include "../core/station/channel_controller.hpp"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <deque>
#include <random>
#include <string>
#include <utility>
#include <vector>

using namespace tec;

namespace {

struct PlantParams {
    const char* name = "nom";
    double tau_r = 1005.0;
    double wall_delay = 42.0;
    double wall_lag = 129.0;
    double heater_delay = 6.5;
    double heater_lag1 = 23.7;
    double heater_lag2 = 4.0;
    double tec_lag = 14.0;
    double heater_rate_100 = 0.205;
    double tec_pump_100 = 0.275;
    double k_tec_fourier = 0.00048;
    double c_sink_ratio = 0.35;
    double k_sink_water = 0.14;
    double k_sink_air = 0.0012;
    double k_amb = 0.00078;
    double k_jr_couple = 0.00075;
    double t_amb = 21.0;
    double t_water = 20.0;
    double b_at_50 = 5.05;
    double b_slope = 0.087;
    double duty_slew_per_s = 30.0;
    double tj_noise_std = 0.012;
    double tr_noise_std = 0.004;
    double tr_quant = 0.01;
    double exo_rate = 0.0;
    double exo_start_s = 999999.0;
    double exo_end_s = 1e12;
    double unstirred_s = 0.0;       // 起步这么久没开搅拌：釜内测点不跟着釜壁走
};

class CalibratedPlant {
public:
    CalibratedPlant(const PlantParams& p, double tr0, double tj0, uint32_t seed = 42)
        : p_(p), rng_(seed), tr_(tr0), tj_(tj0), tw_(tj0), tsink_(tj0) {
        hq_.push_back({0.0, 0.0});
        wq_.push_back({0.0, tj0});
    }

    double bias_true(double tr) const {
        return std::max(0.5, p_.b_at_50 + p_.b_slope * (tr - 50.0));
    }

    std::pair<double, double> read_sensors() {
        std::normal_distribution<double> nj(0.0, p_.tj_noise_std);
        std::normal_distribution<double> nr(0.0, p_.tr_noise_std);
        const double tj_m = std::round((tj_ + nj(rng_)) * 1000.0) / 1000.0;
        const double tr_q = std::round((tr_ + nr(rng_)) / p_.tr_quant) * p_.tr_quant;
        const double tr_m = std::round(tr_q * 100.0) / 100.0;
        return {tj_m, tr_m};
    }

    void step(double dt, const ChannelCommand& cmd) {
        t_ += dt;
        const int n_sub = 2;
        const double h = dt / n_sub;
        const bool side_is_tec = cmd.side == HeatSide::Tec;
        const bool chiller_run = cmd.chiller == ChillerState::Starting || cmd.chiller == ChillerState::Running;
        for (int s = 0; s < n_sub; s++) {
            const double target_duty = cmd.output_on ? cmd.device_duty : 0.0;
            if (!cmd.output_on) {
                duty_applied_ = 0.0;
            } else {
                const double diff = target_duty - duty_applied_;
                const double ms = p_.duty_slew_per_s * h;
                duty_applied_ += std::fabs(diff) > ms ? std::copysign(ms, diff) : diff;
            }
            const double heater_pct = (cmd.output_on && !side_is_tec) ? std::max(0.0, -duty_applied_) : 0.0;
            const double tec_pct = (cmd.output_on && side_is_tec) ? std::max(0.0, duty_applied_) : 0.0;

            const double w_tgt = (cmd.valve_open && chiller_run) ? 1.0 : (cmd.valve_open ? 0.05 : 0.0);
            const double tau_w = w_tgt > water_flow_ ? 18.0 : 15.0;
            water_flow_ += (w_tgt - water_flow_) * (1.0 - std::exp(-h / tau_w));

            hq_.push_back({t_, heater_pct});
            double h_del = hq_.front().second;
            while (hq_.size() > 1 && t_ - hq_.front().first >= p_.heater_delay) {
                h_del = hq_.front().second;
                hq_.pop_front();
            }
            h1_ += (h_del - h1_) * (1.0 - std::exp(-h / p_.heater_lag1));
            h2_ += (h1_ - h2_) * (1.0 - std::exp(-h / p_.heater_lag2));

            cf_ += (tec_pct - cf_) * (1.0 - std::exp(-h / p_.tec_lag));
            const double u_tec = cf_ / 100.0;
            const double dt_oppose = std::max(0.0, tsink_ - tj_);
            const double cop_factor = u_tec > 1e-4 ? std::max(0.0, 1.0 - dt_oppose / 64.0) : 0.0;
            const double hot_assist = 1.0 + 0.002 * std::max(0.0, std::min(80.0, tj_ - tsink_));
            const double q_peltier = p_.tec_pump_100 * u_tec * (tj_ < tsink_ ? cop_factor : hot_assist);
            const double q_joule = 0.12 * u_tec * u_tec;
            const double k_cond = p_.k_tec_fourier * (1.0 + 1.8 * water_flow_);
            const double q_fourier = k_cond * (tj_ - tsink_);

            const double q_tec_from_tj = q_peltier + q_fourier;
            const double q_into_sink = (q_tec_from_tj + q_joule) / p_.c_sink_ratio;
            const double q_sink_cool = p_.k_sink_water * water_flow_ * (tsink_ - p_.t_water) + p_.k_sink_air * (tsink_ - p_.t_amb);
            tsink_ += h * (q_into_sink - q_sink_cool);

            const double q_heat = p_.heater_rate_100 * (h2_ / 100.0);
            const double q_amb = -p_.k_amb * (tj_ - p_.t_amb);
            const double q_couple = -p_.k_jr_couple * (tj_ - tr_);
            tj_ += h * (q_heat - q_tec_from_tj + q_amb + q_couple);

            wq_.push_back({t_, tj_});
            double tj_del = wq_.front().second;
            while (wq_.size() > 1 && t_ - wq_.front().first >= p_.wall_delay) {
                tj_del = wq_.front().second;
                wq_.pop_front();
            }
            tw_ += (tj_del - tw_) * (1.0 - std::exp(-h / p_.wall_lag));

            const double exo = t_ >= p_.exo_start_s && t_ < p_.exo_end_s ? p_.exo_rate : 0.0;
            const double stirred = t_ < p_.unstirred_s ? 0.0 : 1.0;
            tr_ += h * (stirred * (tw_ - tr_ - bias_true(tr_)) / p_.tau_r + exo);
        }
    }

private:
    PlantParams p_;
    std::mt19937 rng_;
    double tr_, tj_, tw_, tsink_;
    double t_ = 0.0, duty_applied_ = 0.0, h1_ = 0.0, h2_ = 0.0, cf_ = 0.0, water_flow_ = 0.0;
    std::deque<std::pair<double, double>> hq_, wq_;
};

struct CaseSpec {
    const char* label;
    PlantParams pp;
    double tr0;
    double tj0;
    double sp;
    double dur_min;
};

}  // namespace

int main(int argc, char** argv) {
    const std::string gains_path = argc > 1 ? argv[1] : "testdata/gain-table-run1110.csv";
    const GainTable table = GainTable::load(gains_path);
    if (table.empty()) {
        std::printf("无法加载增益表：%s\n", gains_path.c_str());
        return 2;
    }

    PlantParams p_nom;
    PlantParams p_fast = p_nom; p_fast.tau_r = 480.0; p_fast.wall_delay = 28.0; p_fast.wall_lag = 92.0;
    PlantParams p_vfast = p_nom; p_vfast.tau_r = 400.0; p_vfast.wall_delay = 25.0; p_vfast.wall_lag = 80.0;
    PlantParams p_slow = p_nom; p_slow.tau_r = 1650.0; p_slow.wall_delay = 52.0; p_slow.wall_lag = 160.0;
    PlantParams p_lowb = p_nom; p_lowb.b_at_50 = 1.8; p_lowb.b_slope = 0.03;
    PlantParams p_hib = p_nom; p_hib.b_at_50 = 8.5; p_hib.b_slope = 0.12;
    PlantParams p_warmw = p_nom; p_warmw.t_water = 28.0;
    PlantParams p_exo = p_nom; p_exo.exo_rate = 0.003; p_exo.exo_start_s = 600.0;

    const std::vector<CaseSpec> suite = {
        {"1. Nominal 19.3->50C",          p_nom,   19.34, 21.27,  50.0,  90.0},
        {"2. Nominal 20->60C",            p_nom,   20.00, 21.50,  60.0,  95.0},
        {"3. HighStep 60->85C",           p_nom,   60.00, 65.40,  85.0,  95.0},
        {"4. HighTemp 25->115C",          p_nom,   25.00, 26.00, 115.0, 110.0},
        {"5. CrossZero -1.9->20C(Tj=5)",  p_nom,   -1.91,  5.04,  20.0,  90.0},
        {"6. SmallStep 40->45C",          p_nom,   40.00, 43.50,  45.0,  80.0},
        {"7. MicroStep 48.5->50C",        p_nom,   48.50, 53.40,  50.0,  70.0},
        {"8. FastFlask(tau=480s)20->55",  p_fast,  20.00, 21.50,  55.0,  90.0},
        {"9. VeryFast(tau=400s)20->60",   p_vfast, 20.00, 21.50,  60.0,  90.0},
        {"10.SlowFlask(tau=1650s)20->55", p_slow,  20.00, 21.50,  55.0, 120.0},
        {"11.LowBias(b=1.8K) 20->50C",    p_lowb,  20.00, 21.00,  50.0,  90.0},
        {"12.HighBias(b=8.5K) 20->50C",   p_hib,   20.00, 23.00,  50.0,  95.0},
        {"13.WarmWater(28C) 20->55C",     p_warmw, 20.00, 21.50,  55.0,  90.0},
        {"14.Exotherm(+0.003K/s@600s)",   p_exo,   20.00, 21.50,  50.0,  95.0},
        {"15.CoolDown 18->8C",            p_nom,   17.80, 19.50,   8.0,  90.0},
        {"16.DeepCool 8->-15C",           p_nom,    7.92,  9.50, -15.0, 110.0},
        {"17.HotToCold 60->20C",          p_nom,   60.00, 65.50,  20.0,  95.0},
        {"18.HighCool 85->60C",           p_nom,   85.00, 92.20,  60.0,  90.0},
    };

    ChannelConfig cfg;
    cfg.outer.fast.enabled = true;
    cfg.outer.fast.boost_max = 60.0;

    int fails = 0;
    for (const auto& c : suite) {
        CalibratedPlant plant(c.pp, c.tr0, c.tj0);
        ChannelController ctl(table, cfg);
        ctl.start(ControlMode::Reactor, c.sp);

        const int steps = static_cast<int>(c.dur_min * 60.0 / 0.5);
        std::vector<double> trs(steps);
        HeatSide prev_side = HeatSide::Heater;
        bool prev_out_on = true;
        bool safety_ok = true;

        for (int k = 0; k < steps; k++) {
            const auto [tj_m, tr_m] = plant.read_sensors();
            const ChannelCommand cmd = ctl.tick(tj_m, tr_m);
            // 硬件安全检查：切换继电器前上一拍必须先关断输出；TEC 制冷出力时水阀必开
            if (k > 0 && cmd.side != prev_side && prev_out_on) safety_ok = false;
            if (cmd.output_on && cmd.side == HeatSide::Tec && cmd.device_duty > 0.0 && !cmd.valve_open) safety_ok = false;
            prev_side = cmd.side;
            prev_out_on = cmd.output_on;
            plant.step(0.5, cmd);
            trs[k] = tr_m;
        }

        const bool heating = c.sp >= c.tr0;
        double peak_tr = trs[0];
        for (double v : trs) peak_tr = heating ? std::max(peak_tr, v) : std::min(peak_tr, v);
        const double over = heating ? (peak_tr - c.sp) : (c.sp - peak_tr);

        double ss_err = 0.0;
        for (int k = steps - 1200; k < steps; k++) ss_err = std::max(ss_err, std::fabs(trs[k] - c.sp));

        const int flips = ctl.heat_switch().flips();
        const int valves = ctl.heat_switch().valve_opens();
        const bool ok = safety_ok && (over <= 0.10 + 1e-6) && (ss_err <= 0.05 + 1e-6) && (flips <= 2) && (valves <= 1);
        if (!ok) fails++;
        std::printf("[%s] %-30s | over=%+.3fK | ss=%.3fK | flips=%2d | valve=%2d\n",
                    ok ? "PASS" : "FAIL", c.label, over, ss_err, flips, valves);
    }

    // 19. 升温中途紧急下调目标测试：20 -> 70C，8 min 夹套正处于高温拉升时改目标为 42C，不得超调
    {
        CalibratedPlant plant(p_nom, 20.0, 21.5);
        ChannelController ctl(table, cfg);
        ctl.start(ControlMode::Reactor, 70.0);
        const int steps = static_cast<int>(75.0 * 60.0 / 0.5);
        const int change_k = static_cast<int>(8.0 * 60.0 / 0.5);
        double max_after = -1e9, ss_err = 0.0;
        for (int k = 0; k < steps; k++) {
            if (k == change_k) ctl.set_setpoint(42.0);
            const auto [tj_m, tr_m] = plant.read_sensors();
            const ChannelCommand cmd = ctl.tick(tj_m, tr_m);
            plant.step(0.5, cmd);
            if (k >= change_k) max_after = std::max(max_after, tr_m);
            if (k >= steps - 1200) ss_err = std::max(ss_err, std::fabs(tr_m - 42.0));
        }
        const double over = max_after - 42.0;
        const bool ok = (over <= 0.10 + 1e-6) && (ss_err <= 0.05 + 1e-6) &&
                        (ctl.heat_switch().flips() <= 2) && (ctl.heat_switch().valve_opens() <= 1);
        if (!ok) fails++;
        std::printf("[%s] %-30s | over=%+.3fK | ss=%.3fK | flips=%2d | valve=%2d\n",
                    ok ? "PASS" : "FAIL", "19.MidBoostDrop 20->70->42C", over, ss_err,
                    ctl.heat_switch().flips(), ctl.heat_switch().valve_opens());
    }

    // 20 起：带扰动的保温 / 降温。每项看改完目标（没有就是全程）之后有没有冲过目标、最后 30 min 稳不稳
    struct UpsetSpec {
        const char* label;
        PlantParams pp;
        double tr0, sp;
        double sp2, sp2_min;        // 第 sp2_min 分钟把目标改成 sp2；< 0 = 不改
        double dur_min;
        double tail_max;            // 最后 30 min 允许的最大偏差（K）
        double past_max;            // 朝最后那个目标走时最多允许冲过多少（K）；1e9 = 不看
        int chiller_cmds_max;       // 冷水机启停命令总数上限
    };
    auto upset = [&](double exo, double exo_min, double amb, double unstirred_s) {
        PlantParams p = p_nom;
        p.exo_rate = exo; p.exo_start_s = exo_min * 60.0; p.t_amb = amb; p.unstirred_s = unstirred_s;
        return p;
    };
    // 冷却水 7 ℃：光抵掉水带走的热，加热棒就要出 12 ~ 19 %（棒弱的更多），不能当成「水是多余的」去收
    PlantParams p_cold = upset(0.0, 1e6, 30.0, 0.0); p_cold.t_water = 7.0;
    PlantParams p_cold_weak = p_cold; p_cold_weak.t_amb = 32.0; p_cold_weak.heater_rate_100 = 0.12;
    PlantParams p_exo_then_heat = upset(0.006, 5.0, 24.0, 0.0);     // 慢釜（比参数里的 τ 慢一倍多），降温途中放热、后来停了
    p_exo_then_heat.tau_r = 2200.0; p_exo_then_heat.exo_end_s = 6000.0;
    const std::vector<UpsetSpec> upsets = {
        // 保温时持续强放热：以前釜内高出 1 K 以后偏置被顶回去，加热棒反而出力，停在 +2 ~ +3 K 下不来
        {"20.HoldExo 50C +0.008K/s",      upset(0.008, 70.0, 24.0, 0.0), 24.0, 50.0, -1.0,  0.0, 240.0, 0.10, 1e9, 20},
        // 正在放热时把目标往下调（操作的人看见放热最可能做的事）
        {"21.ExoThenLower 50->45C",       upset(0.008, 70.0, 24.0, 0.0), 24.0, 50.0, 45.0, 120.0, 300.0, 0.10, 0.10, 20},
        // 降温途中就在放热
        {"22.CoolWithExo 60->40C",        upset(0.008,  0.0, 24.0, 0.0), 60.0, 40.0, -1.0,  0.0, 240.0, 0.10, 0.10, 40},
        // 降温起步 15 min 内忘了开搅拌：开了以后不许冲过冷
        {"23.Unstirred10min 43->25C",     upset(0.0, 1e6,   24.0, 600.0), 43.0, 25.0, -1.0, 0.0, 180.0, 0.10, 0.10, 20},
        // 室温附近长保温，再把目标降到 10 ℃：以前「只许加热」锁死以后，这里一直停在二十几度
        {"24.NearAmbHold 20C, then 10C",  upset(0.0, 1e6,   26.0, 0.0),  26.0, 20.0, 10.0, 200.0, 320.0, 0.10, 0.10, 40},
        // 忘开搅拌超过 15 min：下限会放开，一开搅拌必须马上装回去
        {"25.Unstirred20min 60->40C",     upset(0.0, 1e6,   24.0, 1200.0), 60.0, 40.0, -1.0, 0.0, 180.0, 0.10, 0.10, 20},
        // 同 21，但只给 75 min：改目标时要带着已经认出来的放热走，不能等停住 15 min 再重新认
        {"26.ExoThenLower 50->45C 75min", upset(0.008, 70.0, 24.0, 0.0), 24.0, 50.0, 45.0, 120.0, 195.0, 0.10, 0.10, 20},
        // 没开搅拌的时候又改目标：那时的偏置是假的，不能当成放热记下来
        {"27.UnstirredThenLower 43->20C", upset(0.0, 1e6,   24.0, 1500.0), 43.0, 25.0, 20.0, 1300.0 / 60.0, 180.0, 0.10, 0.10, 20},
        // 放热停了以后再升温：τ̂ 要能重新认，不能冲过头
        {"28.ExoEndsThenHeat 40->70C",    p_exo_then_heat,               60.0, 40.0, 70.0, 180.0, 300.0, 0.10, 0.10, 20},
        // 室温附近长保温：冷却水常开、加热棒细调。以前停在 +0.3 ~ +0.5 K、冷水机一直启停；现在整场只许开一次
        {"29.HoldWater 28->25C amb28",    upset(0.0, 1e6,   28.0, 0.0),  28.0, 25.0, -1.0, 0.0, 180.0, 0.10, 0.10, 1},
        {"30.HoldWater 30->25C amb30",    upset(0.0, 1e6,   30.0, 0.0),  30.0, 25.0, -1.0, 0.0, 180.0, 0.10, 0.10, 1},
        {"31.HoldWater 28->22C amb28",    upset(0.0, 1e6,   28.0, 0.0),  28.0, 22.0, -1.0, 0.0, 180.0, 0.10, 0.10, 1},
        // 水很冷的时候也只许开一次，不能收了又热、热了又开（水冷，落到目标时会多冲一点，这两项不看冲过多少）
        {"32.HoldWater water7C 29->25C",  p_cold,                        29.0, 25.0, -1.0, 0.0, 300.0, 0.05, 1e9, 1},
        {"33.HoldWater water7C weakheat", p_cold_weak,                   31.0, 25.0, -1.0, 0.0, 300.0, 0.05, 1e9, 3},
    };
    for (const auto& c : upsets) {
        bool ok = true;
        double worst_tail = 0.0, worst_past = 0.0;
        int worst_cmds = 0;
        for (const uint32_t seed : {42u, 7u, 1001u}) {     // 锁死那种毛病跟噪声有关，只跑一个种子会漏
            CalibratedPlant plant(c.pp, c.tr0, c.tr0 + 1.5, seed);
            ChannelController ctl(table, cfg);
            ctl.start(ControlMode::Reactor, c.sp);
            const int steps = static_cast<int>(c.dur_min * 120.0);
            const int change_k = c.sp2 >= 0.0 ? static_cast<int>(c.sp2_min * 120.0) : 0;
            double sp = c.sp, tr_prev = c.tr0;
            bool cooling = c.sp < c.tr0;
            int cmds = 0, heat_only_run = 0;
            bool prev_run = false, prev_out_on = true;
            HeatSide prev_side = HeatSide::Heater;
            for (int k = 0; k < steps; k++) {
                if (k == change_k && c.sp2 >= 0.0) { ctl.set_setpoint(c.sp2); sp = c.sp2; cooling = sp < tr_prev; }
                const auto [tj_m, tr_m] = plant.read_sensors();
                const ChannelCommand cmd = ctl.tick(tj_m, tr_m);
                if (k > 0 && cmd.side != prev_side && prev_out_on) ok = false;
                if (cmd.output_on && cmd.side == HeatSide::Tec && cmd.device_duty > 0.0 && !cmd.valve_open) ok = false;
                prev_side = cmd.side;
                prev_out_on = cmd.output_on;
                const bool run = cmd.chiller == ChillerState::Starting || cmd.chiller == ChillerState::Running;
                if (run != prev_run) cmds++;
                prev_run = run;
                heat_only_run = ctl.heat_switch().heat_only() ? heat_only_run + 1 : 0;
                if (heat_only_run > 122) ok = false;       // 「只许加热」最多到冷水机最短间隔（60 s）为止
                plant.step(0.5, cmd);
                if (k >= change_k && c.past_max < 1e8) worst_past = std::max(worst_past, cooling ? sp - tr_m : tr_m - sp);
                tr_prev = tr_m;
                if (k >= steps - 3600) worst_tail = std::max(worst_tail, std::fabs(tr_m - sp));
            }
            worst_cmds = std::max(worst_cmds, cmds);
        }
        ok = ok && worst_tail <= c.tail_max + 1e-6 && worst_past <= c.past_max + 1e-6 && worst_cmds <= c.chiller_cmds_max;
        if (!ok) fails++;
        std::printf("[%s] %-30s | past=%+.3fK | tail=%.3fK | 冷水机启停命令 %d 次\n",
                    ok ? "PASS" : "FAIL", c.label, worst_past, worst_tail, worst_cmds);
    }

    std::printf(fails ? "\nEasyMax 闭环验收：%d 项未通过\n" : "\nEasyMax 闭环验收：全部 33 项通过！\n", fails);
    return fails ? 1 : 0;
}
