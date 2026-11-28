// PC 端（HTLab Helm）要靠的那几样，端到端核一遍（2026-11-29 加的）：
//   1. runs.files / runs.read：一炉的记录文件能列、能分段读回来、和盘上一个字节不差；路径穿越一律拒；
//      runs.export / export.copy 不许 PC 指定往哪儿写
//   2. events：谁做了什么都记下来，id 重启以后接着数，盘上的也取得回来
//   3. 报警：有稳定的 key、存盘、重启以后还在，能翻历史
//   4. 设备名称：hello / sys.info 里有，只能在触摸屏上改
#include "../core/app/core_app.hpp"
#include "../core/data/run_files.hpp"
#include "../core/sim/sim_hardware.hpp"
#include "../core/util/utf8_file.hpp"
#include "../net/tcp_server.hpp"
#include "../third_party/nlohmann/json.hpp"
#include "mbedtls/sha256.h"
#include <cstdio>
#include <cstring>
#include <map>
#include <filesystem>
#include <fstream>
#include <regex>
#include <sstream>
using namespace tec;
using json = nlohmann::json;
namespace fs = std::filesystem;
static int fails = 0;
#define CHECK(c) do { if (!(c)) { std::printf("失败 %s:%d  %s\n", __FILE__, __LINE__, #c); fails++; } } while (0)

static std::string slurp(const fs::path& p) { std::ifstream in(p, std::ios::binary); std::ostringstream ss; ss << in.rdbuf(); return ss.str(); }
static std::string b64d(const std::string& in) {
    std::string out; int val = 0, bits = -8;
    for (unsigned char c : in) {
        const char* k = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
        const char* p = std::strchr(k, c);
        if (c == '=' || !p) break;
        val = (val << 6) + static_cast<int>(p - k); bits += 6;
        if (bits >= 0) { out.push_back(static_cast<char>((val >> bits) & 0xFF)); bits -= 8; }
    }
    return out;
}
static std::string sha_hex(const std::string& s) {
    unsigned char h[32]; mbedtls_sha256(reinterpret_cast<const unsigned char*>(s.data()), s.size(), h, 0);
    std::string o; const char* k = "0123456789abcdef"; for (unsigned char b : h) { o += k[b >> 4]; o += k[b & 15]; } return o;
}
static const std::regex kIso(R"(\d{4}-\d\d-\d\dT\d\d:\d\d:\d\d[+-]\d\d:\d\d)");

int main(int argc, char** argv) {
    const std::string table = argc > 1 ? argv[1] : "testdata/gain-table-run1110.csv";
    std::error_code ec;
    const fs::path base = fs::temp_directory_path() / "tec_device_gaps_test";
    fs::remove_all(base, ec);
    fs::create_directories(base, ec);
    const std::string gains = (base / "gains.csv").u8string();
    fs::copy_file(fs_path(table), fs_path(gains), fs::copy_options::overwrite_existing);
    const std::string dir = (base / "data").u8string();

    long long last_event_before_restart = 0;
    int alarm_id_before_restart = 0;
    std::string run_id;
    {
        SimHardware sim;
        CoreApp app(sim, sim, dir, gains);
        auto run = [&](double s) { for (int i = 0; i < s * 2; i++) { app.tick(); sim.advance(0.5); } };
        auto local = [&](const json& q) { return json::parse(app.handle(q.dump(), false)); };
        auto pc = [&](const json& q) { return json::parse(app.handle(q.dump(), true, "10.0.0.9")); };
        // PC 先自报家门：事件里 who 记它报的名字
        const json hello = pc({{"cmd", "hello"}, {"name", "Helm-01"}, {"id", 1}});
        // ── 4. 设备名称 ──
        CHECK(hello["ok"] == true && hello["name"] == "结晶工作站" && hello["id"] == 1);
        bool has_feat = false; for (auto& f : hello["features"]) has_feat |= f == "runs.read";
        CHECK(has_feat);
        CHECK(local({{"cmd", "sys.info"}})["name"] == "结晶工作站");
        CHECK(pc({{"cmd", "sys.set_name"}, {"name", "黑客改的"}})["ok"] == false);                 // PC 改不了
        CHECK(local({{"cmd", "sys.set_name"}, {"name", "   "}})["ok"] == false);                   // 全是空白
        CHECK(local({{"cmd", "sys.set_name"}, {"name", "\u3000"}})["ok"] == false);               // 全角空格也算空白
        CHECK(local({{"cmd", "sys.set_name"}, {"name", std::string(33, 'A')}})["ok"] == false);   // 33 个字
        CHECK(local({{"cmd", "sys.set_name"}, {"name", "a\tb"}})["ok"] == false);                 // 控制字符
        CHECK(local({{"cmd", "sys.set_name"}, {"name", 5}})["ok"] == false);
        {
            std::string n32; for (int i = 0; i < 32; i++) n32 += "站";                              // 32 个汉字 = 96 字节：按字数算，收
            CHECK(local({{"cmd", "sys.set_name"}, {"name", n32}})["ok"] == true);
        }
        const json sn = local({{"cmd", "sys.set_name"}, {"name", "  结晶站 A-3\u3000 "}});
        CHECK(sn["ok"] == true && sn["name"] == "结晶站 A-3");
        CHECK(pc({{"cmd", "hello"}, {"name", "Helm-01"}})["name"] == "结晶站 A-3" && local({{"cmd", "sys.info"}})["name"] == "结晶站 A-3");
        CHECK(local({{"cmd", "settings.set"}, {"device_name", "绕过去"}})["ok"] == false);       // 只能走 sys.set_name

        // ── 1. 一炉记录的文件 ──
        CHECK(pc({{"cmd", "temp.start"}, {"ch", 1}, {"mode", "reactor"}, {"target", 35}, {"name", "下载测试"}})["ok"] == true);
        CHECK(pc({{"cmd", "temp.setpoint"}, {"ch", 1}, {"target", 36}})["ok"] == true);
        run(1);                                                                                   // 搅拌要先读到一次读数才收开
        CHECK(pc({{"cmd", "stir.set"}, {"ch", 1}, {"rpm", 250}})["ok"] == true);
        CHECK(pc({{"cmd", "mark.add"}, {"ch", 1}, {"text", "取样 1"}})["ok"] == true);
        run(40);
        const json rl = pc({{"cmd", "runs.list"}});
        CHECK(rl["runs"].size() == 1);
        run_id = rl["runs"][0]["id"];
        {   // 正在记的那一炉也能拿：先刷盘，大小是到「现在」为止的
            const json fl = pc({{"cmd", "runs.files"}, {"run", run_id}});
            CHECK(fl["ok"] == true && fl["running"] == true && fl["files"].size() == 3);
        }
        CHECK(pc({{"cmd", "temp.stop"}, {"ch", 1}})["ok"] == true);
        run(3);
        // 关掉「允许远程控制」：这几条照样给（只读）
        CHECK(local({{"cmd", "settings.set"}, {"tcp", {{"allow_remote_control", false}}}})["ok"] == true);
        const json fl = pc({{"cmd", "runs.files"}, {"run", run_id}});
        CHECK(fl["ok"] == true && fl["running"] == false && fl["files"].size() == 3);
        const fs::path rdir = fs::u8path(dir) / "runs" / fs::u8path(run_id);
        for (auto& f : fl["files"]) {
            const std::string name = f["name"];
            const std::string disk = slurp(rdir / name);
            CHECK(f["size"].get<unsigned long long>() == disk.size() && f["sha256"] == sha_hex(disk));
            CHECK(f["kind"] == name.substr(0, name.find('.')));
            // 分段读回来（故意用一个不整除的小块），拼起来要和盘上一个字节不差
            std::string got;
            long long off = 0;
            for (int guard = 0; guard < 10000; guard++) {
                const json rd = pc({{"cmd", "runs.read"}, {"run", run_id}, {"file", name}, {"offset", off}, {"length", 777}});
                CHECK(rd["ok"] == true);
                if (rd["ok"] != true) break;
                CHECK(rd["offset"] == off && rd["size"].get<unsigned long long>() == disk.size());
                const std::string part = b64d(rd["data"].get<std::string>());
                CHECK(part.size() == rd["length"].get<size_t>());
                got += part; off += static_cast<long long>(part.size());
                if (rd["eof"] == true) break;
            }
            CHECK(got == disk && sha_hex(got) == f["sha256"]);
        }
        {   // 一次读满 262144；多一个字节就拒
            const json big = pc({{"cmd", "runs.read"}, {"run", run_id}, {"file", "samples.csv"}, {"offset", 0}, {"length", 262144}});
            CHECK(big["ok"] == true && big["eof"] == true);
            CHECK(pc({{"cmd", "runs.read"}, {"run", run_id}, {"file", "samples.csv"}, {"offset", 0}, {"length", 262145}})["ok"] == false);
            CHECK(pc({{"cmd", "runs.read"}, {"run", run_id}, {"file", "samples.csv"}, {"offset", 0}, {"length", 0}})["ok"] == false);
            CHECK(pc({{"cmd", "runs.read"}, {"run", run_id}, {"file", "samples.csv"}, {"offset", -1}, {"length", 10}})["ok"] == false);
            CHECK(pc({{"cmd", "runs.read"}, {"run", run_id}, {"file", "samples.csv"}, {"offset", 1LL << 40}, {"length", 10}})["ok"] == false);
            const json at_end = pc({{"cmd", "runs.read"}, {"run", run_id}, {"file", "steps.csv"}, {"offset", fs::file_size(rdir / "steps.csv")}, {"length", 10}});
            CHECK(at_end["ok"] == true && at_end["data"] == "" && at_end["eof"] == true);
        }
        // 路径穿越：炉号和文件名都只认名单上的
        {
            // 在数据目录外面放一个「秘密」文件，看能不能被读出来
            { std::ofstream(base / "secret.txt") << "top secret"; }
            fs::create_directories(base / "data" / "runs" / "fake", ec);       // 没有 meta.json 的文件夹：runs.list 列不出来
            { std::ofstream(base / "data" / "runs" / "fake" / "samples.csv") << "x"; }
            const std::vector<std::string> bad_runs = {"..", "../..", "../../", run_id + "/..", "../" + run_id, run_id + "/../" + run_id, "", ".", "fake",
                                                      "/etc", "C:\\Windows", run_id + "\\..", "nope"};
            for (const std::string& r : bad_runs) {
                CHECK(pc({{"cmd", "runs.files"}, {"run", r}})["ok"] == false);
                CHECK(pc({{"cmd", "runs.read"}, {"run", r}, {"file", "samples.csv"}, {"offset", 0}, {"length", 10}})["ok"] == false);
            }
            const std::vector<std::string> bad_files = {"../meta.json", "meta.json", "../../../secret.txt", "..", "samples.csv/../meta.json", "./samples.csv",
                                                       "samples.csv/", "/etc/passwd", "..\\..\\secret.txt", "SAMPLES.CSV", "samples.csv\n", ""};
            for (const std::string& f : bad_files) CHECK(pc({{"cmd", "runs.read"}, {"run", run_id}, {"file", f}, {"offset", 0}, {"length", 10}})["ok"] == false);
            CHECK(pc({{"cmd", "runs.read"}, {"run", 5}, {"file", "samples.csv"}})["ok"] == false);
            CHECK(pc({{"cmd", "runs.files"}})["ok"] == false);
            // 符号链接也不认：在这一炉文件夹里放一个指到外面的 events.csv
            fs::rename(rdir / "events.csv", rdir / "events.real", ec);
            fs::create_symlink(base / "secret.txt", rdir / "events.csv", ec);
            if (!ec) {
                CHECK(pc({{"cmd", "runs.read"}, {"run", run_id}, {"file", "events.csv"}, {"offset", 0}, {"length", 10}})["ok"] == false);
                CHECK(pc({{"cmd", "runs.files"}, {"run", run_id}})["files"].size() == 2);
                fs::remove(rdir / "events.csv", ec);
            }
            fs::rename(rdir / "events.real", rdir / "events.csv", ec);
        }
        CHECK(local({{"cmd", "settings.set"}, {"tcp", {{"allow_remote_control", true}}}})["ok"] == true);
        // runs.export：PC 不许指定往哪儿写；炉号也不许拼出数据目录去
        {
            const fs::path evil = base / "evil_out";
            CHECK(pc({{"cmd", "runs.export"}, {"ids", {run_id}}, {"out_dir", evil.u8string()}})["ok"] == false && !fs::exists(evil));
            CHECK(pc({{"cmd", "runs.export"}, {"ids", {"../../"}}})["ok"] == false);
            CHECK(pc({{"cmd", "runs.export"}, {"ids", {"fake"}}})["ok"] == false);
            CHECK(pc({{"cmd", "runs.export"}, {"ids", {5}}})["ok"] == false);
            const json ok = pc({{"cmd", "runs.export"}, {"ids", {run_id}}});
            CHECK(ok["ok"] == true && ok["exported"] == 1 && fs::exists(fs::u8path(dir) / "Exports" / fs::u8path(run_id) / fs::u8path("采样宽表.csv")));
            const fs::path mine = base / "local_out";        // 触摸屏（本机）照旧可以指定
            CHECK(local({{"cmd", "runs.export"}, {"ids", {run_id}}, {"out_dir", mine.u8string()}})["exported"] == 1 && fs::exists(mine / fs::u8path(run_id)));
            CHECK(pc({{"cmd", "export.copy"}, {"dest", (base / "evil_usb").u8string()}})["ok"] == false && !fs::exists(base / "evil_usb"));
        }

        // ── 3. 报警：稳定的 key、了结、谁确认的、存盘 ──
        CHECK(local({{"cmd", "limits.set"}, {"ch", 2}, {"tr_max", 10}})["ok"] == true);
        CHECK(local({{"cmd", "temp.start"}, {"ch", 2}, {"mode", "reactor"}, {"target", 30}})["ok"] == true);
        run(2);
        json al = pc({{"cmd", "alarm.list"}});
        CHECK(al["alarms"].size() == 1);
        // 开控那一拍就被联锁停掉的这一炉，也要收尾（原来永远写着 running，下次开控还往这个旧文件夹里记）
        run(2);
        { const json rl2 = pc({{"cmd", "runs.list"}}); bool any_running = false; for (auto& x : rl2["runs"]) any_running |= x["running"] == true; CHECK(rl2["runs"].size() == 2 && !any_running); }
        json a0 = al["alarms"][0];
        CHECK(a0["key"] == "ot:2" && a0["ch"] == 2 && a0["acked"] == false && a0["cleared"] == false && a0["active"] == true);
        CHECK(a0["raised_t"].is_string() && std::regex_match(a0["raised_t"].get<std::string>(), kIso) && a0["cleared_t"].is_null() && a0["ack_t"].is_null() && a0["ack_by"].is_null());
        CHECK(a0["title"].get<std::string>().find("Tr 超过上限") == 0 && a0["title_t"].is_string() && a0["action"].is_string());
        // 限值放回去：读数在限值以内了，这条报警的「情况」就没了（还没确认，所以还 active）
        CHECK(local({{"cmd", "limits.set"}, {"ch", 2}, {"tr_max", 150}})["ok"] == true);
        run(1);
        a0 = pc({{"cmd", "alarm.list"}})["alarms"][0];
        CHECK(a0["cleared"] == true && a0["cleared_t"].is_string() && a0["active"] == true && a0["acked"] == false);
        // 请求编号（id）和报警号不许混：带着请求编号 999 来「全部确认」，不能当成确认 999 号（也不能当成什么都不做）
        CHECK(pc({{"cmd", "alarm.ack"}, {"alarm_id", 999}, {"id", a0["id"]}})["acked"].empty());     // 没有 999 号；请求编号碰巧等于报警号也不算
        CHECK(pc({{"cmd", "alarm.ack"}, {"alarm_id", "x"}})["ok"] == false);
        const json ack = pc({{"cmd", "alarm.ack"}, {"alarm_id", a0["id"]}, {"id", 4242}});
        CHECK(ack["ok"] == true && ack["acked"].size() == 1 && ack["id"] == 4242);
        a0 = pc({{"cmd", "alarm.list"}})["alarms"][0];
        CHECK(a0["acked"] == true && a0["ack_by"] == "pc:Helm-01" && std::regex_match(a0["ack_t"].get<std::string>(), kIso) && a0["active"] == false);
        // 再来两条，一条留着不确认（重启以后要还在）
        for (int k = 0; k < 2; k++) {
            CHECK(local({{"cmd", "limits.set"}, {"ch", 2}, {"tr_max", 10}})["ok"] == true);
            CHECK(local({{"cmd", "temp.start"}, {"ch", 2}, {"mode", "reactor"}, {"target", 30}})["ok"] == true);
            run(2);
            CHECK(local({{"cmd", "limits.set"}, {"ch", 2}, {"tr_max", 150}})["ok"] == true);
            run(1);
            if (k == 0) CHECK(pc({{"cmd", "alarm.ack"}, {"all", true}, {"id", 77}})["acked"].size() == 1);
        }
        CHECK(local({{"cmd", "state"}})["alarms_unacked"] == 1);
        // 历史：最新的在前，一页 2 条，翻页
        json h1 = pc({{"cmd", "alarm.list"}, {"history", true}, {"limit", 2}});
        CHECK(h1["ok"] == true && h1["alarms"].size() == 2 && h1["more"] == true && h1["alarms"][0]["id"].get<int>() > h1["alarms"][1]["id"].get<int>());
        json h2 = pc({{"cmd", "alarm.list"}, {"history", true}, {"limit", 2}, {"before_id", h1["next_before_id"]}});
        CHECK(h2["alarms"].size() == 1 && h2["more"] == false && h2["next_before_id"].is_null() && h2["alarms"][0]["ack_by"] == "pc:Helm-01");
        CHECK(h1["alarms"][1]["ack_by"] == "pc:Helm-01" && h1["alarms"][0]["acked"] == false);
        alarm_id_before_restart = h1["alarms"][0]["id"];
        // 磁盘上有这几条的流水
        CHECK(fs::exists(fs::u8path(dir) / "alarms.jsonl"));

        // ── 2. 事件日志 ──
        CHECK(pc({{"cmd", "seq.load"}, {"ch", 1}, {"steps", json::array({{{"kind", "wait"}, {"minutes", 0.05}}, {{"kind", "pause"}, {"message", "请取样"}}})}})["ok"] == true);
        CHECK(pc({{"cmd", "seq.start"}, {"ch", 1}, {"name", "事件测试"}})["ok"] == true);
        run(1);
        CHECK(pc({{"cmd", "seq.pause"}, {"ch", 1}})["ok"] == true);
        run(1);
        CHECK(pc({{"cmd", "seq.resume"}, {"ch", 1}})["ok"] == true);
        run(6);
        CHECK(local({{"cmd", "seq.confirm"}, {"ch", 1}})["ok"] == true);
        run(2);
        CHECK(local({{"cmd", "seq.end"}, {"ch", 1}})["ok"] == true);
        CHECK(local({{"cmd", "dose.start"}, {"ch", 1}, {"dose", {{"pump", 1}, {"mode", "rate"}, {"volume_ml", 0.2}, {"rate_ml_min", 10}}}})["ok"] == true);
        run(6);
        CHECK(local({{"cmd", "settings.set"}, {"tcp", {{"allow_remote_control", false}}}})["ok"] == true);
        CHECK(local({{"cmd", "settings.set"}, {"tcp", {{"allow_remote_control", true}}}})["ok"] == true);
        json ev = pc({{"cmd", "events"}, {"limit", 500}});
        CHECK(ev["ok"] == true && ev["more"] == false && ev["events"].size() > 20);
        std::map<std::string, json> first;
        long long prev = 0;
        bool ordered = true;
        for (auto& e : ev["events"]) {
            if (!first.count(e["kind"])) first[e["kind"]] = e;
            ordered &= e["id"].get<long long>() > prev; prev = e["id"];
            CHECK(std::regex_match(e["t"].get<std::string>(), kIso));
            CHECK(e["source"] == "touch" || e["source"] == "pc" || e["source"] == "core");
            CHECK(e["ch"].is_null() || e["ch"] == 1 || e["ch"] == 2);
        }
        CHECK(ordered && ev["last_id"] == prev);
        for (const char* k : {"sys.set_name", "temp.start", "temp.setpoint", "stir.set", "mark.add", "temp.stop", "run.begin", "run.end", "alarm.raised", "alarm.cleared",
                              "alarm.ack", "limits.set", "seq.load", "seq.start", "seq.step", "seq.pause", "seq.resume", "seq.wait_confirm", "seq.confirm", "seq.end",
                              "dose.start", "dose.started", "dose.done", "remote.allow", "runs.export"}) {
            CHECK(first.count(k));
            if (!first.count(k)) std::printf("  缺事件 %s\n", k);
        }
        if (first.count("temp.start")) { const json& e = first["temp.start"]; CHECK(e["source"] == "pc" && e["who"] == "Helm-01" && e["ch"] == 1 && e["text"].get<std::string>().find("35.0") != std::string::npos && e["run"].is_string()); }
        if (first.count("sys.set_name")) { const json& e = first["sys.set_name"]; CHECK(e["source"] == "touch" && e["who"].is_null() && e["ch"].is_null()); }
        if (first.count("alarm.raised")) { const json& e = first["alarm.raised"]; CHECK(e["source"] == "core" && e["ch"] == 2 && e["alarm"]["key"] == "ot:2"); }
        if (first.count("alarm.ack")) CHECK(first["alarm.ack"]["who"] == "Helm-01");
        if (first.count("mark.add")) CHECK(first["mark.add"]["text"] == "时间标记：取样 1");
        // 只要通道 2 的；从某一条往后要；limit 截断时 more + last_id 接着要
        const json e2 = pc({{"cmd", "events"}, {"ch", 2}, {"limit", 500}});
        CHECK(e2["events"].size() >= 3);
        for (auto& e : e2["events"]) CHECK(e["ch"] == 2);
        const long long mid = ev["events"][5]["id"];
        const json p1 = pc({{"cmd", "events"}, {"after_id", mid}, {"limit", 3}});
        CHECK(p1["events"].size() == 3 && p1["events"][0]["id"] == mid + 1 && p1["more"] == true && p1["last_id"] == mid + 3);
        const json p2 = pc({{"cmd", "events"}, {"after_id", p1["last_id"]}, {"limit", 500}});
        CHECK(p2["more"] == false && p2["events"][0]["id"] == mid + 4 && p2["last_id"] == ev["last_id"]);
        CHECK(pc({{"cmd", "events"}, {"after_id", ev["last_id"]}})["events"].empty());
        CHECK(pc({{"cmd", "events"}, {"ch", 3}})["ok"] == false && pc({{"cmd", "events"}, {"after_id", "x"}})["ok"] == false);
        CHECK(pc({{"cmd", "events"}, {"limit", 100000}})["events"].size() <= 500);
        // 只读的命令不记事件（PC 一直在读状态，记了就是一屏的废话）
        const long long before_reads = pc({{"cmd", "events"}, {"limit", 1}})["last_id"];
        pc({{"cmd", "state"}}); pc({{"cmd", "runs.list"}}); pc({{"cmd", "alarm.list"}});
        CHECK(pc({{"cmd", "events"}, {"limit", 1}})["last_id"] == before_reads);
        // 内存里只留最近 2000 条：灌 2100 条进去，重启以后从头要，得从盘上读
        for (int i = 0; i < 2100; i++) local({{"cmd", "mark.add"}, {"ch", 2}, {"text", "批量 " + std::to_string(i)}});
        last_event_before_restart = pc({{"cmd", "events"}, {"limit", 1}})["last_id"];
        CHECK(last_event_before_restart > 2100);
    }
    // 断电时写了半行：补一截垃圾在最新那个文件末尾，开机不许出事、新的一行不许粘在它上面
    {
        fs::path newest;
        for (auto& f : fs::directory_iterator(fs::u8path(dir) / "events")) if (newest.empty() || f.path() > newest) newest = f.path();
        std::ofstream(newest, std::ios::app | std::ios::binary) << "{\"id\":99999999,\"t\":\"20";
        std::ofstream(fs::u8path(dir) / "alarms.jsonl", std::ios::app | std::ios::binary) << "{\"op\":\"ack\",\"id\":";
    }
    // ── 重启 ──
    {
        SimHardware sim;
        CoreApp app(sim, sim, dir, gains);
        auto run = [&](double s) { for (int i = 0; i < s * 2; i++) { app.tick(); sim.advance(0.5); } };
        auto local = [&](const json& q) { return json::parse(app.handle(q.dump(), false)); };
        auto pc = [&](const json& q) { return json::parse(app.handle(q.dump(), true, "10.0.0.9")); };
        // 名字还在
        CHECK(pc({{"cmd", "hello"}})["name"] == "结晶站 A-3" && AppSettings::load(dir).device_name == "结晶站 A-3");
        // 事件：id 接着往下数，不回头
        CHECK(pc({{"cmd", "events"}, {"limit", 1}})["last_id"] == last_event_before_restart);
        CHECK(local({{"cmd", "mark.add"}, {"ch", 1}, {"text", "重启以后"}})["ok"] == true);
        const json tail = pc({{"cmd", "events"}, {"limit", 1}});
        CHECK(tail["events"].size() == 1 && tail["events"][0]["id"] == last_event_before_restart + 1 && tail["events"][0]["text"] == "时间标记：重启以后");
        // 从头要：最早的那些早就不在内存里了，要从盘上读
        const json from0 = pc({{"cmd", "events"}, {"after_id", 0}, {"limit", 5}});
        CHECK(from0["events"].size() == 5 && from0["events"][0]["id"] == 1 && from0["events"][0]["kind"] == "sys.set_name" && from0["more"] == true && from0["last_id"] == 5);
        // 一页一页地从头翻到尾：一条不少、不重复，最后 more = false
        {
            long long after = 0, count = 0, prev = 0; bool ok = true;
            for (int guard = 0; guard < 100; guard++) {
                const json pg = pc({{"cmd", "events"}, {"after_id", after}, {"limit", 500}});
                for (auto& e : pg["events"]) { ok &= e["id"].get<long long>() == prev + 1; prev = e["id"]; count++; }
                after = pg["last_id"];
                if (pg["more"] == false) break;
            }
            CHECK(ok && count == last_event_before_restart + 1 && after == last_event_before_restart + 1);
        }
        // 只要通道 1 的最新几条：内存里够数
        const json c1 = pc({{"cmd", "events"}, {"ch", 1}, {"limit", 3}});
        CHECK(c1["events"].size() == 3 && c1["events"][2]["text"] == "时间标记：重启以后");
        // 报警：没确认的那条还在、还弹（alarms_unacked = 1），id 接着往下发
        run(2);
        CHECK(local({{"cmd", "state"}})["alarms_unacked"] == 1);
        json al = pc({{"cmd", "alarm.list"}});
        CHECK(al["alarms"].size() == 3);
        json open;
        for (auto& a : al["alarms"]) if (a["acked"] == false) open = a;
        CHECK(open.is_object() && open["id"] == alarm_id_before_restart && open["key"] == "ot:2" && open["cleared"] == true && open["t"].get<double>() <= 0.0);
        CHECK(pc({{"cmd", "alarm.list"}, {"history", true}})["alarms"].size() == 3);
        CHECK(local({{"cmd", "limits.set"}, {"ch", 1}, {"tr_max", 10}})["ok"] == true);
        CHECK(local({{"cmd", "temp.start"}, {"ch", 1}, {"mode", "reactor"}, {"target", 30}})["ok"] == true);
        run(2);
        int newest = 0;
        const json al2 = pc({{"cmd", "alarm.list"}});
        for (auto& a : al2["alarms"]) if (a["key"] == "ot:1") newest = a["id"];
        CHECK(newest == alarm_id_before_restart + 1);
        CHECK(local({{"cmd", "alarm.ack"}})["acked"].size() == 2);
        // 那一炉的文件重启以后照样能拿
        CHECK(pc({{"cmd", "runs.files"}, {"run", run_id}})["files"].size() == 3);
    }
    // ── 走真的 TCP：一次 256 KiB 的块（base64 以后三十多万字节一行）要能完整地传过去 ──
    {
        SimHardware sim;
        CoreApp app(sim, sim, dir, gains);
        // 造一个够大的采样文件
        {
            std::ofstream o(fs::u8path(dir) / "runs" / fs::u8path(run_id) / "samples.csv", std::ios::app | std::ios::binary);
            for (int i = 0; i < 6000; i++) o << i << ",25.000,25.000,25.00,25.000,25.000,0.00,H,0,0,7.00,0.00,0\n";
        }
        TcpServer srv(0, [&](const std::string& line, bool, const std::string& from) { return app.handle(line, true, from); });
        std::string err;
        CHECK(srv.start(&err));
        TcpClient cli;
        CHECK(cli.connect("127.0.0.1", srv.port()));
        const std::string disk = slurp(fs::u8path(dir) / "runs" / fs::u8path(run_id) / "samples.csv");
        CHECK(disk.size() > 262144);
        std::string got, reply;
        long long off = 0;
        for (int guard = 0; guard < 100; guard++) {
            CHECK(cli.request(json({{"cmd", "runs.read"}, {"run", run_id}, {"file", "samples.csv"}, {"offset", off}, {"length", 262144}, {"id", guard}}).dump(), reply, 5000));
            const json rd = json::parse(reply, nullptr, false);
            CHECK(!rd.is_discarded() && rd["ok"] == true && rd["id"] == guard);
            if (rd.is_discarded() || rd["ok"] != true) break;
            got += b64d(rd["data"].get<std::string>());
            off = static_cast<long long>(got.size());
            if (rd["eof"] == true) break;
        }
        CHECK(got == disk);
        cli.close();
        srv.stop();
    }
    fs::remove_all(base, ec);
    std::printf(fails ? "\n%d 项失败\n" : "PC 端要的那几样：全部通过\n", fails);
    return fails ? 1 : 0;
}
