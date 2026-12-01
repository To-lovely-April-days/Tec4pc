// 任务序列引擎的测试：用一个假通道走一遍八种步骤里的六种，核对每一步发出的动作和什么时候进下一步。
#include "../core/sequence/sequence.hpp"
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>
using namespace tec;
static int fails = 0;
#define CHECK(c) do { if (!(c)) { std::printf("失败 %s:%d  %s\n", __FILE__, __LINE__, #c); fails++; } } while (0)

struct FakeOps : ChannelOps {
    std::string log; double pv = 20; bool running = false, ramp = true, prof = false, dosing = false; double dosed = 0, stir = 0;
    void start_temp(ControlMode m, const Target& t) override { running = true; log += (m == ControlMode::Reactor ? "Tr" : "Tj") + std::to_string(int(t.value)) + ";"; }
    void start_reflux(double d) override { running = true; log += "reflux" + std::to_string(int(d)) + ";"; }
    void start_profile(const std::vector<ProfileSegment>& s) override { running = true; log += "profile" + std::to_string(s.size()) + ";"; }
    void stop_temp() override { running = false; log += "stop;"; }
    bool temp_running() const override { return running; }
    double temp_pv(ControlMode) const override { return pv; }
    bool ramp_done() const override { return ramp; }
    bool profile_done() const override { return prof; }
    void set_stir(double r) override { stir = r; log += "stir" + std::to_string(int(r)) + ";"; }
    std::vector<double> asked;      // 每次下给泵的量，验「暂停两次不会多加」
    void start_dose(const DoseParams& d) override { dosing = true; dosed = 0; asked.push_back(d.volume_ml); log += "dose" + std::to_string(d.pump) + ";"; }
    bool dose_done() const override { return dosed >= 1.0; }
    double dose_progress() const override { return dosed; }
    void stop_dose() override { dosing = false; log += "dosestop;"; }
};

int main() {
    FakeOps o;
    SequenceRunner q(o);
    std::vector<Step> steps(6);
    steps[0].kind = StepKind::Reactor; steps[0].target.value = 65; steps[0].stir_rpm = 300;
    steps[1].kind = StepKind::Wait; steps[1].minutes = 1;
    steps[2].kind = StepKind::Stir; steps[2].stir_rpm = 450;
    steps[3].kind = StepKind::Dose; steps[3].dose.pump = 2;
    steps[4].kind = StepKind::Pause; steps[4].message = "请加入晶种";
    steps[5].kind = StepKind::Crystal; steps[5].profile = {{45, 30}, {20, 50}};
    CHECK(q.load(steps));
    { std::vector<Step> seven(7); SequenceRunner q2(o); CHECK(!q2.load(seven)); }     // 最多 6 步
    double t = 0;
    CHECK(q.start(t));
    CHECK(o.log == "stir300;Tr65;" && q.status().state == SeqState::Running && q.status().index == 0);
    CHECK(!q.load(steps));                                                            // 已开始的序列不可增改
    // 还没到温：不进下一步；进度按离目标多远算
    t += 0.5; q.tick(t);                                                              // 第一拍：记下起点 20 ℃
    o.pv = 42.5; for (int i = 0; i < 20; i++) { t += 0.5; q.tick(t); }
    CHECK(q.status().index == 0 && std::fabs(q.status().step_progress - 0.5) < 0.01);
    // 到了容差内但没待够 30 s：不算
    o.pv = 64.8; for (int i = 0; i < 40; i++) { t += 0.5; q.tick(t); }
    CHECK(q.status().index == 0);
    // 中途又掉出去一下：重新计时
    o.pv = 64.0; t += 0.5; q.tick(t);
    o.pv = 64.9; for (int i = 0; i < 59; i++) { t += 0.5; q.tick(t); }
    CHECK(q.status().index == 0);
    for (int i = 0; i < 3; i++) { t += 0.5; q.tick(t); }
    CHECK(q.status().index == 1);                                                     // 进「等待」
    // 等待 1 min
    for (int i = 0; i < 118; i++) { t += 0.5; q.tick(t); }
    CHECK(q.status().index == 1 && q.status().step_progress > 0.9);
    for (int i = 0; i < 4; i++) { t += 0.5; q.tick(t); }
    // 搅拌步下发了就过，直接到了加料
    CHECK(q.status().index == 3 && o.stir == 450 && o.log.find("dose2;") != std::string::npos);
    o.dosed = 0.4; t += 0.5; q.tick(t); CHECK(q.status().index == 3 && std::fabs(q.status().step_progress - 0.4) < 1e-9);
    o.dosed = 1.0; t += 0.5; q.tick(t);
    // 暂停确认：停在这等人
    CHECK(q.status().index == 4 && q.status().state == SeqState::WaitingConfirm && q.status().note == "请加入晶种");
    for (int i = 0; i < 10; i++) { t += 0.5; q.tick(t); }
    CHECK(q.status().index == 4);
    q.confirm(); t += 0.5; q.tick(t);
    CHECK(q.status().index == 5 && q.status().state == SeqState::Running && o.log.find("profile2;") != std::string::npos);
    // 结晶：曲线走完才算
    for (int i = 0; i < 10; i++) { t += 0.5; q.tick(t); }
    CHECK(q.status().index == 5);
    o.prof = true; t += 0.5; q.tick(t);
    CHECK(q.status().state == SeqState::Done && o.running);                           // 做完了温度保持着，不自己停
    q.end(t);
    CHECK(q.status().state == SeqState::Aborted && !o.running);

    // 控温步中途被安全联锁停掉：序列中断，不往下走
    FakeOps o2; SequenceRunner q3(o2);
    std::vector<Step> two(2); two[0].kind = StepKind::Jacket; two[0].target.value = 50; two[1].kind = StepKind::Wait; two[1].minutes = 5;
    q3.load(two); q3.start(0);
    for (int i = 1; i <= 10; i++) q3.tick(i * 0.5);
    o2.running = false; q3.tick(6.0);
    CHECK(q3.status().state == SeqState::Faulted && q3.status().index == 0);

    // 按速率到达：斜坡没走完，哪怕温度碰巧在容差内也不算到
    FakeOps o3; SequenceRunner q4(o3);
    std::vector<Step> one(2); one[0].kind = StepKind::Reactor; one[0].target.value = 20; one[0].target.arrive = Arrive::Rate; one[1].kind = StepKind::Wait;
    o3.pv = 20.1; o3.ramp = false; q4.load(one); q4.start(0);
    for (int i = 1; i <= 100; i++) q4.tick(i * 0.5);
    CHECK(q4.status().index == 0);
    o3.ramp = true; for (int i = 101; i <= 170; i++) q4.tick(i * 0.5);
    CHECK(q4.status().index == 1);

    // ── 暂停 / 继续（用户 2026-11-29 要的「必须」）──
    // 语义是「连控温一起停」：暂停等于按了一次停止，但序列记着走到哪一步、走了多久；
    // 继续时这一步没做完的那部分接着做，暂停的那段时间不计进用时
    {
        FakeOps o5; SequenceRunner q5(o5);
        std::vector<Step> st2(2);
        st2[0].kind = StepKind::Wait; st2[0].minutes = 10;            // 600 s
        st2[1].kind = StepKind::Stir; st2[1].stir_rpm = 100;
        q5.load(st2); q5.start(0);
        for (int i = 1; i <= 200; i++) q5.tick(i * 0.5);              // 走掉 100 s
        CHECK(std::fabs(q5.status().step_elapsed_s - 100.0) < 1.0);

        CHECK(q5.pause(100.0));
        CHECK(!q5.pause(100.0));                                      // 已经停着了，再按一次不算数
        CHECK(q5.status().state == SeqState::Paused);
        CHECK(o5.log.find("dosestop;stop;") != std::string::npos);    // 停的时候加料和控温都停了
        for (int i = 1; i <= 600; i++) q5.tick(100.0 + i * 0.5);      // 暂停里空转 300 s
        CHECK(std::fabs(q5.status().step_elapsed_s - 100.0) < 1.0);   // 这 300 s 一秒都不算
        CHECK(q5.status().index == 0);

        CHECK(q5.resume(400.0));
        CHECK(!q5.resume(400.0));
        CHECK(q5.status().state == SeqState::Running);
        for (int i = 1; i <= 1200; i++) q5.tick(400.0 + i * 0.5);     // 再走 600 s：这一步总共 700 s > 600 s，该进下一步了
        CHECK(q5.status().index == 1);
    }
    // 结晶步暂停再继续：只把没走完的段下下去（第一段本来就从当时的釜温走起，接得上）
    {
        FakeOps o6; SequenceRunner q6(o6);
        std::vector<Step> st3(1);
        st3[0].kind = StepKind::Crystal; st3[0].profile = {{45, 10}, {30, 10}, {20, 10}};   // 三段，各 10 min
        q6.load(st3); q6.start(0);
        CHECK(o6.log.find("profile3;") != std::string::npos);
        for (int i = 1; i <= 2400; i++) q6.tick(i * 0.5);             // 走掉 1200 s = 头两段
        o6.log.clear();
        CHECK(q6.pause(1200.0));
        CHECK(q6.resume(1300.0));
        CHECK(o6.log.find("profile1;") != std::string::npos);         // 只剩最后一段
    }
    // 加料步暂停再继续：只加没加完的那些毫升
    {
        FakeOps o7; SequenceRunner q7(o7);
        std::vector<Step> st4(1);
        st4[0].kind = StepKind::Dose; st4[0].dose.pump = 1; st4[0].dose.volume_ml = 20; st4[0].dose.mode = DoseMode::Rate;
        q7.load(st4); q7.start(0);
        o7.dosed = 0.25; q7.tick(1.0);                                 // 加了四分之一
        CHECK(q7.pause(1.0) && q7.resume(2.0));
        CHECK(q7.status().state == SeqState::Running);
    }

    // 同一个加料步暂停两次：加进去的总量不能超过要加的量
    // （用户 2026-11-29 在真泵上跑出来 20 mL 加成了 35 mL：泵的进度每下一次命令就从 0 重数，
    //   第二次暂停时「还剩六成」说的是上一次那 12 mL 的六成，不是原来 20 mL 的）
    {
        FakeOps o8; SequenceRunner q8(o8);
        std::vector<Step> st5(1);
        st5[0].kind = StepKind::Dose; st5[0].dose.pump = 1; st5[0].dose.volume_ml = 20; st5[0].dose.mode = DoseMode::Rate;
        q8.load(st5); q8.start(0);
        CHECK(o8.asked.size() == 1 && std::fabs(o8.asked[0] - 20) < 1e-6);
        o8.dosed = 0.4; q8.tick(1.0);                                  // 这一次做了四成 = 8 mL
        CHECK(q8.pause(1.0) && q8.resume(6.0));
        CHECK(o8.asked.size() == 2 && std::fabs(o8.asked[1] - 12) < 1e-6);
        o8.dosed = 0.5; q8.tick(7.0);                                  // 这 12 mL 做了一半 = 6 mL，总共 14
        CHECK(std::fabs(q8.status().step_progress - 0.7) < 1e-6);      // 进度按总量算，不会往回跳
        CHECK(q8.pause(7.0) && q8.resume(12.0));
        CHECK(o8.asked.size() == 3 && std::fabs(o8.asked[2] - 6) < 1e-6);   // 改之前这里下的是 10
        double total = 0;
        for (size_t i = 0; i + 1 < o8.asked.size(); i++) total += o8.asked[i] * (i == 0 ? 0.4 : 0.5);
        CHECK(std::fabs(total + o8.asked.back() - 20) < 1e-6);         // 已加 + 这次要加 = 20，一滴不多
        // 已经加够了再暂停继续：不许再下一次命令，这一步直接算做完
        o8.dosed = 1.0;                                                // 剩下那 6 mL 也加完了（还没来得及 tick）
        CHECK(q8.pause(13.0) && q8.resume(18.0));
        CHECK(o8.asked.size() == 3);
        q8.tick(19.0);
        CHECK(q8.status().state == SeqState::Done);
    }
    // 等待步暂停后继续：前一步的控温要接回来。
    // 不接回来的话，釜没在控温而序列状态还写着「运行中」，下一步就把料泵进一个没控温的釜里（用户 2026-11-29 报的）
    {
        FakeOps o9; SequenceRunner q9(o9);
        std::vector<Step> st6(2);
        st6[0].kind = StepKind::Reactor; st6[0].target.value = 50; st6[0].target.arrive = Arrive::Duration; st6[0].target.duration_min = 5;
        st6[1].kind = StepKind::Wait; st6[1].minutes = 10;
        q9.load(st6); double tt = 0; q9.start(tt);
        o9.pv = 50;
        for (int i = 0; i < 70; i++) { tt += 0.5; q9.tick(tt); }        // 到温并稳住 30 s
        CHECK(q9.status().index == 1);                                  // 进「等待」
        CHECK(q9.pause(tt) && !o9.running);                             // 暂停把控温也停了（当面定的语义）
        o9.log.clear();
        tt += 10; CHECK(q9.resume(tt));
        CHECK(o9.running);                                              // 改之前这里是红的：等待步不下控温，谁也没把它开回来
        CHECK(o9.log.find("Tr50;") != std::string::npos);               // 接回来的是上一个温度步的目标
        tt += 0.5; q9.tick(tt);
        CHECK(q9.status().state == SeqState::Running);
        // 等待步里控温被安全联锁停了：序列也得停下，不能装作没事往下走
        o9.running = false;
        for (int i = 0; i < 10; i++) { tt += 0.5; q9.tick(tt); }
        CHECK(q9.status().state == SeqState::Faulted);
    }
    // 暂停中不许「从头再开」：那会把前面几步重做一遍，加料步就是再加一遍料
    {
        FakeOps oa; SequenceRunner qa(oa);
        std::vector<Step> st7(1);
        st7[0].kind = StepKind::Wait; st7[0].minutes = 10;
        qa.load(st7); qa.start(0);
        CHECK(qa.pause(1.0));
        CHECK(!qa.start(2.0));                                          // 改之前这里会从第 1 步重来
        CHECK(qa.status().state == SeqState::Paused);
    }
    // 暂停着改序列（用户 2026-12-01）：只许动还没开始的步；做完的和正在做的这一步不许动；跑着的时候照旧不许
    {
        FakeOps ob; SequenceRunner qb(ob);
        std::vector<Step> s4(4);
        s4[0].kind = StepKind::Wait; s4[0].minutes = 1;
        s4[1].kind = StepKind::Dose; s4[1].dose.pump = 1; s4[1].dose.volume_ml = 20;
        s4[2].kind = StepKind::Wait; s4[2].minutes = 10;
        s4[3].kind = StepKind::Stir; s4[3].stir_rpm = 200;
        CHECK(qb.load(s4) && qb.start(0));
        double tb = 0;
        for (int i = 0; i < 122; i++) { tb += 0.5; qb.tick(tb); }       // 等待 1 min 走完，进加料步
        CHECK(qb.status().index == 1 && ob.asked.size() == 1);
        std::vector<Step> e = s4;
        e[2].minutes = 30;
        CHECK(!qb.load(e));                                             // 跑着：不许
        CHECK(std::string(qb.load_refusal(e)) == "序列正在运行，先暂停再改");
        ob.dosed = 0.4; tb += 0.5; qb.tick(tb);                         // 20 mL 加了 8
        CHECK(qb.pause(tb));
        const double prog = qb.status().step_progress;
        // 改后面的参数、加一步、删一步：都行，而且「走到第几步」的账不动
        CHECK(qb.load(e) && qb.steps()[2].minutes == 30 && qb.status().index == 1 && qb.status().state == SeqState::Paused);
        CHECK(qb.status().step_progress == prog);
        e.push_back(s4[0]); e.push_back(s4[0]);
        CHECK(qb.load(e) && qb.status().count == 6);
        { std::vector<Step> seven = e; seven.push_back(s4[0]); CHECK(!qb.load(seven)); }     // 改完仍然最多 6 步
        e.resize(3);
        CHECK(qb.load(e) && qb.status().count == 3);
        { std::vector<Step> only = {s4[0], s4[1]}; CHECK(qb.load(only) && qb.status().count == 2); CHECK(qb.load(e)); }   // 后面的全删光也行
        // 正在做的这一步（加料）不许动：换了它再继续，就会照新的量再加一遍
        { std::vector<Step> bad = e; bad[1].dose.volume_ml = 50; CHECK(!qb.load(bad)); }
        { std::vector<Step> bad = e; bad[0].minutes = 2; CHECK(!qb.load(bad)); }            // 做完的也不许动
        { std::vector<Step> bad = {s4[0]}; CHECK(!qb.load(bad)); }                            // 更不许删
        CHECK(qb.steps()[1].dose.volume_ml == 20 && qb.status().count == 3);                 // 被拒的那几次什么都没留下
        // 继续：加料只补没加完的 12 mL（账没被改序列冲掉），然后走的是改过的第 3 步
        tb += 5; CHECK(qb.resume(tb));
        CHECK(ob.asked.size() == 2 && std::fabs(ob.asked[1] - 12.0) < 1e-6);
        ob.dosed = 1.0; tb += 0.5; qb.tick(tb);
        CHECK(qb.status().index == 2);
        for (int i = 0; i < 60 * 2 * 29; i++) { tb += 0.5; qb.tick(tb); }
        CHECK(qb.status().index == 2 && qb.status().state == SeqState::Running);             // 原来的 10 min 早过了，改成 30 的还没完
        for (int i = 0; i < 60 * 2 * 2; i++) { tb += 0.5; qb.tick(tb); }
        CHECK(qb.status().state == SeqState::Done);                                          // 第 4 步删掉了，第 3 步就是最后一步
    }

    // ── 提前结束这一步（Helm 的条件成立了，2026-12-01）──
    {
        FakeOps oc; SequenceRunner qc(oc);
        std::vector<Step> s3(3);
        s3[0].kind = StepKind::Crystal; s3[0].profile = {{20, 60}, {5, 60}};
        s3[1].kind = StepKind::Dose; s3[1].dose.pump = 1; s3[1].dose.volume_ml = 20;
        s3[2].kind = StepKind::Wait; s3[2].minutes = 10;
        CHECK(qc.load(s3));
        double tc = 0;
        CHECK(!qc.finish_step(tc));                                                          // 没开始，没有可结束的
        CHECK(qc.start(tc));
        oc.pv = 37.4; tc += 30; qc.tick(tc);
        oc.log.clear();
        CHECK(qc.finish_step(tc));                                                           // 结晶走到一半：停在当时的釜温，进加料
        CHECK(oc.log.rfind("Tr37;", 0) == 0 && oc.log.find("dose1;") != std::string::npos);
        CHECK(qc.status().index == 1 && qc.status().state == SeqState::Running);
        oc.dosed = 0.25; oc.log.clear();
        CHECK(qc.finish_step(tc));                                                           // 加料提前结束：泵停，进等待
        CHECK(oc.log == "dosestop;" && qc.status().index == 2);
        CHECK(qc.finish_step(tc));                                                           // 最后一步：做完，温度保持
        CHECK(qc.status().state == SeqState::Done && oc.running && qc.status().note == "这一步提前结束了，温度保持中");
        CHECK(!qc.finish_step(tc));
        // 暂停着不收：要先继续
        CHECK(qc.load(s3) && qc.start(tc)); CHECK(qc.pause(tc + 1)); CHECK(!qc.finish_step(tc + 2));
        // 收尾：停加料、序列结束，但不停控温
        oc.running = true; oc.log.clear();
        qc.abandon(tc + 3, "电脑断开");
        CHECK(qc.status().state == SeqState::Aborted && qc.status().note == "电脑断开" && oc.log == "dosestop;" && oc.running);
        // start(t, true)：开始时控温本来就在跑，等待步一开始就盯着它
        std::vector<Step> w(1); w[0].kind = StepKind::Wait; w[0].minutes = 5;
        CHECK(qc.load(w) && qc.start(tc + 4, true));
        oc.running = false;                                                                  // 控温被联锁停了
        qc.tick(tc + 4 + 3);
        CHECK(qc.status().state == SeqState::Faulted);
        CHECK(qc.load(w) && qc.start(tc + 10));                                              // 不带：等待步不管控温（和原来一样）
        qc.tick(tc + 13);
        CHECK(qc.status().state == SeqState::Running);
    }

    std::printf(fails ? "\n%d 项失败\n" : "任务序列：全部通过\n", fails);
    return fails ? 1 : 0;
}
