// 整机节拍 + 硬件绑定层的测试：用两台假从站（温控器、继电器模块）跑几十拍，核对写到设备上的动作。
// 重点核三条规矩：继电器只一路一路写、DO2 / DO3 从不被碰、加热棒和 TEC 两只从不同时合着。
#include "../core/station/station.hpp"
#include "../drivers/chiller.hpp"
#include "../drivers/io8r.hpp"
#include "../drivers/rd105.hpp"
#include "../io/fake_serial.hpp"
#include "../io/modbus_rtu.hpp"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <map>
#include <mutex>
#include <stdexcept>
#include <thread>
using namespace tec;
static int fails = 0;
#define CHECK(c) do { if (!(c)) { std::printf("失败 %s:%d  %s\n", __FILE__, __LINE__, #c); fails++; } } while (0)

// 一台什么都答应的假从站：保持寄存器和线圈各一张表，写了就记住，读就原样给
struct Slave {
    std::map<int, uint16_t> regs;
    std::map<int, bool> coils;
    std::vector<int> coil_writes;      // 被 FC05 写过的线圈号（按次序）
    int fc0f = 0;                      // 收到过几次「多路一起写」
    bool violated = false;             // 出现过加热棒和 TEC 同时合着
    std::vector<uint8_t> answer(const std::vector<uint8_t>& q) {
        std::vector<uint8_t> r = {q[0], q[1]};
        const int addr = q[2] << 8 | q[3], n = q[4] << 8 | q[5];
        if (q[1] == 0x03 || q[1] == 0x04) { r.push_back(uint8_t(n * 2)); for (int i = 0; i < n; i++) { const uint16_t v = regs.count(addr + i) ? regs[addr + i] : 0; r.push_back(uint8_t(v >> 8)); r.push_back(uint8_t(v)); } }
        else if (q[1] == 0x10) { for (int i = 0; i < n; i++) regs[addr + i] = uint16_t(q[7 + i * 2] << 8 | q[8 + i * 2]); r.insert(r.end(), q.begin() + 2, q.begin() + 6); }
        else if (q[1] == 0x06) { regs[addr] = uint16_t(n); r.insert(r.end(), q.begin() + 2, q.begin() + 6); }
        else if (q[1] == 0x05) { coils[addr] = q[4] == 0xFF; coil_writes.push_back(addr); r.insert(r.end(), q.begin() + 2, q.begin() + 6);
                                 if ((coils[0] && coils[7]) || (coils[1] && coils[6])) violated = true; }
        else if (q[1] == 0x01) { uint8_t b = 0; for (int i = 0; i < n && i < 8; i++) if (coils.count(addr + i) && coils[addr + i]) b |= uint8_t(1 << i); r.push_back(1); r.push_back(b); }
        else if (q[1] == 0x0F) { fc0f++; r.insert(r.end(), q.begin() + 2, q.begin() + 6); }
        const uint16_t c = modbus_crc(r.data(), r.size()); r.push_back(uint8_t(c)); r.push_back(uint8_t(c >> 8));
        return r;
    }
};

int main() {
    Slave tc, io;
    FakeSerial s_tc([&](const std::vector<uint8_t>& q) { return tc.answer(q); });
    FakeSerial s_io([&](const std::vector<uint8_t>& q) { return io.answer(q); });
    ModbusRtu m_tc(s_tc, 1), m_io(s_io, 1);
    m_tc.inter_frame_gap_ms = m_io.inter_frame_gap_ms = 0;
    Rd105 rd(m_tc);
    Io8r relay(m_io);
    RealReactorHardware hw(rd, relay, nullptr, nullptr);
    GainTable table({{0, 10, 0.03, 0, {}, 3.5}, {80, 10, 0.03, 0, {}, 3.5}});
    ChannelConfig cfg;
    Station st(hw, table, cfg);

    // 工位 A 夹套控温到 50 ℃（假设备读回的夹套是 0 ℃ → 要加热）
    st.start(0, ControlMode::Jacket, 50.0);
    for (int i = 0; i < 6; i++) st.step();
    auto sn = st.snapshot();
    CHECK(sn.ch[0].running && sn.ch[0].output_on && sn.ch[0].side == HeatSide::Heater);
    CHECK(sn.ch[0].duty < -1.0);                     // 负 = 加热棒在出力
    CHECK(io.coils[0] && !io.coils[7]);              // 工位 A：加热棒 DO0 合，TEC DO7 断
    CHECK(!sn.valve_open && !io.coils[4]);
    CHECK(!sn.ch[1].running && !io.coils[1] && !io.coils[6]);   // 工位 B 没动

    // 改成 −30 ℃：功率翻负，3 s 后开阀通水，再 5 s 后扳到 TEC
    st.set_setpoint(0, -30.0);
    bool saw_valve_before_tec = false;
    for (int i = 0; i < 40; i++) { st.step(); if (io.coils[4] && !io.coils[7]) saw_valve_before_tec = true; }
    sn = st.snapshot();
    CHECK(saw_valve_before_tec);                     // 先通水、后接 TEC
    CHECK(sn.ch[0].side == HeatSide::Tec && io.coils[7] && !io.coils[0]);
    CHECK(sn.valve_open && io.coils[4]);
    CHECK(sn.ch[0].duty > 1.0);                      // 正 = TEC 在制冷

    // 停控：输出关，这一路两只继电器都断
    st.stop(0);
    st.step();
    sn = st.snapshot();
    CHECK(!sn.ch[0].running && !sn.ch[0].output_on && !io.coils[0] && !io.coils[7]);

    // 三条规矩
    CHECK(io.fc0f == 0);                             // 从没用过「多路一起写」
    for (int c : io.coil_writes) CHECK(c != 2 && c != 3);   // DO2 / DO3 从没被碰
    CHECK(!io.violated);                             // 加热棒和 TEC 从没同时合着

    // 温控器不答话：连续读不到就停控
    st.start(1, ControlMode::Jacket, 40.0);
    for (int i = 0; i < 4; i++) st.step();
    CHECK(st.snapshot().ch[1].running);
    FakeSerial dead([](const std::vector<uint8_t>&) { return std::vector<uint8_t>{}; });
    ModbusRtu m_dead(dead, 1, 50); m_dead.timeout_retries = 0; m_dead.inter_frame_gap_ms = 0;
    Rd105 rd_dead(m_dead);
    RealReactorHardware hw_dead(rd_dead, relay, nullptr, nullptr);
    Station st2(hw_dead, table, cfg);
    st2.start(0, ControlMode::Jacket, 40.0);
    for (int i = 0; i < 8; i++) st2.step();
    CHECK(!st2.snapshot().ch[0].running && !st2.snapshot().comm_ok);

    // ── 安全联锁：用一个能随意给读数的假硬件 ──
    struct FakeHw : ReactorHardware {
        ReactorReadings r; int ended = 0;
        ReactorReadings read() override { return r; }
        void begin_control(int) override {}
        void apply(int, const ChannelCommand&) override {}
        void end_control(int) override { ended++; }
        void set_water(bool, bool) override {}
    } fh;
    fh.r.tj[0] = fh.r.tj[1] = 25; fh.r.tr[0] = 25.0; fh.r.tr[1] = 25.0;
    Station s3(fh, table, cfg);
    SafetyLimits lim; lim.tr_max = 80; s3.set_limits(0, lim);
    s3.start(0, ControlMode::Reactor, 60.0);
    for (int i = 0; i < 4; i++) s3.step();
    CHECK(s3.snapshot().ch[0].running && s3.alarms().empty());
    fh.r.tr[0] = 80.6;                               // 釜内超上限：这一拍就停，出一条报警
    s3.step(); s3.step();
    CHECK(!s3.snapshot().ch[0].running && fh.ended == 2);          // 开机头一拍闲着的那个工位先关过一遍，加上这一次
    { auto al = s3.alarms(); CHECK(al.size() == 1 && !al[0].acked && al[0].ch == 0 && al[0].title.find("Tr 超过上限 80.0") != std::string::npos); s3.ack_alarm(al[0].id); }
    CHECK(s3.alarms()[0].acked);
    // 冷媒过热：只在这一路正用 TEC 制冷时才跳；没在制冷（加热中）水温再高也不管
    {
        FakeHw fc; fc.r.tj[0] = fc.r.tj[1] = 25; fc.r.tr[0] = 25.0; fc.r.tr[1] = 25.0; fc.r.coolant_c = 60.0;
        Station sc(fc, table, cfg);
        sc.start(0, ControlMode::Jacket, 60.0);                    // 往上升：加热棒，不用冷却水
        for (int i = 0; i < 40; i++) sc.step();
        CHECK(sc.snapshot().ch[0].running && sc.alarms().empty() && sc.snapshot().coolant_c.value_or(0) == 60.0);
        sc.stop(0);
        for (int i = 0; i < 4; i++) sc.step();
        fc.r.coolant_c = 30.0;
        sc.start(0, ControlMode::Jacket, 5.0);                     // 往下降：TEC 制冷
        bool cooling = false;
        for (int i = 0; i < 200 && !cooling; i++) { sc.step(); const auto c0 = sc.snapshot().ch[0]; cooling = c0.side == HeatSide::Tec && c0.output_on && c0.duty > 0; }
        CHECK(cooling && sc.alarms().empty());
        fc.r.coolant_c = 45.6;                                     // 水温过了 45
        sc.step();
        CHECK(!sc.snapshot().ch[0].running && sc.alarms().size() == 1 && sc.alarms()[0].title.find("冷媒温度过高 45.6") != std::string::npos);
    }
    // 釜内读不到：夹套控温不受影响；釜内控温过了宽限就停
    fh.r.tr[0].reset(); fh.r.tr[1].reset();
    s3.start(0, ControlMode::Jacket, 40.0); s3.start(1, ControlMode::Reactor, 40.0);
    for (int i = 0; i < 70; i++) s3.step();          // 35 s > 30 s 宽限
    CHECK(s3.snapshot().ch[0].running && !s3.snapshot().ch[1].running);
    // 夹套超过 200：停
    fh.r.tj[0] = 200.5; s3.step();
    CHECK(!s3.snapshot().ch[0].running);
    // 变温速率上限：1 K/min，实际按 3 K/min 升
    fh.r.tj[0] = 30; fh.r.tr[0] = 30.0; lim = SafetyLimits(); lim.rate_max_k_per_min = 1.0; s3.set_limits(0, lim);
    s3.start(0, ControlMode::Reactor, 60.0);
    for (int i = 0; i < 80 && s3.snapshot().ch[0].running; i++) { fh.r.tr[0] = 30.0 + i * 0.025; s3.step(); }
    CHECK(!s3.snapshot().ch[0].running);
    // 结晶和蒸回流能经整机这一层开起来
    fh.r.tr[1] = 60.0; fh.r.tj[1] = 62;
    s3.start_profile(1, {{45, 30}, {20, 50}});
    for (int i = 0; i < 4; i++) s3.step();
    CHECK(s3.snapshot().ch[1].mode == ControlMode::Crystal && s3.snapshot().ch[1].segment == 0 && s3.snapshot().ch[1].segment_remaining_s > 1790);

    // ── 接了一台连不上的冷水机，不许把整拍拖垮 ──
    // 现场 2026-11-27：把冷水机启用了（口是别人的口），重启以后整个界面卡到点不动。
    // 根子是「写不成就不记下来」——chiller_run_ 只有写成了才更新，于是每一拍都重写、
    // 每一拍都白等一个超时加重试。连着几次不通就该晾着它，不是一拍一次地撞
    {
        Slave tc2, io2;
        FakeSerial s_tc2([&](const std::vector<uint8_t>& q) { return tc2.answer(q); });
        FakeSerial s_io2([&](const std::vector<uint8_t>& q) { return io2.answer(q); });
        ModbusRtu m_tc2(s_tc2, 1), m_io2(s_io2, 1);
        m_tc2.inter_frame_gap_ms = m_io2.inter_frame_gap_ms = 0;
        Rd105 rd2(m_tc2);
        Io8r relay2(m_io2);
        int asked = 0;
        FakeSerial s_ch([&](const std::vector<uint8_t>&) { asked++; return std::vector<uint8_t>{}; });   // 装死：一个字节都不答
        ModbusRtu m_ch(s_ch, 1, 20);
        m_ch.timeout_retries = 0; m_ch.corrupt_retries = 0; m_ch.inter_frame_gap_ms = 0;
        Chiller dead(m_ch);
        RealReactorHardware hw2(rd2, relay2, nullptr, &dead);
        Station s4(hw2, table, cfg);
        s4.start(0, ControlMode::Jacket, -30.0);            // 制冷 → 过一会儿就该叫冷水机转
        for (int i = 0; i < 300; i++) s4.step();
        CHECK(asked > 0);                                   // 确实去找过它（不然这条测试什么都没测）
        CHECK(asked <= 12);                                 // 但不是一拍一次：连着几次不通就晾着
    }

    // ── 报警的稳定 key、「情况没了」、变化流水（核心拿它存盘、记事件）──
    {
        struct Hw : ReactorHardware {
            ReactorReadings r; bool dead = false;
            ReactorReadings read() override { if (dead) throw std::runtime_error("读不到"); return r; }
            void begin_control(int) override {}
            void apply(int, const ChannelCommand&) override {}
            void end_control(int) override {}
            void set_water(bool, bool) override {}
        } h;
        h.r.tj[0] = h.r.tj[1] = 25; h.r.tr[0] = 25.0; h.r.tr[1] = 25.0;
        Station st(h, table, cfg);
        double wall = 1.8e9;
        st.wall_clock = [&] { return wall; };
        SafetyLimits L; L.tr_max = 80; st.set_limits(0, L);
        st.start(0, ControlMode::Reactor, 60.0);
        for (int i = 0; i < 4; i++) st.step();
        h.r.tr[0] = 81.0; st.step();
        auto al = st.alarms();
        CHECK(al.size() == 1 && al[0].key == "ot:1" && al[0].ch == 0 && !al[0].cleared && al[0].raised_wall == 1.8e9 && al[0].active());
        auto chg = st.take_alarm_changes();
        CHECK(chg.size() == 1 && chg[0].op == AlarmOp::Raise && chg[0].alarm.key == "ot:1");
        wall += 10; h.r.tr[0] = 79.8; st.step();              // 回到限值以内但没留够 0.5 K 余量：还不算没了
        CHECK(!st.alarms()[0].cleared && st.take_alarm_changes().empty());
        wall += 10; h.r.tr[0] = 79.0; st.step();
        al = st.alarms();
        CHECK(al[0].cleared && al[0].cleared_wall == 1.8e9 + 20 && al[0].active());   // 情况没了，可还没人确认：还算没了结
        chg = st.take_alarm_changes();
        CHECK(chg.size() == 1 && chg[0].op == AlarmOp::Clear);
        CHECK(st.ack_alarm(-1, "touch") == std::vector<int>{al[0].id});
        CHECK(st.ack_alarm(-1, "touch").empty());                                     // 确认过的不再算一次
        al = st.alarms();
        CHECK(al[0].acked && al[0].ack_by == "touch" && !al[0].active());
        chg = st.take_alarm_changes();
        CHECK(chg.size() == 1 && chg[0].op == AlarmOp::Ack && chg[0].alarm.ack_by == "touch");
        // 夹套低于下限（通道 2）
        st.start(1, ControlMode::Jacket, 20.0);
        for (int i = 0; i < 4; i++) st.step();
        h.r.tj[1] = -41; st.step();
        CHECK(st.alarms()[0].key == "ut:tj:2" && st.alarms()[0].ch == 1);
        h.r.tj[1] = 25;
        // 釜内读不到（通道 1，釜内控温，过了 30 s 宽限）
        st.take_alarm_changes();
        h.r.tr[0].reset();
        st.start(0, ControlMode::Reactor, 30.0);
        for (int i = 0; i < 70; i++) st.step();
        auto newest_of = [](const std::vector<Alarm>& v) { Alarm b; for (auto& a : v) if (a.id > b.id) b = a; return b; };   // alarms() 是没确认的在前，不按新旧
        CHECK(newest_of(st.alarms()).key == "sensor:tr:1");
        h.r.tr[0] = 25.0; st.step();
        bool cleared = false; for (auto& a : st.alarms()) if (a.key == "sensor:tr:1") cleared = a.cleared;
        CHECK(cleared);
        // 温控器整个读不到：在控温时停控并报一条整机的 comm:rd105；读回来了就算没了
        st.start(0, ControlMode::Jacket, 30.0);
        for (int i = 0; i < 4; i++) st.step();
        h.dead = true;
        for (int i = 0; i < st.max_comm_failures + 1; i++) st.step();
        { const Alarm a = newest_of(st.alarms()); CHECK(!st.snapshot().ch[0].running && a.key == "comm:rd105" && a.ch == -1 && !a.cleared); }
        h.dead = false; st.step();
        cleared = false; for (auto& a : st.alarms()) if (a.key == "comm:rd105") cleared = a.cleared;
        CHECK(cleared);
        // 两个通道都闲着时读不到：不报（一开机没接线就弹窗没有意义）
        st.ack_alarm(-1);
        const size_t n_before = st.alarms().size();
        h.dead = true;
        for (int i = 0; i < st.max_comm_failures + 3; i++) st.step();
        CHECK(st.alarms().size() == n_before);
        h.dead = false;
        // 重启：存盘的报警放回来，id 接着往下发；重启前报的那一刻按墙上的钟折算成负的核心时间
        Station st2(h, table, cfg);
        st2.wall_clock = [&] { return wall; };
        Alarm old; old.id = 41; old.key = "ot:1"; old.ch = 0; old.title = "旧的"; old.raised_wall = wall - 100;
        st2.restore_alarms({old}, 42);
        CHECK(st2.alarms().size() == 1 && st2.alarms()[0].id == 41 && st2.alarms()[0].t <= -99.0);
        SafetyLimits L2; L2.tr_max = 20; st2.set_limits(0, L2);
        st2.start(0, ControlMode::Reactor, 30.0);
        for (int i = 0; i < 3; i++) st2.step();
        int newest = 0; for (auto& a : st2.alarms()) newest = std::max(newest, a.id);
        CHECK(newest == 42);
    }

    // ── 跑着跑着某台设备不答话了：要报警；冷水机断了而且正在制冷，就立刻停 ──
    // 现场 2026-11-30：自整定做着，冷水机和几台别的断了，屏上一句话都没有
    {
        struct Hw : ReactorHardware {
            ReactorReadings r;
            std::vector<DeviceHealth> h;
            ReactorReadings read() override { return r; }
            void begin_control(int) override {}
            void apply(int, const ChannelCommand&) override {}
            void end_control(int) override {}
            void set_water(bool, bool) override {}
            std::vector<DeviceHealth> health() const override { return h; }
        } hw;
        hw.r.tj[0] = hw.r.tj[1] = 25; hw.r.tr[0] = 25.0; hw.r.tr[1] = 25.0;
        hw.h = {{"chiller", true, ""}, {"stir1", true, ""}};
        Station st(hw, table, cfg);
        auto newest = [](const std::vector<Alarm>& v) { Alarm b; for (auto& a : v) if (a.id > b.id) b = a; return b; };
        auto cleared_of = [&](const char* key) { bool c = false; for (auto& a : st.alarms()) if (a.key == key) c = a.cleared; return c; };

        // 两个通道都闲着：只记状态，不报警（一开机对着一台没上电的设备弹窗没有意义）
        hw.h[0].ok = false; hw.h[0].why = "超时";
        st.step();
        CHECK(st.alarms().empty());
        { bool down = false; for (auto& x : st.health()) if (x.key == "chiller") down = !x.ok; CHECK(down); }
        hw.h[0].ok = true; st.step();

        // 加热中（加热棒升温用不着冷却水）：冷水机断了报警，但不停控
        st.start(0, ControlMode::Jacket, 60.0);
        for (int i = 0; i < 6; i++) st.step();
        CHECK(st.snapshot().ch[0].running && st.alarms().empty());
        hw.h[0].ok = false; st.step();
        { const Alarm a = newest(st.alarms()); CHECK(a.key == "comm:chiller" && a.ch == -1 && a.title == "冷水机通讯中断"); }
        CHECK(st.snapshot().ch[0].running && st.alarms().size() == 1);
        st.step();
        CHECK(st.alarms().size() == 1);                     // 还挂着的那条不会每拍再报一遍
        hw.h[0].ok = true; st.step();
        CHECK(cleared_of("comm:chiller"));                  // 又答话了：情况没了
        st.ack_alarm(-1);

        // 搅拌断了：报警，控温继续
        hw.h[1].ok = false; hw.h[1].why = "超时"; st.step();
        { const Alarm a = newest(st.alarms()); CHECK(a.key == "comm:stir1" && a.title == "工位 A 搅拌器通讯中断" && a.action == "只是报警，控温继续"); }
        CHECK(st.snapshot().ch[0].running);
        hw.h[1].ok = true; st.step(); st.ack_alarm(-1);

        // 正用 TEC 制冷时冷水机断了：立刻停这一路（水温也读不到了，「冷媒过热」那条等不到）
        st.stop(0); st.step();
        st.start(0, ControlMode::Jacket, -30.0);
        bool cooling = false;
        for (int i = 0; i < 200 && !cooling; i++) { st.step(); const auto c0 = st.snapshot().ch[0]; cooling = c0.side == HeatSide::Tec && c0.output_on && c0.duty > 0; }
        CHECK(cooling);
        hw.h[0].ok = false; st.step();
        CHECK(!st.snapshot().ch[0].running);
        // 这一下报的是 chiller:N，不是那条泛的 comm:chiller——弹出来的框要说清「已停止制冷」，
        // 而且不能因为 comm:chiller 早就报过、被确认过了就不弹
        { const Alarm a = newest(st.alarms()); CHECK(a.key == "chiller:1" && a.ch == 0 && a.title == "冷水机通讯中断，已停止制冷"); }
        { int n = 0; for (auto& a : st.alarms()) if (!a.cleared) n++; CHECK(n == 1); }      // 一件事只弹一个框
        hw.h[0].ok = true; st.step();
        { bool c = false; for (auto& a : st.alarms()) if (a.key == "chiller:1") c = a.cleared; CHECK(c); }

        // 冷水机早就断了、人也确认过了，这时候再开一炉降温：照样要停、照样要弹框
        st.ack_alarm(-1);
        hw.h[0].ok = false; st.step();                       // 两个通道都闲着：只报那条泛的
        st.start(0, ControlMode::Jacket, -30.0);
        for (int i = 0; i < 200 && st.snapshot().ch[0].running; i++) st.step();
        CHECK(!st.snapshot().ch[0].running);
        CHECK(newest(st.alarms()).key == "chiller:1");
    }

    // ── 读设备慢的时候，下命令和取状态不能被拖住 ──
    // 现场 2026-11-30：自整定中几台设备断了，一拍要等一两秒的超时，点「结束」结束不了——
    // 触摸屏对本机的问答只等 800 ms，等不到就当核心掉线了
    {
        struct SlowHw : ReactorHardware {
            ReactorReadings r;
            std::mutex m;
            std::condition_variable cv;
            bool hold = false, in_read = false;
            ReactorReadings read() override {
                std::unique_lock<std::mutex> g(m);
                in_read = true;
                cv.notify_all();
                cv.wait(g, [&] { return !hold; });
                return r;
            }
            void begin_control(int) override {}
            void apply(int, const ChannelCommand&) override {}
            void end_control(int) override {}
            void set_water(bool, bool) override {}
        } sh;
        sh.r.tj[0] = sh.r.tj[1] = 25; sh.r.tr[0] = 25.0; sh.r.tr[1] = 25.0;
        Station st(sh, table, cfg);
        st.start(0, ControlMode::Jacket, 40.0);
        st.step();
        { std::lock_guard<std::mutex> g(sh.m); sh.hold = true; sh.in_read = false; }
        std::thread th([&] { st.step(); });
        { std::unique_lock<std::mutex> g(sh.m); sh.cv.wait(g, [&] { return sh.in_read; }); }   // 节拍线程这会儿卡在读设备里
        const auto t0 = std::chrono::steady_clock::now();
        st.stop(0);
        const StationSnapshot sn2 = st.snapshot();
        const double waited = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
        CHECK(waited < 0.2);                         // 立刻就回来了，没等那一拍读完
        CHECK(sn2.t >= 0);
        { std::lock_guard<std::mutex> g(sh.m); sh.hold = false; }
        sh.cv.notify_all();
        th.join();
        CHECK(!st.snapshot().ch[0].running);         // 那条「停」也真生效了
    }

    // 停控的时候冷水机要是还转着：先停冷水机，水阀等它停稳（30 s）再关。
    // 停了以后控制器不再走节拍，这一条得由整机这一层守着——点「停止控温」、联锁停机都走这里
    {
        struct WaterHw : ReactorHardware {
            ReactorReadings r;
            bool valve = false, chiller = false;
            ReactorReadings read() override { return r; }
            void begin_control(int) override {}
            void apply(int, const ChannelCommand&) override {}
            void end_control(int) override {}
            void set_water(bool v, bool c) override { valve = v; chiller = c; }
        } wh;
        wh.r.tj[0] = wh.r.tj[1] = 25; wh.r.tr[0] = 25.0; wh.r.tr[1] = 25.0;
        Station st(wh, table, cfg);
        const auto close_after = [&] {               // 从停冷水机算起，过了多少秒水阀才关
            int n = 0;
            while (wh.valve && n < 200) { st.step(); CHECK(!wh.chiller); n++; }
            return n * 0.5;
        };
        st.start(0, ControlMode::Jacket, -10.0);
        for (int i = 0; i < 40; i++) st.step();
        CHECK(wh.valve && wh.chiller);
        st.stop(0);
        st.step();
        CHECK(wh.valve && !wh.chiller);              // 冷水机停了，水阀还开着
        CHECK(st.snapshot().valve_open);             // 屏上看到的也是还开着
        const double s1 = close_after();
        CHECK(s1 >= 30.0 && s1 <= 31.0);

        // 等关阀的这段时间里另一个工位又要制冷：接着用，不会被这边关掉
        st.start(0, ControlMode::Jacket, -10.0);
        for (int i = 0; i < 40; i++) st.step();
        st.stop(0);
        for (int i = 0; i < 10; i++) st.step();
        st.start(1, ControlMode::Jacket, -10.0);
        for (int i = 0; i < 100; i++) { st.step(); CHECK(wh.valve); }
        CHECK(wh.chiller);
        st.stop(1);
        st.step();
        const double s2 = close_after();
        CHECK(s2 >= 30.0 && s2 <= 31.0);

        // 两个工位的停稳时间设得不一样：水路是共用的，按长的那个来
        ChannelConfig slow = cfg; slow.sw.chiller_stop_delay_s = 45.0;
        st.set_channel_config(1, slow);
        st.start(0, ControlMode::Jacket, -10.0);
        for (int i = 0; i < 40; i++) st.step();
        st.stop(0);
        st.step();
        const double s3 = close_after();
        CHECK(s3 >= 45.0 && s3 <= 46.0);
    }

    // ── 正在制冷时又「开始」一次（序列从低温步走到下一个温度步就是这样）、开始完马上停、探头断线 ──
    // 真的硬件绑定层 + 三台假从站。盯着看：两只继电器从不同时合着；关输出到动继电器至少 1 s；
    // 停了就真的没有输出；TEC 在出力时冷水机必须在转、水阀必须开着；水阀在冷水机停了 30 s 以后才关
    {
        struct Rig {
            Slave tc, io, ch;
            bool mute_tc = false, mute_io = false, mute_ch = false, lost_or_mute_ch = false;      // 最后一个：冷水机掉过线，停得晚几秒
            bool lost_io = false, lost_ch = false, deaf_tc = false;     // 照做了但应答丢了；温控器读得到、写不进
            bool chiller_on = false;
            int stops = 0, k = 0, off_k = -100, stop_k = -100;
            FakeSerial s1, s2, s3; ModbusRtu m1, m2, m3; Rd105 rd; Io8r relay; Chiller chiller;
            RealReactorHardware hw;
            Station st;
            Rig(const GainTable& t, const ChannelConfig& c)
                : s1([this](const std::vector<uint8_t>& q) { return mute_tc || (deaf_tc && q[1] == 0x10) ? std::vector<uint8_t>{} : on_tc(q); }),
                  s2([this](const std::vector<uint8_t>& q) { if (mute_io) return std::vector<uint8_t>{}; auto r = on_io(q); return lost_io ? std::vector<uint8_t>{} : r; }),
                  s3([this](const std::vector<uint8_t>& q) { if (mute_ch) return std::vector<uint8_t>{}; auto r = on_ch(q); return lost_ch ? std::vector<uint8_t>{} : r; }),
                  m1(s1, 1, 5), m2(s2, 1, 5), m3(s3, 1, 5), rd(m1), relay(m2), chiller(m3), hw(rd, relay, nullptr, &chiller), st(hw, t, c) {
                for (ModbusRtu* m : {&m1, &m2, &m3}) { m->inter_frame_gap_ms = 0; m->timeout_retries = 0; }
                tj(25.0);
            }
            void raw(long long v) { for (int b : {0x1002, 0x2002}) { const auto e = rd105::encode_regs(rd105::RegType::I32, v); for (size_t i = 0; i < e.size(); i++) tc.regs[b + int(i)] = e[i]; } }
            void tj(double v) { raw(std::llround(v * 1e5)); }
            void tj_lost() { raw(rd105::kSensorNotConnectedRaw); }
            bool enabled() { return tc.regs[0x1100] != 0; }
            double duty() { std::vector<uint16_t> r; for (int i = 0; i < 4; i++) r.push_back(tc.regs[0x1103 + i]); return rd105::decode_regs(rd105::RegType::I64, r) / 20000.0; }
            std::vector<uint8_t> on_tc(const std::vector<uint8_t>& q) {
                const bool was = enabled(); auto r = tc.answer(q);
                if (was && !enabled()) off_k = k;
                return r;
            }
            std::vector<uint8_t> on_io(const std::vector<uint8_t>& q) {
                const bool h = io.coils[0], c = io.coils[7], v = io.coils[4]; auto r = io.answer(q);
                if ((!h && io.coils[0]) || (!c && io.coils[7])) CHECK(!enabled() && k - off_k >= 2);     // 合继电器：输出关着，而且关了至少 1 s
                if (v && !io.coils[4]) CHECK(!chiller_on && k - stop_k >= 50 + (lost_or_mute_ch ? 0 : 10));                            // 关阀：冷水机停了至少 30 s
                return r;
            }
            std::vector<uint8_t> on_ch(const std::vector<uint8_t>& q) {
                const int a = q[2] << 8 | q[3];
                if ((q[1] == 0x05 && a == 0x200) || (q[1] == 0x06 && a == 0x200 && q[5] == 0x72)) chiller_on = true;
                if ((q[1] == 0x05 && a == 0x201) || (q[1] == 0x06 && a == 0x200 && q[5] == 0x70)) { if (chiller_on) { stops++; stop_k = k; } chiller_on = false; }
                return ch.answer(q);
            }
            void step(int n = 1) {
                for (int i = 0; i < n; i++, k++) {
                    st.step();
                    CHECK(!io.violated);
                    if (io.coils[7] && enabled() && duty() > 0) CHECK(io.coils[4] && chiller_on);          // TEC 出力就得有水
                }
            }
            bool all_off() { return !io.coils[0] && !io.coils[7] && !enabled() && duty() == 0.0; }
            void cool() { st.start(0, ControlMode::Jacket, -30.0); step(40); CHECK(io.coils[7] && enabled() && duty() > 50); }
        };
        { Rig r(table, cfg); r.cool();                                  // 制冷 → 升温
          r.st.start(0, ControlMode::Jacket, 50.0); r.step(20);
          CHECK(r.io.coils[0] && !r.io.coils[7] && r.enabled() && r.duty() < 0);
          r.step(60); CHECK(!r.io.coils[4]); }
        { Rig r(table, cfg); r.cool();                                  // 制冷 → 更冷
          r.st.start(0, ControlMode::Jacket, -35.0); r.step(40);
          CHECK(!r.io.coils[0] && r.io.coils[7] && r.duty() > 50); }
        { Rig r(table, cfg); r.st.start(0, ControlMode::Jacket, 50.0); r.step(10);      // 停了马上又开始
          r.st.stop(0); r.step(); CHECK(r.all_off());
          r.st.start(0, ControlMode::Jacket, 50.0); r.step(6); CHECK(r.io.coils[0] && r.duty() < 0); }
        { Rig r(table, cfg); r.cool();                                  // 又开始一次，一拍都没走就停
          r.st.start(0, ControlMode::Jacket, -20.0); r.st.stop(0); r.step(2);
          CHECK(!r.st.snapshot().ch[0].running); CHECK(r.all_off());
          r.step(70); CHECK(r.all_off() && !r.io.coils[4]); }
        { Rig r(table, cfg); r.cool();                                  // 又开始一次，头一拍就碰上联锁
          r.st.start(0, ControlMode::Jacket, -20.0); r.tj(-60.0); r.step(2);
          CHECK(!r.st.snapshot().ch[0].running && r.st.alarms().size() == 1); CHECK(r.all_off()); }
        { Rig r(table, cfg); r.cool();                                  // 又开始一次的时候温控器不答话：停控了但关不掉输出，水就不能停
          r.st.start(0, ControlMode::Jacket, -20.0); r.mute_tc = true; r.step(100);
          CHECK(!r.st.snapshot().ch[0].running); CHECK(r.io.coils[4] && r.chiller_on);
          r.mute_tc = false; r.step(2); CHECK(r.all_off() && !r.chiller_on);
          r.step(70); CHECK(!r.io.coils[4]); }
        { Rig r(table, cfg); r.cool();                                  // 夹套探头断了：3 s 后停控、报警；接回去报警自己了结
          r.tj_lost(); r.step(5); CHECK(r.st.snapshot().ch[0].running && r.st.alarms().empty() && r.stops == 0);
          r.step(1); CHECK(!r.st.snapshot().ch[0].running && r.all_off());
          const auto al = r.st.alarms();
          CHECK(al.size() == 1 && al[0].key == "sensor:tj:1" && al[0].stopped && !al[0].cleared && al[0].title == "夹套温度连续 3.0 s 读不到");
          r.step(70); CHECK(!r.io.coils[4] && r.st.alarms().size() == 1);
          r.tj(25.0); r.step(); CHECK(r.st.alarms()[0].cleared); }
        { Rig r(table, cfg); r.cool();                                  // 偶尔漏一拍读数：什么都不该动，冷水机不停
          for (int i = 0; i < 5; i++) { r.mute_tc = true; r.step(); r.mute_tc = false; r.step(9); r.tj_lost(); r.step(); r.tj(25.0); r.step(9); }
          CHECK(r.stops == 0 && r.st.snapshot().ch[0].running && r.st.alarms().empty()); }
        { Rig r(table, cfg); r.cool();                                  // 扳继电器那一下继电器模块没答话：恢复以后照样不会两只都合着
          r.st.start(0, ControlMode::Jacket, 50.0); r.step(2); r.mute_io = true; r.step(3); r.mute_io = false; r.step(10);
          CHECK(r.io.coils[0] && !r.io.coils[7]); }
        // ── 命令送到了、应答丢了：记着的和实际的不一样，也不能就此不发了 ──
        { Rig r(table, cfg); r.st.start(0, ControlMode::Jacket, 50.0); r.step(10);      // 停控时断继电器的应答丢了，马上又加热：继电器要重新合上
          r.st.stop(0); r.lost_io = true; r.step(); r.lost_io = false;
          r.st.start(0, ControlMode::Jacket, 50.0); r.step(10);
          CHECK(r.io.coils[0] && r.enabled() && r.duty() < 0); }
        { Rig r(table, cfg); r.cool();                                  // 关水阀的应答丢了，马上又制冷：阀要重新打开
          r.st.stop(0); r.step(60); CHECK(r.io.coils[4]);
          r.lost_io = true; for (int i = 0; i < 4 && r.io.coils[4]; i++) r.step(); r.lost_io = false; CHECK(!r.io.coils[4]);
          r.st.start(0, ControlMode::Jacket, -30.0); r.step(40);
          CHECK(r.io.coils[4] && r.chiller_on && r.duty() > 50); }
        { Rig r(table, cfg); r.step(70);                                // 开冷水机的应答丢了，马上停：停冷水机那一句照样要发
          r.st.start(0, ControlMode::Jacket, -30.0); r.lost_ch = true; for (int i = 0; i < 40 && !r.chiller_on; i++) r.step(); CHECK(r.chiller_on);
          r.lost_ch = false; r.st.stop(0); r.step(80);
          CHECK(!r.chiller_on && !r.io.coils[4]); }
        { Rig r(table, cfg); r.cool();                                  // 停冷水机的应答丢了，马上又制冷：冷水机要重新开
          r.st.stop(0); r.lost_ch = true; for (int i = 0; i < 4 && r.chiller_on; i++) r.step(); r.lost_ch = false; CHECK(!r.chiller_on);
          r.st.start(0, ControlMode::Jacket, -30.0); r.step(40); CHECK(r.chiller_on && r.duty() > 50); }
        { Rig r(table, cfg); r.cool();                                  // 停的时候冷水机正好掉线 3 s：恢复了马上停掉，不能拖到和关阀撞在一起
          r.st.stop(0); r.mute_ch = r.lost_or_mute_ch = true; r.step(6); r.mute_ch = false; r.step(6); CHECK(!r.chiller_on && r.io.coils[4]);
          for (int i = 0; i < 70; i++) { r.st.step(); r.k++; if (!r.io.coils[4]) break; } CHECK(!r.io.coils[4] && r.k - r.stop_k >= 50); }
        { Rig r(table, cfg); r.st.start(0, ControlMode::Jacket, -30.0); r.mute_io = true; r.step(9); r.mute_io = false;       // 继电器模块晚了 4.5 s 才答话：从阀真打开算起，照样通够 5 s 水
          int open_k = -1; for (int i = 0; i < 60; i++) { r.step(); if (open_k < 0 && r.io.coils[4]) open_k = r.k; if (r.io.coils[7] && r.enabled() && r.duty() > 0) { CHECK(r.k - open_k >= 11); break; } }
          CHECK(open_k >= 0 && r.duty() > 0); r.step(20); CHECK(r.duty() > 50); }
        { Rig r(table, cfg); r.cool();                                  // 换到加热时关输出写不进去：TEC 还在出力，水要一直留着
          r.deaf_tc = true; r.st.set_setpoint(0, 60.0); r.step(100);
          CHECK(r.enabled() && r.io.coils[7] && r.io.coils[4] && r.chiller_on);
          r.deaf_tc = false; r.step(20); CHECK(r.io.coils[0] && !r.io.coils[7]); }
        for (int n = 0; n < 30; n++) {                                  // 冷热切换当中关输出那一句有一拍没写成：1 s 从真关掉算起（on_io 里盯着）
            { Rig r(table, cfg); r.st.start(0, ControlMode::Jacket, 50.0); r.step(10); r.st.set_setpoint(0, -30.0); r.step(n); r.deaf_tc = true; r.step(); r.deaf_tc = false; r.step(60); CHECK(r.io.coils[7] && r.duty() > 0); }
            { Rig r(table, cfg); r.cool(); r.st.set_setpoint(0, 50.0); r.step(n); r.deaf_tc = true; r.step(); r.deaf_tc = false; r.step(40); CHECK(r.io.coils[0] && r.duty() < 0); }
        }
        { Rig r(table, cfg); r.mute_tc = true; r.step(10);              // 温控器早就不答话了又点开始：3 s 内停掉、报警，等它回来不许自己热起来
          r.st.start(0, ControlMode::Jacket, 50.0); r.step(7);
          CHECK(!r.st.snapshot().ch[0].running && r.st.alarms().size() == 1 && r.st.alarms()[0].key == "comm:rd105");
          r.mute_tc = false; r.step(20); CHECK(r.all_off()); }
        { Rig r(table, cfg); r.cool();                                  // 程序被杀掉，新起来的关不掉输出：上一次的水原样留着，关掉以后才停
          RealReactorHardware hw2(r.rd, r.relay, nullptr, &r.chiller);
          Station again(hw2, table, cfg);
          r.deaf_tc = true; for (int i = 0; i < 90; i++) { again.step(); r.k++; }
          CHECK(r.enabled() && r.io.coils[4] && r.chiller_on);
          r.deaf_tc = false; again.step(); r.k++; CHECK(r.all_off() && !r.chiller_on && again.water_settling());
          for (int i = 0; i < 70; i++) { again.step(); r.k++; }
          CHECK(!r.io.coils[4] && !again.water_settling()); }
        { Rig r(table, cfg); r.cool();                                  // 程序被杀掉，新起来的头 3 s 冷水机正好掉线：恢复了马上停掉，水阀从那时候算起再等 30 s
          RealReactorHardware hw2(r.rd, r.relay, nullptr, &r.chiller);
          Station again(hw2, table, cfg);
          r.mute_ch = true; for (int i = 0; i < 6; i++) { again.step(); r.k++; }
          r.mute_ch = false; for (int i = 0; i < 6; i++) { again.step(); r.k++; } CHECK(!r.chiller_on && r.io.coils[4]);
          for (int i = 0; i < 80; i++) { again.step(); r.k++; } CHECK(!r.io.coils[4]); }
        { Rig r(table, cfg); r.step(2); CHECK(!r.hw.water_settling()); }        // 水阀本来就关着：不用等那 30 s
        { Rig r(table, cfg); r.cool();                                  // 程序被杀掉，设备还开着；新起来的头一拍就把两路都关掉，水阀等冷水机停稳
          RealReactorHardware hw2(r.rd, r.relay, nullptr, &r.chiller);
          Station again(hw2, table, cfg);
          again.step(); r.k++;
          CHECK(r.all_off() && !r.chiller_on && r.io.coils[4]);
          for (int i = 0; i < 70; i++) { again.step(); r.k++; }
          CHECK(!r.io.coils[4]); CHECK(!r.io.violated); }
    }

    std::printf(fails ? "\n%d 项失败\n" : "整机节拍与硬件绑定：全部通过\n", fails);
    return fails ? 1 : 0;
}
