// 控温主循环里几种控温方式的测试：按速率 / 按时长的斜坡、结晶的分段曲线、蒸回流。只核「这一拍的目标给得对不对」。
// 后面几段是加热棒 / TEC 切换逻辑的：请求和确认的门槛要配得上，「只许加热」到点要放开，室温附近保温时冷却水常开。
#include "../core/station/channel_controller.hpp"
#include <algorithm>
#include <cmath>
#include <cstdio>
using namespace tec;
static int fails = 0;
#define CHECK(c) do { if (!(c)) { std::printf("失败 %s:%d  %s\n", __FILE__, __LINE__, #c); fails++; } } while (0)
static bool near(double a, double b, double tol = 1e-6) { return std::fabs(a - b) < tol; }

// 直接推 EasyMax 那套切换逻辑一拍：目标 20、釜内 20.3，夹套比夹套目标高 over_j，内环想要的出力是 demand（正 = 加热）
struct TickOpt { bool boost = false, brake = false, ramp = false; double tj_sp = 20.0, bias = 0.5; };
static void sw_tick(HeatSourceSwitch& sw, double t, double over_j, double demand, const TickOpt& o = {}) {
    sw.pre_coordinated(t);
    if (sw.heat_only()) demand = std::max(0.0, demand);          // 内环在「只许加热」时就是这么卡的
    sw.post_coordinated(t, 20.0, 20.3, o.tj_sp + over_j, o.tj_sp, 20.3, 20.3, o.bias, 35.0, 880.0, 0.0, demand, demand, o.boost, o.brake, o.ramp);
}

int main() {
    GainTable table({{0, 10, 0.03, 0, 1.5, 3.5}, {80, 10, 0.03, 0, 5.0, 3.5}});
    ChannelConfig cfg;
    // 夹套控温，按速率 2 K/min 从 20 升到 30：0.5 s 一拍，每拍目标涨 1/60 K
    { ChannelController c(table, cfg); Target t; t.value = 30; t.arrive = Arrive::Rate; t.rate_k_per_min = 2; c.start(ControlMode::Jacket, t);
      c.tick(20.0, {}); CHECK(near(c.setpoint_now(), 20.0)); CHECK(!c.ramp_done());
      for (int i = 0; i < 120; i++) c.tick(20.0, {});            // 过了 60 s
      CHECK(near(c.setpoint_now(), 22.0)); CHECK(near(c.setpoint(), 30.0));
      for (int i = 0; i < 600; i++) c.tick(20.0, {});            // 再过 300 s：早该到了
      CHECK(near(c.setpoint_now(), 30.0)); CHECK(c.ramp_done()); }
    // 按时长 10 min 从 60 降到 20：速率 −4 K/min
    { ChannelController c(table, cfg); Target t; t.value = 20; t.arrive = Arrive::Duration; t.duration_min = 10; c.start(ControlMode::Jacket, t);
      c.tick(60.0, {});
      for (int i = 0; i < 600; i++) c.tick(60.0, {});            // 300 s，走了一半
      CHECK(near(c.setpoint_now(), 40.0)); }
    // 尽快：目标直接就是终点
    { ChannelController c(table, cfg); c.start(ControlMode::Jacket, 45.0); auto cmd = c.tick(20.0, {}); CHECK(near(cmd.jacket_sp, 45.0)); CHECK(c.ramp_done()); }
    // 在控时改目标
    { ChannelController c(table, cfg); c.start(ControlMode::Jacket, 45.0); c.tick(20.0, {}); c.set_setpoint(10.0); auto cmd = c.tick(20.0, {}); CHECK(near(cmd.jacket_sp, 10.0)); }
    // 结晶：60 →（30 min）45 →（20 min）45 保温 →（50 min）20，起点是开控时的釜内 60
    { ChannelController c(table, cfg); c.start_profile({{45, 30}, {45, 20}, {20, 50}});
      c.tick(62.0, 60.0); CHECK(c.segment_index() == 0); CHECK(near(c.setpoint_now(), 60.0)); CHECK(near(c.segment_remaining_s(), 1800.0));
      for (int i = 0; i < 1800; i++) c.tick(62.0, 60.0);         // 15 min
      CHECK(c.segment_index() == 0); CHECK(near(c.setpoint_now(), 52.5)); CHECK(near(c.setpoint(), 45.0));
      for (int i = 0; i < 2400; i++) c.tick(62.0, 60.0);         // 35 min：第 2 段保温
      CHECK(c.segment_index() == 1); CHECK(near(c.setpoint_now(), 45.0));
      for (int i = 0; i < 4800; i++) c.tick(62.0, 60.0);         // 75 min：第 3 段走了 25 min
      CHECK(c.segment_index() == 2); CHECK(near(c.setpoint_now(), 32.5)); CHECK(near(c.segment_remaining_s(), 1500.0));
      for (int i = 0; i < 4000; i++) c.tick(62.0, 60.0);         // 全部走完：停在最后的目标上
      CHECK(c.profile_done()); CHECK(near(c.setpoint_now(), 20.0)); }
    // 蒸回流：夹套目标 = 釜内 + 8
    { ChannelController c(table, cfg); c.start_reflux(8.0); auto cmd = c.tick(70.0, 65.0); CHECK(near(cmd.jacket_sp, 73.0));
      cmd = c.tick(72.0, 66.5); CHECK(near(cmd.jacket_sp, 74.5)); CHECK(cmd.side == HeatSide::Heater); }
    // 夹套目标不会超过 200
    { ChannelController c(table, cfg); c.start(ControlMode::Jacket, 260.0); auto cmd = c.tick(20.0, {}); CHECK(near(cmd.jacket_sp, 200.0)); }
    // 要 TEC 的条件一直成立、只是夹套偏得不多（0.8 K）：等完 5 s 水就该接上，不能请求一次撤一次
    { HeatSourceSwitch sw;
      for (double t = 0; t < 60; t += 0.5) sw_tick(sw, t, 0.8, -5.0);
      CHECK(sw.side() == HeatSide::Tec); CHECK(sw.flips() == 1); CHECK(sw.valve_opens() == 1); }
    // 等水时出力已经不指向 TEC：照样撤，水收回
    { HeatSourceSwitch sw;
      for (double t = 0; t < 6; t += 0.5) sw_tick(sw, t, 0.8, -5.0);
      for (double t = 6; t < 60; t += 0.5) sw_tick(sw, t, 0.0, 0.0);
      CHECK(sw.side() == HeatSide::Heater); CHECK(sw.flips() == 0); CHECK(!sw.valve_open()); }
    // 冷水机刚停又要 TEC：等最短间隔（60 s）期间只许加热，间隔一到必须放开、接上 TEC，不能一直锁着
    { HeatSourceSwitch sw; bool held = false; double t = 0;
      for (; t < 6; t += 0.5) sw_tick(sw, t, 0.8, -5.0);          // 4 s 时通水，冷水机冷启动
      for (; t < 45; t += 0.5) sw_tick(sw, t, 0.0, 0.0);          // 撤回：停冷水机，30 s 后关阀
      CHECK(!sw.valve_open());
      for (; t < 60; t += 0.5) { sw_tick(sw, t, 0.8, -5.0); held = held || sw.heat_only(); CHECK(sw.side() == HeatSide::Heater); CHECK(!sw.valve_open()); }
      CHECK(held);
      for (; t < 90; t += 0.5) sw_tick(sw, t, 0.8, -5.0);
      CHECK(!sw.heat_only()); CHECK(sw.side() == HeatSide::Tec); }
    // 室温附近保温、加热棒零出力还一直偏热一点（够不着接 TEC 的门槛）：通水，继电器留在加热棒侧；
    // 通着水还是压不住，再接 TEC
    { HeatSourceSwitch sw;
      for (double t = 0; t < 15; t += 0.5) sw_tick(sw, t, 0.25, 0.0);
      CHECK(!sw.valve_open());
      for (double t = 15; t < 100; t += 0.5) sw_tick(sw, t, 0.25, 0.0);
      CHECK(sw.valve_open()); CHECK(sw.side() == HeatSide::Heater); CHECK(sw.flips() == 0);
      for (double t = 100; t < 240; t += 0.5) sw_tick(sw, t, 0.25, 0.0);
      CHECK(sw.side() == HeatSide::Tec); CHECK(sw.valve_opens() == 1); }
    // 水通着，加热棒要出的力一直很大：水是多余的负载，10 min 后收；出力不大就一直通着
    { HeatSourceSwitch lo, hi;
      for (double t = 0; t < 40; t += 0.5) { sw_tick(lo, t, 0.25, 0.0); sw_tick(hi, t, 0.25, 0.0); }
      CHECK(lo.valve_open()); CHECK(hi.valve_open());
      // 水冷的时候光抵水就要十几个点：这不算多余
      { HeatSourceSwitch cold;
        for (double t = 0; t < 40; t += 0.5) sw_tick(cold, t, 0.25, 0.0);
        for (double t = 40; t < 2000; t += 0.5) sw_tick(cold, t, 0.0, 18.0);
        CHECK(cold.valve_open()); CHECK(cold.valve_opens() == 1); }
      for (double t = 40; t < 600; t += 0.5) { sw_tick(lo, t, 0.0, 6.0); sw_tick(hi, t, 0.0, 30.0); }
      CHECK(hi.valve_open());
      for (double t = 600; t < 700; t += 0.5) { sw_tick(lo, t, 0.0, 6.0); sw_tick(hi, t, 0.0, 30.0); }
      CHECK(!hi.valve_open()); CHECK(lo.valve_open()); CHECK(lo.valve_opens() == 1); }
    // 收了水、不久又热得重新开：收错了，之后出力再大也不收；升温（boost）一来，前面的教训作废，水收掉
    { HeatSourceSwitch sw; double t = 0;
      for (; t < 40; t += 0.5) sw_tick(sw, t, 0.25, 0.0);
      for (; t < 700; t += 0.5) sw_tick(sw, t, 0.0, 30.0);
      CHECK(!sw.valve_open());
      for (; t < 740; t += 0.5) sw_tick(sw, t, 0.25, 0.0);
      CHECK(sw.valve_open()); CHECK(sw.valve_opens() == 2);
      for (; t < 5000; t += 0.5) sw_tick(sw, t, 0.0, 30.0);
      CHECK(sw.valve_open()); CHECK(sw.valve_opens() == 2);
      TickOpt b; b.boost = true;
      for (; t < 5040; t += 0.5) sw_tick(sw, t, 0.0, 30.0, b);
      CHECK(!sw.valve_open()); }
    // 夹套目标正好在「室温附近」的边上（35 ℃）：没通水时不开，已经通着的到 40 ℃ 才算离开
    { HeatSourceSwitch sw; TickOpt a, b, c; a.tj_sp = 34.0; b.tj_sp = 37.0; c.tj_sp = 41.0; double t = 0;
      { HeatSourceSwitch far; for (double u = 0; u < 100; u += 0.5) sw_tick(far, u, 0.25, 0.0, b); CHECK(!far.valve_open()); }
      for (; t < 40; t += 0.5) sw_tick(sw, t, 0.25, 0.0, a);
      CHECK(sw.valve_open());
      for (; t < 1000; t += 0.5) sw_tick(sw, t, 0.0, 6.0, b);
      CHECK(sw.valve_open());
      for (; t < 1700; t += 0.5) sw_tick(sw, t, 0.0, 6.0, c);
      CHECK(!sw.valve_open()); }
    // 釜内正往下落、自己就能落到目标：先不通水；等了 10 min 还没落到，照样通
    { HeatSourceSwitch sw; TickOpt g; g.bias = 2.0; double t = 0;
      for (; t < 590; t += 0.5) sw_tick(sw, t, 0.25, 0.0, g);
      CHECK(!sw.valve_open());
      for (; t < 620; t += 0.5) sw_tick(sw, t, 0.25, 0.0, g);
      CHECK(sw.valve_open()); }
    // 目标正在走斜坡 / 曲线：不通水
    { HeatSourceSwitch sw; TickOpt r; r.ramp = true;
      for (double t = 0; t < 100; t += 0.5) sw_tick(sw, t, 0.25, 0.0, r);
      CHECK(!sw.valve_open()); }
    // 刚通上水 1 s 就要刹车制冷：TEC 照样要等水通够 5 s
    { HeatSourceSwitch sw; TickOpt k; k.brake = true; double opened = -1, tec = -1;
      for (double t = 0; t < 60 && tec < 0; t += 0.5) {
          const bool go = opened >= 0 && t >= opened + 1.0;
          sw_tick(sw, t, go ? 4.0 : 0.25, go ? -20.0 : 0.0, go ? k : TickOpt{});
          if (opened < 0 && sw.valve_open()) opened = t;
          if (sw.side() == HeatSide::Tec) tec = t; }
      CHECK(opened >= 0); CHECK(tec - opened >= 5.0); }
    // 刚冷启动过的冷水机停了，又要为保温通水：照样等够 60 s
    { HeatSourceSwitch sw; double first = -1, second = -1; bool was = false;
      for (double t = 0; t < 120; t += 0.5) {
          sw_tick(sw, t, t < 6 ? 0.8 : t < 20 ? 0.0 : 0.25, t < 6 ? -5.0 : 0.0);
          const bool run = sw.chiller() == ChillerState::Starting || sw.chiller() == ChillerState::Running;
          if (run && !was) (first < 0 ? first : second) = t;
          was = run; }
      CHECK(first >= 0); CHECK(second - first >= 60.0); }
    // 关掉这个功能就和以前一样：不会自己通水
    { SwitchParams p; p.hold_water = false; HeatSourceSwitch sw(p);
      for (double t = 0; t < 600; t += 0.5) sw_tick(sw, t, 0.25, 0.0);
      CHECK(!sw.valve_open()); CHECK(sw.flips() == 0); }
    // 「水收早了又得开，这一炉就别再收」的记忆，升过一次温就不算数了——哪怕升温那会儿正好在 TEC 侧。
    // 不忘的话，十几个小时以后回到室温附近，水会一直开着和加热棒对着干
    { HeatSourceSwitch w; double t = 0; w.start_coordinated(0, 28, 28, false);
      auto go = [&](double s, double sp, double xr, double tj, double tj_sp, double w2, double b, double dem, bool boost) {
          for (const double e = t + s; t < e; t += 0.5) { w.pre_coordinated(t); w.post_coordinated(t, sp, xr, tj, tj_sp, xr, w2, b, 16, 900, 0, dem, dem, boost, false, false); } };
      go(60, 28, 28.1, 29.5, 30, 31.1, 3, 0, false); go(60, 28, 28.1, 30.5, 30, 31.1, 3, 0, false);      // 偏热 → 开水
      CHECK(w.valve_open()); go(700, 28, 28, 30, 30, 31, 3, 30, false);                                  // 加热棒出力大 → 收水
      go(200, 28, 28.1, 30.5, 30, 31.1, 3, 0, false); CHECK(w.valve_open());                             // 又偏热 → 又开，记住了
      go(120, 28, 28.5, 30.5, 25, 31, 3, -10, false); CHECK(w.side() == HeatSide::Tec);
      go(1800, 60, 40, 80, 100, 60, 3, 90, true); go(36000, 60, 60, 65, 65, 65, 5, 40, false);           // 升到 60 ℃ 保温 10 h
      go(600, 28, 40, 20, 15, 35, 3, -50, false); go(120, 28, 27.9, 26, 27, 30.9, 3, 5, false);
      go(1800, 28, 28, 31, 31, 31, 3, 30, false); CHECK(w.side() == HeatSide::Heater && !w.valve_open()); }
    std::printf(fails ? "\n%d 项失败\n" : "控温方式：全部通过\n", fails);
    return fails ? 1 : 0;
}
