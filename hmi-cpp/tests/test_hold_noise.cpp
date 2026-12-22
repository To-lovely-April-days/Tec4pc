// 釜内读数跳动大时稳不稳得住（目标 ±0.1 ℃）。
// 跳动用 2026-12-22 硅油那一炉的实测回放（testdata/probe-noise-oil.csv）：釜温本身没动，只有读数在跳。
// 判的是釜温真值，不是读数。用法：test_hold_noise <probe-noise-oil.csv>
#include "../core/station/channel_controller.hpp"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <deque>
#include <fstream>
#include <random>
#include <string>
#include <vector>
using namespace tec;

static int g_fail = 0;
static void check(bool ok, const std::string& what) {
    std::printf("%s %s\n", ok ? "  通过" : "✗ 没过", what.c_str());
    if (!ok) g_fail++;
}
static bool water_runs(ChillerState c) { return c == ChillerState::Starting || c == ChillerState::Running; }

struct Case {
    double sp, start;
    double tau = 1180;          // 釜的真实时间常数
    double tau_guess = 1180;    // 控制器以为的
    double bias_err = 1.0;      // 稳态偏置表估错几倍
    double noise = 1.0;         // 实测跳动放大几倍；0 = 没有跳动
    double heat = 0.0;          // 第 2 小时起放热 15 min（K/s）
    double slow_max = 4.0;      // 1 = 关掉「跳动大就放慢」
    bool real_jacket = false;   // 夹套按 2026-12-22 实测标定：加热 0.177、TEC 全开约 0.2、155 ℃ 自己散热约 0.044 K/s
    bool old_landing = false;   // 用加「补完最后零点几度」以前的参数
};
struct Result { double worst = 0, peak = -1e9, over = -1e9, t1 = -1, t01 = 0; int flips = 0; };   // over = 全程冲过；t01 = 最后一次在 ±0.1 外（min）

static double true_bias(double tr) { return std::max(0.4, 0.9 + 0.17 * (tr - 25.0)); }

// 干式模块 + 加热棒 + TEC + 冷却水的简化模型，和 test_auto_tuner 里那一套同源
static Result run(const Case& c, const std::vector<double>& nz) {
    std::vector<GainRow> rows;
    for (double t : {-15.0, 0.0, 15.0, 25.0, 40.0, 55.0, 70.0, 90.0}) {
        GainRow r;
        r.temp = t; r.kp = 14.5 + t * 0.015; r.ki = 0.129 + t * 0.00012; r.kd = 165 + t * 0.15;
        r.steady_bias = true_bias(t) * c.bias_err;
        r.heat_ratio = t <= 25 ? 4.0 : t <= 40 ? 2.8 : t <= 55 ? 1.8 : t <= 70 ? 1.4 : 1.15;
        rows.push_back(r);
    }
    ChannelConfig cfg;
    auto& u = cfg.outer;
    u.tw = 16; u.tau = c.tau_guess;
    u.fast.enabled = true; u.fast.boost_max = 60; u.fast.rc_nom = c.real_jacket ? 0.08 : 0.19; u.fast.heater_mom_gain = 1.03; u.fast.tj_cap = 180;
    u.fast.noise_slow_max = c.slow_max;
    if (c.old_landing) { u.fast.land_s = 0.0; u.fast.passive_k = 0.0012; u.fast.hot_brake_k = 0.0; }
    const double kh = c.real_jacket ? 0.177 : 0.255, kc = c.real_jacket ? 0.09 : 0.185, k_sink = c.real_jacket ? 0.0002 : 0.00048,
                 k_amb = c.real_jacket ? 0.0001 : 0.00078, heat_lag = c.real_jacket ? 10 : 26;
    const GainTable table(rows);          // 控制器只引用它，要活到跑完
    ChannelController ctl(table, cfg);

    std::mt19937 rng(3);
    std::normal_distribution<double> nj(0.0, 0.010), nr(0.0, 0.004);
    double tr = c.start, tj = c.start + (c.sp > c.start ? 1 : 3), tw = tj, sink = tj;
    double duty = 0, h1 = 0, h2 = 0, cool = 0, flow = 0;
    std::deque<double> heat_q(c.real_jacket ? 60 : 44, 0.0), wall_q(16, tj);   // 加热 15 / 11 s、釜壁 4 s 的纯滞后，每 0.25 s 一格
    ctl.start(ControlMode::Reactor, c.sp);
    Result out;
    HeatSide side = HeatSide::Heater;
    const int kHold = 2 * 7200, kEnd = 4 * 7200;
    const long n = static_cast<long>(nz.size());
    for (int k = 0; k < kEnd; k++) {
        const long i = k / 2, lap = i / n;
        const double z = n == 0 ? 0.0 : nz[static_cast<size_t>(lap % 2 ? n - 1 - i % n : i % n)] * c.noise * (tj - tr);
        const auto o = ctl.tick(std::round((tj + nj(rng)) * 1000) / 1000, std::round((tr + nr(rng) + z) * 100) / 100);
        if (k >= kHold && o.side != side) out.flips++;
        side = o.side;
        const double exo = (c.heat > 0 && k >= kHold && k < kHold + 1800) ? c.heat : 0.0;
        const double h = 0.25;
        for (int s = 0; s < 2; s++) {
            if (!o.output_on) duty = 0;
            else duty += std::max(-15.0, std::min(15.0, o.device_duty - duty));
            const bool tec = o.side == HeatSide::Tec;
            const double w = o.valve_open ? (water_runs(o.chiller) ? 1.0 : 0.08) : 0.0;
            flow += (w - flow) * (1 - std::exp(-h / 16));
            heat_q.push_back(o.output_on && !tec ? std::max(0.0, -duty) : 0.0);
            h1 += (heat_q.front() - h1) * (1 - std::exp(-h / heat_lag)); heat_q.pop_front();
            h2 += (h1 - h2) * (1 - std::exp(-h / 5));
            cool += ((o.output_on && tec ? std::max(0.0, duty) : 0.0) - cool) * (1 - std::exp(-h / 12));
            const double uc = cool / 100;
            const double eff = tj < sink ? std::max(0.0, 1 - (sink - tj) / 64) : 1 + 0.002 * std::min(80.0, tj - sink);
            const double q = kc * uc * eff + k_sink * (1 + 1.8 * flow) * (tj - sink);
            sink += h * ((q + 0.11 * uc * uc) / 0.35 - 0.14 * flow * (sink - 20) - 0.0012 * (sink - 21));
            tj += h * (kh * h2 / 100 - q - k_amb * (tj - 21) - 0.00075 * (tj - tr));
            wall_q.push_back(tj);
            tw += (wall_q.front() - tw) * (1 - std::exp(-h / 12)); wall_q.pop_front();
            tr += h * ((tw - tr - true_bias(tr)) / c.tau + exo);
        }
        if (out.t1 < 0 && std::fabs(tr - c.sp) < 1) out.t1 = k / 120.0;
        out.over = std::max(out.over, tr - c.sp);
        if (std::fabs(tr - c.sp) > 0.1) out.t01 = k / 120.0;
        if (k >= kHold) { out.worst = std::max(out.worst, std::fabs(tr - c.sp)); out.peak = std::max(out.peak, tr - c.sp); }
    }
    return out;
}

static std::string f2(double v) { char b[32]; std::snprintf(b, sizeof b, "%.2f", v); return b; }

int main(int argc, char** argv) {
    if (argc < 2) return 2;
    std::vector<double> nz;
    std::ifstream in(argv[1]);
    for (std::string line; std::getline(in, line);)
        if (!line.empty() && line[0] != '#') nz.push_back(std::stod(line));
    if (nz.size() < 1000) { std::printf("读不到跳动数据 %s\n", argv[1]); return 2; }

    std::printf("── 稳住以后釜温在 ±0.1 ℃ 以内，也不来回切热源 ──\n");
    const auto hold = [&](const char* name, const Case& c) {
        const Result r = run(c, nz);
        check(r.worst <= 0.10 && r.flips == 0, std::string(name) + "：最大偏 " + f2(r.worst) + " ℃，切热源 " + std::to_string(r.flips) + " 次");
    };
    { Case c{135, 115}; hold("135 ℃", c); }
    { Case c{90, 70}; hold("90 ℃", c); }
    { Case c{60, 40}; hold("60 ℃", c); }
    { Case c{25, 45}; hold("25 ℃", c); }
    { Case c{5, 25}; hold("5 ℃", c); }
    { Case c{135, 115}; c.tau = 500; c.tau_guess = 1180; hold("135 ℃，料比整定时少一半多", c); }
    { Case c{135, 115}; c.tau = 2000; c.tau_guess = 1180; hold("135 ℃，料比整定时多七成", c); }
    { Case c{135, 115}; c.bias_err = 0.7; hold("135 ℃，稳态偏置表低三成", c); }
    { Case c{135, 115}; c.bias_err = 1.3; hold("135 ℃，稳态偏置表高三成", c); }

    std::printf("── 这份跳动确实考得住：关掉「放慢」就稳不住 ──\n");
    Case off{135, 115}; off.slow_max = 1;
    const Result ro = run(off, nz);
    check(ro.worst > 0.5, "关掉以后 135 ℃ 最大偏 " + f2(ro.worst) + " ℃，切热源 " + std::to_string(ro.flips) + " 次");

    std::printf("── 不拖慢升温；真放热还管得住 ──\n");
    const Result rn = run(Case{135, 115}, nz);
    check(rn.t1 > 0 && rn.t1 < ro.t1 + 1.0, "115→135 ℃ 到差 1 ℃：" + f2(rn.t1) + " min（关掉时 " + f2(ro.t1) + " min）");
    { Case c{135, 115}; c.heat = 0.005; const Result r = run(c, nz); check(r.peak < 1.0, "跳动 + 强放热 15 min：最高冲过 " + f2(r.peak) + " ℃"); }
    Case q{135, 115}; q.noise = 0; q.heat = 0.005;
    Case q1 = q; q1.slow_max = 1;
    const Result a = run(q, nz), b = run(q1, nz);
    check(std::fabs(a.peak - b.peak) < 0.02, "没有跳动时放热反应和原来一样：" + f2(a.peak) + " / " + f2(b.peak) + " ℃");

    std::printf("── 夹套按实测标定（散热慢、TEC 弱）：升温不冲过，最后 1 ℃ 不拖拉 ──\n");
    const auto rise = [&](const char* name, double from, double to, double limit_min) {
        for (const double z : {0.0, 1.0}) {
            Case c; c.sp = to; c.start = from; c.noise = z; c.real_jacket = true;
            Case o = c; o.old_landing = true;
            const Result r = run(c, nz), was = run(o, nz);
            check(r.over <= 0.10 && r.worst <= 0.10 && r.t01 < limit_min,
                  std::string(name) + (z > 0 ? "（有跳动）" : "（无跳动）") + "：冲过 " + f2(std::max(0.0, r.over)) + " ℃，稳进 ±0.1 用 " + f2(r.t01) +
                      " min；以前冲过 " + f2(std::max(0.0, was.over)) + " ℃，" + f2(was.t01) + " min");
        }
    };
    rise("25→60 ℃", 25, 60, 40);
    rise("60→90 ℃", 60, 90, 40);
    rise("94→135 ℃", 94, 135, 46);
    rise("25→135 ℃", 25, 135, 72);

    std::printf(g_fail ? "\n%d 项没过\n" : "\n读数跳动下的控温：全部通过\n", g_fail);
    return g_fail ? 1 : 0;
}
