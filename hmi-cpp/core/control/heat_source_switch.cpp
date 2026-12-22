#include "heat_source_switch.hpp"
#include <algorithm>
#include <cmath>

namespace tec {

void HeatSourceSwitch::start(double t, double sp, double tr) {
    if (sp < tr - p_.band_k) {             // 起步就是降温：先通水，等完直接合 TEC
        ensure_water(t);
        phase_ = Phase::Lead; seq_to_ = HeatSide::Tec; seq_until_ = lead_until_; seq_from_hold_ = false; seq_fresh_ = true;
    }
}

void HeatSourceSwitch::start_coordinated(double t, double sp, double tr, bool is_ramp) {
    if (!is_ramp && sp < tr - 1.5) {
        ensure_water(t);
        phase_ = Phase::Lead; seq_to_ = HeatSide::Tec; seq_until_ = lead_until_; seq_from_hold_ = false; seq_fresh_ = true;
    }
}

void HeatSourceSwitch::tick_water(double t) {
    if (chiller_ == ChillerState::Starting && t - chiller_since_ >= p_.chiller_start_delay_s) chiller_ = ChillerState::Running;
    else if (chiller_ == ChillerState::Stopping && t - chiller_since_ >= p_.chiller_stop_delay_s) chiller_ = ChillerState::Idle;
    if (water_closing_ && chiller_ == ChillerState::Idle) {
        water_closing_ = false;
        valve_open_ = false;
        events_.push_back({t, "冷却水阀关闭"});
    }
}

bool HeatSourceSwitch::cold_start_needed() const {
    return !(valve_open_ && !water_closing_) && !(water_closing_ && chiller_ != ChillerState::Idle);
}

void HeatSourceSwitch::open_water(double t) {
    if (!valve_open_) valve_opens_++;
    water_closing_ = false;
    valve_open_ = true;
    if (chiller_ == ChillerState::Idle) {
        chiller_ = p_.chiller_start_delay_s > 0 ? ChillerState::Starting : ChillerState::Running;
        chiller_since_ = t;
        last_cold_start_ = t; have_cold_start_ = true;
    } else if (chiller_ == ChillerState::Stopping) {
        chiller_ = ChillerState::Running;   // 撤销关水：冷水机还在转，直接接着用，不算冷启动
    }
}

void HeatSourceSwitch::ensure_water(double t) {
    if (valve_open_ && !water_closing_) {
        const double left = lead_until_ - t;
        if (!(left > 0 && left <= p_.water_lead_s)) lead_until_ = t;   // 水早就通着：不用等
        return;
    }
    lead_until_ = t + p_.water_lead_s;
    open_water(t);
    events_.push_back({t, "冷却水阀打开（接 TEC 前通水）"});
}

void HeatSourceSwitch::release_water(double t) {
    if (!valve_open_ || water_closing_) return;
    water_closing_ = true;
    if (chiller_ == ChillerState::Starting || chiller_ == ChillerState::Running) {
        chiller_ = p_.chiller_stop_delay_s > 0 ? ChillerState::Stopping : ChillerState::Idle;
        chiller_since_ = t;
    }
}

bool HeatSourceSwitch::pre(double t) {
    tick_water(t);
    if (phase_ == Phase::Switch && t >= seq_until_) {
        side_ = seq_to_;
        enabled_ = true;
        flips_++;
        events_.push_back({t, side_ == HeatSide::Tec ? "切到 TEC 制冷" : "切回加热棒"});
        if (side_ == HeatSide::Tec) { heat_only_ = false; have_ep_ = seq_from_hold_; ep_since_ = t; }
        else have_ep_ = false;
        sign_side_ = -1;
        phase_ = Phase::None;
        return true;
    }
    return false;
}

int HeatSourceSwitch::pre_coordinated(double t) {
    tick_water(t);
    if (phase_ == Phase::Switch && t >= seq_until_) {
        side_ = seq_to_;
        enabled_ = true;
        flips_++;
        events_.push_back({t, side_ == HeatSide::Tec ? "切到 TEC 制冷" : "切回加热棒"});
        if (side_ == HeatSide::Tec) {
            heat_only_ = false;
            have_ep_ = false;
        } else {
            have_ep_ = false;
            have_to_heater_ = true;
            last_to_heater_t_ = t;
        }
        sign_side_ = -1;
        phase_ = Phase::None;
        return side_ == HeatSide::Tec ? 1 : 0;
    }
    return -1;
}

int HeatSourceSwitch::signed_side(double t, double d) {
    const int s = std::fabs(d) <= p_.sign_deadband_pct ? -1 : (d > 0 ? 0 : 1);
    const int cur = side_ == HeatSide::Heater ? 0 : 1;
    if (s == -1 || s == cur) { sign_side_ = -1; return s; }
    if (sign_side_ != s) { sign_side_ = s; sign_since_ = t; }
    return t - sign_since_ >= p_.sign_dwell_s - 1e-9 ? s : -1;
}

void HeatSourceSwitch::begin_to_tec(double t, bool from_hold) {
    ensure_water(t);
    phase_ = Phase::Lead; seq_to_ = HeatSide::Tec; seq_until_ = lead_until_; seq_from_hold_ = from_hold; seq_fresh_ = false;
}

void HeatSourceSwitch::begin_switch(double t, HeatSide to, bool keep_water) {
    enabled_ = false;
    const bool fh = phase_ != Phase::None ? seq_from_hold_ : false;
    phase_ = Phase::Switch; seq_to_ = to; seq_until_ = t + p_.switch_s; seq_from_hold_ = fh; seq_fresh_ = false;
    if (to == HeatSide::Heater && !keep_water) release_water(t);
}

bool HeatSourceSwitch::cold_start_too_soon(double t) const {
    return cold_start_needed() && have_cold_start_ && t - last_cold_start_ < p_.chiller_min_gap_s;
}

bool HeatSourceSwitch::gate_tec(double t) {
    if (cold_start_too_soon(t)) { hold(t); return false; }
    return true;
}

void HeatSourceSwitch::hold(double t) {
    holding_ = true;
    heat_only_ = true;
    have_heat_since_ = false;
    events_.push_back({t, "冷水机刚启动过，等够最短间隔再接 TEC"});
}

void HeatSourceSwitch::post(double t, double demand) {
    if (phase_ != Phase::None) {
        if (phase_ == Phase::Lead) {
            const bool forced = seq_from_hold_ || seq_fresh_;
            const int by = forced ? 1 : signed_side(t, demand);
            if (t >= seq_until_) {
                if (forced || by == 1) begin_switch(t, HeatSide::Tec);
                else {
                    phase_ = Phase::None;
                    events_.push_back({t, "通水等完功率已不指向 TEC：不切，水收回"});
                    release_water(t);
                }
            }
        }
        return;
    }
    if (side_ == HeatSide::Heater) {
        if (holding_) {
            if (demand > p_.sign_deadband_pct) {
                if (!have_heat_since_) { have_heat_since_ = true; heat_since_ = t; }
                if (t - heat_since_ >= p_.sign_dwell_s - 1e-9) {
                    holding_ = false; heat_only_ = false; sign_side_ = -1;
                    return;
                }
            } else {
                have_heat_since_ = false;
            }
            if (cold_start_too_soon(t)) return;
            holding_ = false;
            begin_to_tec(t, true);
            return;
        }
        if (signed_side(t, demand) == 1 && gate_tec(t)) begin_to_tec(t, false);
    } else {
        if (have_ep_ && p_.min_cool_after_hold_s > 0 && t - ep_since_ < std::max(1.0, p_.min_cool_after_hold_s)) { sign_side_ = -1; return; }
        if (signed_side(t, demand) == 0) begin_switch(t, HeatSide::Heater);
    }
}

void HeatSourceSwitch::post_coordinated(double t, double sp_cur, double tr_val, double tj, double tj_sp,
                                        double xr, double w2, double b_ctrl, double tw, double tau,
                                        double d_filt, double last_p_plus_i, double demand,
                                        bool in_boost, bool in_brake, bool ramping) {
    const double err_j = tj_sp - tj;
    const double pred_110s_tr = xr + 110.0 * std::max(0.0, (w2 - xr - b_ctrl) / std::max(1.0, tau));
    const bool proactive_exo_cool = (!in_boost) && (tr_val > sp_cur - 0.30) && (pred_110s_tr > sp_cur + 0.04) && (err_j < -1.2);
    const bool active_cool_step = (tr_val > sp_cur + 0.45) && (tj_sp < sp_cur + b_ctrl - 0.70);
    const bool near_ambient = p_.hold_water && tj_sp < p_.hold_water_tj_max + (hold_water_on_ ? 5.0 : 0.0);

    // 目标变了（快速升温、或者最后要停的夹套温度离开了室温附近），前面「水收早了又得开」的教训就不算数了——在哪一侧都要忘
    if (in_boost || sp_cur + b_ctrl >= p_.hold_water_tj_max + 5.0) { hold_water_keep_ = false; hold_water_released_ = -1e9; }

    // 冷水机最短间隔一到就放开「只许加热」。不放开的话内环输出被卡在 ≥ 0，下面「demand < −2」永远不成立，再也回不到 TEC：
    // 之后放热、甚至把目标往下调，都不会制冷
    if (holding_ && !cold_start_too_soon(t)) { holding_ = false; heat_only_ = false; }

    if (phase_ != Phase::None) {
        over_since_ = under_since_ = -1;
        if (phase_ == Phase::Lead) {
            // 等水这 5 s 之后的确认，必须比下面「要 TEC」的门槛松：比它严就会请求一次撤一次，水阀和冷水机来回启停、TEC 一直接不上
            const bool want_cool = in_brake || proactive_exo_cool || active_cool_step || seq_fresh_ || seq_from_hold_ ||
                                   (!in_boost && err_j < -0.3 && demand < -1.0);
            if (t >= seq_until_) {
                if (want_cool) {
                    begin_switch(t, HeatSide::Tec);
                } else {
                    phase_ = Phase::None;
                    events_.push_back({t, "通水等完功率已不指向 TEC：不切，水收回"});
                    release_water(t);
                }
            }
        }
        return;
    }

    if (side_ == HeatSide::Heater) {
        bool want_tec = false;
        double dwell_req = 3.0;
        if (in_boost) {
            want_tec = false;
            dwell_req = 999.0;
        } else if (in_brake) {
            want_tec = true;
            dwell_req = 0.5;
        } else if (tj_sp < 23.0) {
            want_tec = (err_j < -0.6 && last_p_plus_i < -2.0 && demand < -2.0);
            dwell_req = 4.0;
        } else {
            const bool just_switched_h = have_to_heater_ && (t - last_to_heater_t_ < 75.0);
            const bool still_heating_tr = (w2 - xr - b_ctrl) > -0.05;
            const double over_j_thr = just_switched_h ? -2.20 : -1.35;
            const bool exo_or_over = proactive_exo_cool || (!just_switched_h && active_cool_step) ||
                                     (still_heating_tr && tr_val > sp_cur + 0.12 && pred_110s_tr > sp_cur + 0.12 && err_j < over_j_thr) ||
                                     (err_j < -3.5 && tr_val > sp_cur - 0.3);
            want_tec = exo_or_over && (last_p_plus_i < -3.0) && (demand < -3.0);
            dwell_req = active_cool_step ? 2.0 : 3.0;
        }

        // 上面的门槛看的是夹套偏差，加热棒零出力时它只有釜温误差的两倍多，差一点够不着就会永远停在 +0.3 ~ +0.5 K。
        // 室温附近改按时间看：釜内一直偏热就先通水，通着水还压不住才合 TEC
        if (!near_ambient || ramping || in_boost || in_brake || demand > 1.0 || xr < sp_cur + 0.5 * p_.over_k) over_since_ = -1;
        else if (over_since_ < 0 && demand <= 0.0 && xr > sp_cur + p_.over_k && err_j < -0.10) over_since_ = t;
        const double over_s = over_since_ < 0 ? 0.0 : t - over_since_;
        const bool gliding = xr + (1.0 - std::exp(-p_.glide_s / std::max(1.0, tau))) * std::min(0.0, w2 - xr - b_ctrl) < sp_cur;
        tick_hold_water(t, over_s, demand, near_ambient, in_boost, want_tec, gliding);
        const bool over_with_water = hold_water_on_ && err_j < -0.2 && over_s >= p_.over_to_tec_s && t - hold_water_since_ >= p_.over_to_tec_s;
        if (over_with_water) { want_tec = true; dwell_req = 0.5; }

        if (want_tec) {
            if (sign_side_ != 1) { sign_side_ = 1; sign_since_ = t; }
            if (t - sign_since_ >= dwell_req - 1e-9) {
                if (cold_start_too_soon(t)) {
                    if (!holding_) hold(t);
                } else {
                    holding_ = false;
                    hold_water_on_ = false;          // 要接 TEC 了：水归切换序列管
                    ensure_water(t);
                    phase_ = Phase::Lead; seq_to_ = HeatSide::Tec; seq_until_ = lead_until_;
                    seq_from_hold_ = false; seq_fresh_ = (in_brake || proactive_exo_cool || active_cool_step || over_with_water);
                }
            }
        } else {
            sign_side_ = -1;
            if (holding_ && demand > 2.0) {
                holding_ = false;
                heat_only_ = false;
            }
        }
    } else {
        bool want_heater = false;
        double dwell_h = 2.0;
        if (in_brake) {
            want_heater = false;
            dwell_h = 999.0;
        } else if ((sp_cur < 32.0) && (tr_val > sp_cur + 0.18) &&
                   (xr + (std::max(15.0, tw) + 32.0) * std::min(0.0, (w2 - xr - b_ctrl) / std::max(1.0, tau)) > sp_cur + 0.06)) {
            // 常温/低温目标（<32 ℃）主动降温途中：按釜壁滞后 tw + 电热死区预留滑行提前量，未到滑行窗口前由 TEC 零出力滑行，严禁中途切回电热反烧
            want_heater = false;
            dwell_h = 999.0;
        } else if (tj_sp >= 28.0 && !proactive_exo_cool && !active_cool_step) {
            const double flare_s = std::min(6.0, std::max(1.2, 0.14 * std::max(0.0, tj - 23.0)));
            const double err_flare = tj_sp - (tj + flare_s * std::min(0.0, d_filt));
            want_heater = (err_flare >= -0.65);
            dwell_h = 0.5;
        } else {
            want_heater = (err_j > 0.35) && (last_p_plus_i > 1.5) && (demand > 1.5);
            dwell_h = 2.0;
        }

        // 室温附近：釜内持续偏冷就早点回加热棒（上面那条要偏到 −0.16 K 才够得着），而且水接着通，不停冷水机、不关阀
        // 看的是最后要停在哪儿（目标 + 偏置 = 稳住以后的夹套温度）：往 40 ℃ 降的途中夹套目标也会低过 28 ℃，那不是室温附近保温
        const bool keep_water = p_.hold_water && !ramping && tj_sp < p_.keep_water_tj_max && sp_cur + b_ctrl < p_.hold_water_tj_max && !in_brake;
        const bool under = keep_water && demand >= 0.0 && xr < sp_cur - p_.under_k && err_j > 0.08;
        if (!under) under_since_ = -1;
        else if (under_since_ < 0) under_since_ = t;
        if (under && t - under_since_ >= 20.0) { want_heater = true; dwell_h = 0.5; }

        if (want_heater) {
            if (sign_side_ != 0) { sign_side_ = 0; sign_since_ = t; }
            if (t - sign_since_ >= dwell_h - 1e-9) {
                begin_switch(t, HeatSide::Heater, keep_water);
                if (keep_water) { hold_water_on_ = true; hold_water_since_ = t; hold_water_release_since_ = -1; }
            }
        } else {
            sign_side_ = -1;
        }
    }
}

// 室温附近保温时的常开水：该通时通上，用不着了再收。只在加热棒侧、没有切换序列在走的时候调
void HeatSourceSwitch::tick_hold_water(double t, double over_s, double demand, bool near_ambient, bool in_boost, bool want_tec, bool gliding) {
    if (!hold_water_on_) {
        if (over_s < (gliding ? p_.glide_wait_s : p_.hold_water_on_s) || want_tec || cold_start_too_soon(t)) return;
        if (t - hold_water_released_ < p_.hold_water_reopen_s) hold_water_keep_ = true;
        hold_water_on_ = true; hold_water_since_ = t; hold_water_release_since_ = -1;
        lead_until_ = t + p_.water_lead_s;           // 紧接着就要合 TEC 的话，照样等够通水时间
        open_water(t);
        events_.push_back({t, "冷却水阀打开（室温附近保温，水常开，加热棒细调）"});
        return;
    }
    const bool surplus = !near_ambient || (demand > p_.hold_water_release_pct && !hold_water_keep_);
    if (!surplus) hold_water_release_since_ = -1;
    else if (hold_water_release_since_ < 0) hold_water_release_since_ = t;
    if (in_boost || (hold_water_release_since_ >= 0 && t - hold_water_release_since_ > p_.hold_water_release_s)) {
        if (in_boost || !near_ambient) hold_water_keep_ = false;     // 目标变了，前面的教训不算数了
        else hold_water_released_ = t;
        hold_water_on_ = false;
        release_water(t);
    }
}

}  // namespace tec
