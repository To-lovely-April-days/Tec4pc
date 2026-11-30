// 网络设置（「设置 → 网络」那一页背后的东西）核一遍（2026-11-30 加的）：
//   1. 地址怎么算合法：IP、掩码、网关和本机同网段
//   2. net.* 这几条命令：只收本机的、参数不对不往下走、正忙着不收第二件、事件日志记不记
//   3. 没接网络那一套的核心（仿真、开发机）老实拒绝，不是装作做成了
//   4. NetAgent 自己：交活儿、在自己的线程里做完、结果取得回来（开发机上做的是「改不了」那个桩）
//
// 真正去动系统的那半边（wlanapi 搜 WiFi、netsh 写地址）只有 Windows 上有，这台开发机上编出来的是桩，
// 所以这里核的是「命令层和线程这一套对不对」，不是「Windows 上真能连上 WiFi」——那要到现场那台机器上试。
#include "../core/app/core_app.hpp"
#include "../core/sim/sim_hardware.hpp"
#include "../core/util/utf8_file.hpp"
#include "../net/net_config.hpp"
#include "../third_party/nlohmann/json.hpp"
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <thread>
using namespace tec;
using json = nlohmann::json;
namespace fs = std::filesystem;
static int fails = 0;
#define CHECK(c) do { if (!(c)) { std::printf("失败 %s:%d  %s\n", __FILE__, __LINE__, #c); fails++; } } while (0)

int main(int argc, char** argv) {
    const std::string table = argc > 1 ? argv[1] : "testdata/gain-table-run1110.csv";
    std::error_code ec;
    const fs::path base = fs::temp_directory_path() / "tec_net_config_test";
    fs::remove_all(base, ec);
    fs::create_directories(base, ec);
    const std::string gains = (base / "gains.csv").u8string();
    fs::copy_file(fs_path(table), fs_path(gains), fs::copy_options::overwrite_existing, ec);
    const std::string dir = (base / "data").u8string();

    // ── 1. 地址算不算合法 ──
    CHECK(valid_ipv4("192.168.1.50"));
    CHECK(valid_ipv4("10.0.0.1"));
    CHECK(!valid_ipv4(""));
    CHECK(!valid_ipv4("192.168.1"));
    CHECK(!valid_ipv4("192.168.1.256"));
    CHECK(!valid_ipv4("192.168.1.1.1"));
    CHECK(!valid_ipv4("192.168.01.5"));          // 带前导零：有的地方按八进制算，不收
    CHECK(!valid_ipv4("192.168.1.-1"));
    CHECK(!valid_ipv4("192.168.1.a"));
    CHECK(!valid_ipv4("0.1.2.3"));               // 0 打头不是能写在网口上的地址
    CHECK(!valid_ipv4("127.0.0.1"));             // 本机回环
    CHECK(!valid_ipv4("239.1.1.1"));             // 组播
    CHECK(valid_mask("255.255.255.0"));
    CHECK(valid_mask("255.255.0.0"));
    CHECK(valid_mask("255.255.255.252"));
    CHECK(!valid_mask("255.0.255.0"));           // 中间断开了，不是连着的一串 1
    CHECK(!valid_mask("255.255.255.255"));
    CHECK(!valid_mask("0.0.0.0"));
    CHECK(same_subnet("192.168.1.50", "192.168.1.1", "255.255.255.0"));
    CHECK(same_subnet("192.168.1.50", "", "255.255.255.0"));          // 不设网关：直连 PC 时本来就不用
    CHECK(!same_subnet("192.168.1.50", "192.168.2.1", "255.255.255.0"));
    CHECK(same_subnet("192.168.1.50", "192.168.2.1", "255.255.0.0"));

    // ── 2. 没接网络那一套的核心：老实拒绝 ──
    {
        SimHardware sim;
        CoreApp app(sim, sim, dir, gains);
        const json a = json::parse(app.handle(json({{"cmd", "net.status"}}).dump(), false));
        CHECK(!a.value("ok", true));
        CHECK(a.value("error", std::string()).find("改不了") != std::string::npos);
        const json b = json::parse(app.handle(json({{"cmd", "net.connect"}, {"ssid", "x"}}).dump(), false));
        CHECK(!b.value("ok", true));
    }

    // ── 3. 接一套假的上去，核命令层 ──
    {
        SimHardware sim;
        CoreApp app(sim, sim, dir, gains);
        NetStatus st;
        st.wifi_present = true; st.wifi_on = true; st.wifi_connected = true;
        st.wifi_ssid = "Lab-5G"; st.wifi_quality = 82; st.wifi_level = 3; st.wifi_ip = "192.168.1.36";
        st.lan_present = true; st.lan_plugged = true; st.lan_dhcp = false;
        st.lan_ip = "192.168.1.50"; st.lan_mask = "255.255.255.0"; st.lan_gw = "192.168.1.1"; st.lan_name = "以太网";
        std::vector<NetJob> done;
        bool busy = false;
        app.net.status = [&st]() { return st; };
        app.net.networks = [] {
            std::vector<WifiAp> v;
            WifiAp a; a.ssid = "Lab-2.4G"; a.quality = 90; a.level = 3; a.secured = true; a.saved = true;
            WifiAp b; b.ssid = "Guest"; b.quality = 55; b.level = 2;
            v.push_back(a); v.push_back(b);
            return v;
        };
        app.net.submit = [&done, &busy](const NetJob& j, std::string* why) {
            if (busy) { if (why) *why = "正在搜索网络…"; return false; }
            done.push_back(j);
            return true;
        };
        app.net.progress = [&busy](std::string& doing, bool& ok, std::string& err) {
            doing = busy ? "正在搜索网络…" : "";
            ok = true;
            err.clear();
        };
        auto call = [&app](const json& q, bool remote = false) {
            return json::parse(app.handle(q.dump(), remote, remote ? std::string("10.0.0.9") : std::string()));
        };

        // net.status：该有的都有，PC 也问得到
        const json s = call({{"cmd", "net.status"}});
        CHECK(s.value("ok", false));
        CHECK(s["wifi"].value("ssid", std::string()) == "Lab-5G");
        CHECK(s["wifi"].value("level", 0) == 3);
        CHECK(s["lan"].value("dhcp", true) == false);
        CHECK(s["lan"].value("ip", std::string()) == "192.168.1.50");
        CHECK(s["networks"].is_array() && s["networks"].size() == 2);
        CHECK(s["networks"][0].value("saved", false));
        CHECK(s.value("busy", true) == false);
        CHECK(call({{"cmd", "net.status"}}, true).value("ok", false));          // PC 只读得到状态

        // 改网络的：PC 一概不收
        for (const char* c : {"net.scan", "net.disconnect", "net.wifi", "net.lan", "net.connect", "net.forget"}) {
            const json r = call({{"cmd", c}, {"ssid", "x"}, {"on", true}, {"dhcp", true}}, true);
            CHECK(!r.value("ok", true));
            CHECK(r.value("error", std::string()).find("触摸屏") != std::string::npos);
        }
        CHECK(done.empty());                                                     // 一条都没下到下面去

        // 参数不对的，连 submit 都不到
        CHECK(!call({{"cmd", "net.connect"}}).value("ok", true));                        // 没给 ssid
        CHECK(!call({{"cmd", "net.connect"}, {"ssid", ""}}).value("ok", true));
        CHECK(!call({{"cmd", "net.connect"}, {"ssid", std::string(33, 'a')}}).value("ok", true));
        CHECK(!call({{"cmd", "net.connect"}, {"ssid", "x"}, {"password", "1234"}}).value("ok", true));     // 短于 8 位
        CHECK(!call({{"cmd", "net.connect"}, {"ssid", "x"}, {"password", std::string(64, 'a')}}).value("ok", true));
        CHECK(!call({{"cmd", "net.wifi"}}).value("ok", true));                           // 没说开还是关
        CHECK(!call({{"cmd", "net.lan"}, {"ip", "192.168.1.300"}}).value("ok", true));
        CHECK(!call({{"cmd", "net.lan"}, {"ip", "192.168.1.50"}, {"mask", "255.0.255.0"}}).value("ok", true));
        CHECK(!call({{"cmd", "net.lan"}, {"ip", "192.168.1.50"}, {"gw", "10.0.0.1"}}).value("ok", true));   // 网关不同网段
        CHECK(!call({{"cmd", "net.lan"}, {"ip", "192.168.1.50"}, {"gw", "192.168.1.50"}}).value("ok", true));
        CHECK(done.empty());

        // 好的参数：收下、原样交到下面
        CHECK(call({{"cmd", "net.scan"}}).value("ok", false));
        CHECK(call({{"cmd", "net.connect"}, {"ssid", "Lab-2.4G"}, {"password", "goodpass1"}}).value("ok", false));
        CHECK(call({{"cmd", "net.lan"}, {"ip", "192.168.1.50"}, {"mask", "255.255.255.0"}}).value("ok", false));
        CHECK(call({{"cmd", "net.lan"}, {"dhcp", true}}).value("ok", false));
        CHECK(done.size() == 4);
        CHECK(done[0].kind == NetJob::Scan);
        CHECK(done[1].kind == NetJob::Connect && done[1].ssid == "Lab-2.4G" && done[1].password == "goodpass1");
        CHECK(done[2].kind == NetJob::LanStatic && done[2].ip == "192.168.1.50" && done[2].gw.empty());
        CHECK(done[3].kind == NetJob::LanDhcp);

        // 正忙着：不收第二件，而且把在忙什么说出来
        busy = true;
        const json b2 = call({{"cmd", "net.scan"}});
        CHECK(!b2.value("ok", true));
        CHECK(b2.value("error", std::string()).find("正在搜索") != std::string::npos);
        CHECK(json::parse(app.handle(json({{"cmd", "net.status"}}).dump(), false)).value("busy", false));
        CHECK(done.size() == 4);
        busy = false;

        // 事件日志：改了网络的记一笔，「搜一下」不记（人会连点好几次）
        const json ev = call({{"cmd", "events"}, {"limit", 50}});
        CHECK(ev.value("ok", false));
        int n_lan = 0, n_scan = 0, n_conn = 0;
        for (const json& e : ev["events"]) {
            const std::string k = e.value("kind", std::string());
            if (k == "net.lan") n_lan++;
            if (k == "net.scan") n_scan++;
            if (k == "net.connect") {
                n_conn++;
                CHECK(e.value("text", std::string()).find("Lab-2.4G") != std::string::npos);
                CHECK(e.value("text", std::string()).find("goodpass1") == std::string::npos);   // 密码不许进日志
                CHECK(e.value("source", std::string()) == "touch");
            }
        }
        CHECK(n_lan == 2);
        CHECK(n_conn == 1);
        CHECK(n_scan == 0);

        // hello 的能力表里要有 net，PC 才知道这台核心认得这几条
        const json h = call({{"cmd", "hello"}, {"name", "Helm"}});
        bool has = false;
        for (const json& f : h["features"]) if (f.get<std::string>() == "net") has = true;
        CHECK(has);
    }

    // ── 4. NetAgent 自己：交进去、在它那个线程里做完、结果取得回来 ──
    {
        NetAgent& na = NetAgent::instance();
        std::string doing, err;
        bool ok = true;
        NetJob j;
        j.kind = NetJob::Scan;
        std::string why;
        CHECK(na.submit(j, &why));
        // 不在这儿核「doing 非空」：开发机上那个桩立刻就做完了，这一行跑到的时候可能已经清掉——
        // 核的是「交进去以后一定会做完、结果取得回来」
        na.progress(doing, ok, err);
        for (int i = 0; i < 200 && !doing.empty(); i++) {
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
            na.progress(doing, ok, err);
        }
        CHECK(doing.empty());                       // 两秒之内一定做完（开发机上是个桩，立刻就回）
        if (net_supported()) {
            // Windows：搜得到搜不到都行（没无线网卡也正常），只要别卡着
        } else {
            CHECK(!ok);                             // 开发机：老实说这台机器上改不了
            CHECK(err.find("改不了") != std::string::npos);
            CHECK(na.networks().empty());
            const NetStatus st = na.status();
            CHECK(!st.wifi_present && !st.lan_present);
        }
    }

    fs::remove_all(base, ec);
    std::printf(fails ? "网络设置：%d 处不对\n" : "网络设置：都对\n", fails);
    return fails ? 1 : 0;
}
