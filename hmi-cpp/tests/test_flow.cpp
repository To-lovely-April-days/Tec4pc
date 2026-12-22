// Helm 接管工位（flow.*）和「提前结束这一步」（seq.finish_step），端到端核一遍（2026-12-01 加的）：
//   1. flow.begin：只收 PC 的；安全温度要在这个工位的限值里；等重连 10 s … 60 min
//   2. flow.step：一次一步，设备照常自己跑；做完保持温度，等下一步；别的电脑下不了
//   3. seq.finish_step：结束这一步，温度停在当时的釜温；带 index 时核对是不是还在这一步
//   4. Helm 连着时触摸屏不能另起炉灶，但「停」照样能按；按过以后 Helm 要先 flow.ack
//   5. 电脑断了：超过断线超时报警、保持；连回来报警了结；等重连时长到了设备自己回安全温度
//   6. flow.end stopped 走同一个收尾；设置里的默认安全温度、等重连时长
#include "../core/app/core_app.hpp"
#include "../core/sim/sim_hardware.hpp"
#include "../core/util/utf8_file.hpp"
#include "../third_party/nlohmann/json.hpp"
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <string>
using namespace tec;
using json = nlohmann::json;
namespace fs = std::filesystem;
static int fails = 0;
#define CHECK(c) do { if (!(c)) { std::printf("失败 %s:%d  %s\n", __FILE__, __LINE__, #c); fails++; } } while (0)

static bool has_alarm(const json& list, const std::string& key, bool want_cleared) {
    for (auto& a : list["alarms"]) if (a.value("key", std::string()) == key && a.value("cleared", false) == want_cleared) return true;
    return false;
}

int main(int argc, char** argv) {
    const std::string table = argc > 1 ? argv[1] : "testdata/gain-table-run1110.csv";
    std::error_code ec;
    const fs::path base = fs::temp_directory_path() / "tec_flow_test";
    fs::remove_all(base, ec);
    fs::create_directories(base, ec);
    const std::string gains = (base / "gains.csv").u8string();
    fs::copy_file(fs_path(table), fs_path(gains), fs::copy_options::overwrite_existing);
    const std::string dir = (base / "data").u8string();

    SimHardware sim;
    CoreApp app(sim, sim, dir, gains);
    auto local = [&](const json& q) { return json::parse(app.handle(q.dump(), false)); };
    auto pc = [&](const json& q) { return json::parse(app.handle(q.dump(), true, "10.0.0.9")); };
    auto other = [&](const json& q) { return json::parse(app.handle(q.dump(), true, "10.0.0.77")); };
    // 跑 s 秒；hb = 这段时间里 Helm 每 2 秒读一次状态（它平时就是这么做的）
    auto run = [&](double s, bool hb) {
        for (int i = 0; i < s * 2; i++) { app.tick(); sim.advance(0.5); if (hb && i % 4 == 0) pc({{"cmd", "state"}}); }
    };
    auto ch1 = [&]() { return pc({{"cmd", "state"}})["ch"][0]; };
    auto alarms = [&]() { return local({{"cmd", "alarm.list"}}); };
    const json wait10 = {{"kind", "wait"}, {"minutes", 10}};
    const json wait1 = {{"kind", "wait"}, {"minutes", 1}};

    // ── 0. PC 知道这台设备会这一套 ──
    {
        const json h = pc({{"cmd", "hello"}, {"name", "Helm-01"}});
        bool feat = false; for (auto& f : h["features"]) feat |= f == "flow";
        CHECK(feat);
    }
    // ── 6a. 设置里的默认值 ──
    {
        const json g = local({{"cmd", "settings.get"}});
        CHECK(g["tcp"]["reconnect_wait_s"] == 300);
        CHECK(std::fabs(g["safe_temp"][0].get<double>() - 25.0) < 1e-9);
        CHECK(local({{"cmd", "settings.set"}, {"ch", 1}, {"safe_temp", 500}})["ok"] == false);      // 超出 Tr 上限
        CHECK(local({{"cmd", "settings.set"}, {"ch", 1}, {"safe_temp", 35}})["ok"] == true);
        CHECK(local({{"cmd", "settings.set"}, {"tcp", {{"reconnect_wait_s", 1}}}})["ok"] == true);   // 太小按 10 s 算
        CHECK(local({{"cmd", "settings.get"}})["tcp"]["reconnect_wait_s"] == 10);
        CHECK(local({{"cmd", "settings.set"}, {"tcp", {{"reconnect_wait_s", 300}}}})["ok"] == true);
        CHECK(std::fabs(local({{"cmd", "settings.get"}})["safe_temp"][0].get<double>() - 35.0) < 1e-9);
    }
    // ── 1. flow.begin ──
    CHECK(local({{"cmd", "flow.begin"}, {"ch", 1}, {"name", "介稳区测定"}})["ok"] == false);                       // 触摸屏不能接管
    CHECK(pc({{"cmd", "flow.begin"}, {"ch", 1}})["ok"] == false);                                                 // 没名字
    CHECK(pc({{"cmd", "flow.begin"}, {"ch", 1}, {"name", "x"}, {"safe_temp", 500}})["ok"] == false);             // 安全温度超限
    CHECK(pc({{"cmd", "flow.begin"}, {"ch", 1}, {"name", "x"}, {"reconnect_wait_s", 5}})["ok"] == false);        // 等重连太短
    CHECK(pc({{"cmd", "flow.step"}, {"ch", 1}, {"step", wait1}})["ok"] == false);                                 // 还没接管
    {
        const json r = pc({{"cmd", "flow.begin"}, {"ch", 1}, {"name", "介稳区测定"}});                            // 不带就用设置里的默认值
        CHECK(r["ok"] == true);
        const json f = ch1()["flow"];
        CHECK(f["name"] == "介稳区测定" && f["link"] == "ok" && std::fabs(f["safe_temp"].get<double>() - 35.0) < 1e-9 && f["reconnect_wait_s"] == 300);
        CHECK(ch1()["run"] == "介稳区测定");                                                                     // 这一炉开始记录
        CHECK(other({{"cmd", "flow.begin"}, {"ch", 1}, {"name", "抢"}})["ok"] == false);                          // 另一台电脑抢不走
        CHECK(pc({{"cmd", "flow.end"}, {"ch", 1}})["ok"] == true);
        CHECK(ch1()["flow"].is_null());
    }

    // ── 2 / 3. 一步一步跑、提前结束 ──
    CHECK(pc({{"cmd", "flow.begin"}, {"ch", 1}, {"name", "介稳区测定"}, {"safe_temp", 30}, {"reconnect_wait_s", 60}})["ok"] == true);
    {
        CHECK(pc({{"cmd", "flow.step"}, {"ch", 1}, {"step", {{"kind", "reactor"}, {"target", 500}}}})["ok"] == false);   // 超出限值，不下
        CHECK(other({{"cmd", "flow.step"}, {"ch", 1}, {"step", wait1}})["ok"] == false);                                // 别的电脑下不了
        // 第 1 步：升到 40 ℃
        CHECK(pc({{"cmd", "flow.step"}, {"ch", 1}, {"label", "1 · 釜内温度"}, {"step", {{"kind", "reactor"}, {"target", 40}, {"arrive", "fast"}}}})["ok"] == true);
        run(4, true);
        json c = ch1();
        CHECK(c["seq"]["state"] == "running" && c["running"] == true && c["flow"]["label"] == "1 · 釜内温度");
        CHECK(pc({{"cmd", "flow.step"}, {"ch", 1}, {"step", wait1}})["ok"] == false);                         // 上一步还没做完
        // 触摸屏：另起炉灶不行，「停」可以（下面第 4 段再按）
        CHECK(local({{"cmd", "seq.start"}, {"ch", 1}})["ok"] == false);
        CHECK(local({{"cmd", "temp.start"}, {"ch", 1}, {"target", 50}})["ok"] == false);
        CHECK(local({{"cmd", "temp.setpoint"}, {"ch", 1}, {"target", 50}})["ok"] == false);
        // 提前结束：index 对不上不收；对上了就停在当时的釜温，序列做完、温度保持
        CHECK(pc({{"cmd", "seq.finish_step"}, {"ch", 1}, {"index", 3}})["ok"] == false);
        const double tr_now = c["tr"].get<double>();
        CHECK(pc({{"cmd", "seq.finish_step"}, {"ch", 1}, {"index", 0}})["ok"] == true);
        run(2, true);
        c = ch1();
        CHECK(c["seq"]["state"] == "done" && c["running"] == true && c["mode"] == "reactor");
        CHECK(std::fabs(c["sp"].get<double>() - tr_now) < 1.0);                                                // 目标改成了当时的釜温
        CHECK(pc({{"cmd", "seq.finish_step"}, {"ch", 1}})["ok"] == false);                                      // 没在跑，结束不了
        // 第 2 步：等待——上一步的控温保持着，等待步从第一拍起就盯着它
        CHECK(pc({{"cmd", "flow.step"}, {"ch", 1}, {"label", "2 · 等待"}, {"step", wait1}})["ok"] == true);
        run(30, true);
        c = ch1();
        CHECK(c["seq"]["state"] == "running" && c["running"] == true);
        // Helm 上按暂停 / 接着跑（2026-12-02 加的）：等待步本身不下控温，暂停那一下停了上一步留下的控温；
        // 接着跑要把它接回来（序列里只有这一步，找不到更早的温度步），不能报「控温被停止」
        CHECK(pc({{"cmd", "seq.pause"}, {"ch", 1}})["ok"] == true);
        run(5, true);
        c = ch1();
        CHECK(c["seq"]["state"] == "paused" && c["running"] == false);
        CHECK(pc({{"cmd", "seq.resume"}, {"ch", 1}})["ok"] == true);
        run(5, true);
        c = ch1();
        CHECK(c["seq"]["state"] == "running" && c["running"] == true && c["mode"] == "reactor");
        CHECK(std::fabs(c["sp"].get<double>() - tr_now) < 1.0);                                                // 接回的是原来那个目标
        CHECK(c["flow"]["local"].is_null());                                                                      // Helm 自己按的，不算触摸屏接手
        run(35, true);
        CHECK(ch1()["seq"]["state"] == "done");                                                                   // 1 min 做完
        CHECK(ch1()["running"] == true);                                                                          // 还在保持
        // 第 3 步：结晶曲线，走到一半提前结束 → 停在当时的温度
        CHECK(pc({{"cmd", "flow.step"}, {"ch", 1}, {"step", {{"kind", "crystal"}, {"profile", json::array({{{"target", 20}, {"minutes", 30}}, {{"target", 15}, {"minutes", 30}}})}}}})["ok"] == true);
        run(20, true);
        c = ch1();
        CHECK(c["mode"] == "crystal" || c["profile"]["active"] == true);
        CHECK(pc({{"cmd", "seq.finish_step"}, {"ch", 1}, {"index", 0}})["ok"] == true);
        run(1, true);
        c = ch1();
        CHECK(c["seq"]["state"] == "done" && c["mode"] == "reactor" && c["profile"]["active"] == false);
        CHECK(pc({{"cmd", "flow.end"}, {"ch", 1}, {"outcome", "done"}})["ok"] == true);                           // 正常交还：温度照旧保持
        CHECK(ch1()["flow"].is_null() && ch1()["running"] == true);
        CHECK(local({{"cmd", "temp.stop"}, {"ch", 1}})["ok"] == true);                                           // 交还以后触摸屏随便操作
        run(2, false);
    }

    // ── 4. Helm 连着时触摸屏上按了停 ──
    CHECK(pc({{"cmd", "flow.begin"}, {"ch", 1}, {"name", "停一下"}, {"safe_temp", 30}, {"reconnect_wait_s", 60}})["ok"] == true);
    CHECK(pc({{"cmd", "flow.step"}, {"ch", 1}, {"step", {{"kind", "reactor"}, {"target", 40}}}})["ok"] == true);
    run(2, true);
    CHECK(local({{"cmd", "seq.pause"}, {"ch", 1}})["ok"] == true);                                             // 停照样能按
    {
        const json f = ch1()["flow"];
        CHECK(f["local"].is_object() && f["local"]["action"] == "seq.pause");
        CHECK(pc({{"cmd", "flow.step"}, {"ch", 1}, {"step", wait1}})["ok"] == false);                           // Helm 不能接着往下跑
        CHECK(local({{"cmd", "seq.end"}, {"ch", 1}})["ok"] == true);
        CHECK(pc({{"cmd", "flow.end"}, {"ch", 1}, {"outcome", "stopped"}})["ok"] == true);                      // 走中途停止：回安全温度
        run(1, true);
        const json c = ch1();
        CHECK(c["flow"].is_null() && c["running"] == true && c["mode"] == "reactor" && std::fabs(c["sp"].get<double>() - 30.0) < 1e-6);
        CHECK(local({{"cmd", "temp.stop"}, {"ch", 1}})["ok"] == true);
        run(2, false);
    }

    // ── 5. 电脑断了 ──
    CHECK(pc({{"cmd", "flow.begin"}, {"ch", 1}, {"name", "断网"}, {"safe_temp", 30}, {"reconnect_wait_s", 60}})["ok"] == true);
    CHECK(pc({{"cmd", "flow.step"}, {"ch", 1}, {"step", {{"kind", "reactor"}, {"target", 38}}}})["ok"] == true);
    run(2, true);
    CHECK(pc({{"cmd", "seq.finish_step"}, {"ch", 1}})["ok"] == true);                                           // 先停在当前温度上
    CHECK(pc({{"cmd", "flow.step"}, {"ch", 1}, {"step", wait10}})["ok"] == true);
    run(12, false);                                                                                               // 12 s 一句话都没有
    {
        const json c = json::parse(app.handle(json{{"cmd", "state"}}.dump(), false))["ch"][0];                   // 用触摸屏的口问，不算电脑说话
        CHECK(c["flow"]["link"] == "lost");
        CHECK(c["flow"]["wait_left_s"].get<double>() > 40 && c["flow"]["wait_left_s"].get<double>() <= 60);
        CHECK(c["seq"]["state"] == "running" && c["running"] == true);                                            // 手上这一步接着做、保持着
        CHECK(has_alarm(alarms(), "pc:1", false));
        CHECK(local({{"cmd", "seq.load"}, {"ch", 1}, {"steps", json::array({wait1})}})["ok"] == false);           // 序列跑着，本来就不收（不是被 Helm 锁的）
    }
    pc({{"cmd", "state"}});                                                                                       // 连回来了
    {
        const json c = ch1();
        CHECK(c["flow"]["link"] == "ok");
        CHECK(has_alarm(alarms(), "pc:1", true));                                                                 // 那条报警情况没了
    }
    run(12, false);                                                                                               // 又断
    CHECK(json::parse(app.handle(json{{"cmd", "state"}}.dump(), false))["ch"][0]["flow"]["link"] == "lost");
    run(62, false);                                                                                               // 等满 60 s 还没连上
    {
        const json c = json::parse(app.handle(json{{"cmd", "state"}}.dump(), false))["ch"][0];
        CHECK(c["flow"]["link"] == "self_ended" && !c["flow"]["ended_why"].is_null());
        CHECK(c["seq"]["state"] == "aborted");
        CHECK(c["running"] == true && c["mode"] == "reactor" && std::fabs(c["sp"].get<double>() - 30.0) < 1e-6);   // 自己回到安全温度
        CHECK(has_alarm(alarms(), "pcsafe:1", false));
    }
    {
        // 电脑连回来：报警「电脑断开」了结，但 link 留在 self_ended，Helm 不能接着往下跑，要先确认
        const json c = ch1();
        CHECK(c["flow"]["link"] == "self_ended");
        CHECK(has_alarm(alarms(), "pc:1", true));
        CHECK(pc({{"cmd", "flow.step"}, {"ch", 1}, {"step", wait1}})["ok"] == false);
        CHECK(local({{"cmd", "flow.ack"}, {"ch", 1}})["ok"] == false);                                            // 在 Helm 里确认
        CHECK(other({{"cmd", "flow.ack"}, {"ch", 1}})["ok"] == true);                                             // 哪台电脑都能确认
        CHECK(ch1()["flow"].is_null());
        CHECK(ch1()["running"] == true);                                                                          // 安全温度接着保持，等人来处理
    }
    // 电脑断着时触摸屏接手：不再锁
    CHECK(local({{"cmd", "temp.stop"}, {"ch", 1}})["ok"] == true);
    CHECK(pc({{"cmd", "flow.begin"}, {"ch", 1}, {"name", "再断"}, {"safe_temp", 30}, {"reconnect_wait_s", 60}})["ok"] == true);
    run(12, false);
    CHECK(local({{"cmd", "temp.start"}, {"ch", 1}, {"target", 28}})["ok"] == true);
    {
        const json f = json::parse(app.handle(json{{"cmd", "state"}}.dump(), false))["ch"][0]["flow"];
        CHECK(f["local"].is_object() && f["local"]["action"] == "takeover");
    }
    run(62, false);                                                                                               // 人在屏上管着：到点也不把他的目标改去安全温度
    {
        const json c = json::parse(app.handle(json{{"cmd", "state"}}.dump(), false))["ch"][0];
        CHECK(std::fabs(c["sp"].get<double>() - 28.0) < 1e-6);
    }
    CHECK(pc({{"cmd", "flow.ack"}, {"ch", 1}})["ok"] == true);

    // 仿真套件：Helm 和设备在同一台机器上，走本机回环（核心看来是「本机」）。照样能接管，读状态照样算它还在
    {
        auto loop = [&](const json& q) { return json::parse(app.handle(q.dump(), false, "127.0.0.1")); };
        CHECK(loop({{"cmd", "flow.begin"}, {"ch", 2}, {"name", "回环"}, {"safe_temp", 30}, {"reconnect_wait_s", 60}})["ok"] == true);
        CHECK(loop({{"cmd", "flow.step"}, {"ch", 2}, {"step", wait10}})["ok"] == true);
        for (int i = 0; i < 30; i++) { app.tick(); sim.advance(0.5); if (i % 4 == 0) loop({{"cmd", "state"}}); }
        CHECK(loop({{"cmd", "state"}})["ch"][1]["flow"]["link"] == "ok");
        CHECK(local({{"cmd", "temp.start"}, {"ch", 2}, {"target", 50}})["ok"] == false);             // 触摸屏照样锁着
        CHECK(loop({{"cmd", "flow.end"}, {"ch", 2}, {"outcome", "stopped"}})["ok"] == true);
        CHECK(local({{"cmd", "temp.stop"}, {"ch", 2}})["ok"] == true);
    }

    // 事件日志里都记着
    {
        const json ev = local({{"cmd", "events"}, {"limit", 200}});
        int begin = 0, steps = 0, lost = 0, back = 0, safe = 0, localn = 0;
        for (auto& e : ev["events"]) {
            const std::string k = e.value("kind", std::string());
            begin += k == "flow.begin"; steps += k == "flow.step"; lost += k == "flow.link_lost"; back += k == "flow.link_back"; safe += k == "flow.safe_stop"; localn += k == "flow.local";
        }
        CHECK(begin >= 4 && steps >= 3 && lost >= 2 && back >= 1 && safe >= 2 && localn >= 2);
    }
    // ── 主程序退出：等水阀关上的这段时间里，「等重连」到点了也不许自己把控温开起来 ──
    {
        const fs::path b2 = base / "leave";
        fs::create_directories(b2, ec);
        const std::string g2 = (b2 / "gains.csv").u8string();
        fs::copy_file(fs_path(table), fs_path(g2), fs::copy_options::overwrite_existing);
        struct PumpSim : SimHardware { bool on[3] = {false, false, false}; void set_pump(int p, bool v) override { on[p] = v; SimHardware::set_pump(p, v); } bool pump_on(int p) const { return on[p]; } } sim2;
        CoreApp a2(sim2, sim2, (b2 / "data").u8string(), g2);
        a2.open_serial = [](auto&&...) -> std::unique_ptr<SerialTransport> { throw std::runtime_error("测试里没有串口"); };       // 不给的话检测一律被拒，看不出是不是真拦住了
        auto scan_says = [&](const char* why) { return a2.handle(R"({"cmd":"ports.scan"})", false).find(why) != std::string::npos; };
        auto pc2 = [&](const json& q) { return json::parse(a2.handle(q.dump(), true, "10.0.0.9")); };
        CHECK(pc2({{"cmd", "flow.begin"}, {"ch", 1}, {"name", "退出"}, {"safe_temp", 60}, {"reconnect_wait_s", 10}})["ok"] == true);
        CHECK(pc2({{"cmd", "temp.start"}, {"ch", 1}, {"mode", "jacket"}, {"target", -10}})["ok"].is_boolean());
        for (int i = 0; i < 60 && !a2.water_open(); i++) { a2.handle(R"({"cmd":"temp.start","ch":2,"mode":"jacket","target":-10})", false); for (int k = 0; k < 20; k++) { a2.tick(); sim2.advance(0.5); } }
        CHECK(a2.water_open());
        // 退出时手动加料也得停；上面那句 leave() 以后谁再下命令都不收
        a2.handle(R"({"cmd":"dose.start","ch":2,"dose":{"pump":2,"mode":"rate","volume_ml":100,"rate_ml_min":5}})", false);
        for (int k = 0; k < 4; k++) { a2.tick(); sim2.advance(0.5); }
        CHECK(json::parse(a2.handle(R"({"cmd":"state"})", false))["ch"][1]["dose"]["active"] == true && sim2.pump_on(2));
        CHECK(scan_says("控制中"));
        // 只有加料在跑（两路都没控温）也不许检测；刚按了停、关泵那一句还没发出去也一样
        a2.handle(R"({"cmd":"temp.stop","ch":2})", false); a2.handle(R"({"cmd":"flow.end","ch":1})", true, "10.0.0.9"); a2.handle(R"({"cmd":"temp.stop","ch":1})", false); a2.tick(); a2.tick();
        CHECK(sim2.pump_on(2) && a2.pump_unsettled());
        CHECK(scan_says("正在加料"));
        a2.leave();
        CHECK(pc2({{"cmd", "flow.step"}, {"ch", 1}, {"step", {{"kind", "wait"}, {"minutes", 1}}}})["ok"] == false);
        CHECK(json::parse(a2.handle(R"({"cmd":"temp.start","ch":1,"mode":"jacket","target":50})", false))["ok"] == false);
        a2.handle(R"({"cmd":"temp.stop","ch":1})", false, "core"); a2.handle(R"({"cmd":"temp.stop","ch":2})", false, "core");
        a2.tick(); a2.tick(); CHECK(!sim2.pump_on(2) && !a2.pump_unsettled());
        for (int i = 0; i < 400; i++) {                                  // 200 s：断线、等重连都早就到点了
            a2.tick(); sim2.advance(0.5);
            const json st = json::parse(a2.handle(R"({"cmd":"state"})", false));
            CHECK(st["ch"][0]["running"] == false && st["ch"][1]["running"] == false);
        }
        CHECK(!a2.water_open());
    }

    fs::remove_all(base, ec);
    if (fails) { std::printf("test_flow: %d 处没过\n", fails); return 1; }
    std::printf("test_flow: 全部通过\n");
    return 0;
}
