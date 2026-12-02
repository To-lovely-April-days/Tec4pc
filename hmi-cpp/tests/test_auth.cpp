// 账号：触摸屏登录 / 锁屏 / 改密码，PC 工作站管账号，按角色拦命令，事件里记人名。
#include "../core/app/core_app.hpp"
#include "../core/data/user_store.hpp"
#include "../core/sim/sim_hardware.hpp"
#include "../core/util/utf8_file.hpp"
#include "../third_party/nlohmann/json.hpp"
#include <cstdio>
#include <filesystem>
#include <fstream>
using namespace tec;
using json = nlohmann::json;
namespace fs = std::filesystem;
static int fails = 0;
#define CHECK(c) do { if (!(c)) { std::printf("失败 %s:%d  %s\n", __FILE__, __LINE__, #c); fails++; } } while (0)

int main(int argc, char** argv) {
    const std::string table = argc > 1 ? argv[1] : "testdata/gain-table-run1110.csv";
    std::error_code ec;
    const fs::path base = fs::temp_directory_path() / "tec_auth_test_run";
    fs::remove_all(base, ec);
    fs::create_directories(base, ec);
    const std::string gains = (base / "gains.csv").u8string();
    fs::copy_file(fs_path(table), fs_path(gains), fs::copy_options::overwrite_existing);

    // ── 账号本子自己 ──
    {
        UserStore us(base.u8string());
        CHECK(us.list().size() == 1 && us.find("admin") && us.find("admin")->role == "admin" && us.find("admin")->must_change);     // 第一次开机：出厂管理员
        int left = 0; double wait = 0;
        CHECK(us.check("admin", UserStore::kFirstPassword, 100) == LoginResult::Ok);
        CHECK(us.check("admin", "wrong!!", 100, &left) == LoginResult::Wrong && left == 4);
        CHECK(us.check("nobody", "whatever", 100, &left) == LoginResult::Wrong);        // 没有的账号：和密码不对一个回答
        CHECK(us.check("admin", UserStore::kFirstPassword, 100) == LoginResult::Ok);    // 输对一次，前面的错清零
        for (int i = 0; i < 4; i++) CHECK(us.check("admin", "wrong!!", 100) == LoginResult::Wrong);
        CHECK(us.check("admin", "wrong!!", 100, nullptr, &wait) == LoginResult::Locked && wait == UserStore::kLockSeconds);       // 第五次：锁
        CHECK(us.check("admin", UserStore::kFirstPassword, 200) == LoginResult::Locked);                                         // 锁着的时候对的也不行
        CHECK(us.check("admin", UserStore::kFirstPassword, 100 + UserStore::kLockSeconds + 1) == LoginResult::Ok);               // 到点了
        User u; u.id = "zhangwei"; u.name = "张伟"; u.role = "operator";
        CHECK(!us.add(u, "12345").empty());                         // 密码不够 6 位
        CHECK(us.add(u, "abc123").empty() && !us.add(u, "abc123").empty());       // 建成了；同名的不能再建
        { User b = u; b.id = "有 空格"; CHECK(!us.add(b, "abc123").empty()); }
        const bool yes = true;
        CHECK(!us.update("admin", nullptr, nullptr, &yes).empty());          // 最后一个管理员不能停用
        const std::string op = "operator";
        CHECK(!us.update("admin", nullptr, &op, nullptr).empty());           // 也不能降成操作员
        CHECK(us.update("zhangwei", nullptr, nullptr, &yes).empty());
        CHECK(us.check("zhangwei", "abc123", 100) == LoginResult::Disabled);
        // 存盘里没有密码原文
        std::ifstream in(base / "users.json"); const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        CHECK(text.find("abc123") == std::string::npos && text.find(UserStore::kFirstPassword) == std::string::npos && text.find("zhangwei") != std::string::npos);
    }
    { UserStore again(base.u8string()); CHECK(again.list().size() == 2 && again.find("zhangwei")->disabled); }      // 重开还在
    fs::remove(base / "users.json", ec);

    // ── 整条链路 ──
    SimHardware sim;
    CoreApp app(sim, sim, base.u8string(), gains);
    auto local = [&](const json& q) { return json::parse(app.handle(q.dump(), false)); };
    auto pc = [&](const json& q) { return json::parse(app.handle(q.dump(), true, "10.0.0.8")); };
    auto last_event = [&]() { const json e = local({{"cmd", "events"}, {"limit", 1}})["events"]; return e.empty() ? json::object() : e.back(); };
    const json admin_auth = {{"id", "admin"}, {"password", "Admin#2026"}};

    // 没开「要登录」：和原来一样，不登录直接能下命令（原来那几百条测试靠的就是这个）
    CHECK(local({{"cmd", "stir.set"}, {"ch", 1}, {"rpm", 0}})["ok"] == true);
    CHECK(local({{"cmd", "state"}})["auth"]["required"] == false);

    app.require_login(true);
    CHECK(local({{"cmd", "state"}})["auth"]["required"] == true && local({{"cmd", "state"}})["auth"]["user"].is_null());
    // 没登录：能看、能确认报警、能换语言；别的不行
    CHECK(local({{"cmd", "seq.get"}, {"ch", 1}})["ok"] == true);
    CHECK(local({{"cmd", "alarm.ack"}})["ok"] == true);
    CHECK(local({{"cmd", "settings.set"}, {"ui_lang", "en"}})["ok"] == true);
    CHECK(local({{"cmd", "stir.set"}, {"ch", 1}, {"rpm", 100}})["error_t"] == "先登录才能操作");
    CHECK(local({{"cmd", "net.wifi"}, {"on", false}})["error_t"] == "先登录才能操作");          // 不拿锁的那一处也管住了
    // 主程序自己下的（退出前停机）不拦
    CHECK(json::parse(app.handle("{\"cmd\":\"temp.stop\",\"ch\":1}", false, "core"))["ok"] == true);
    // PC 下命令不在这儿拦（工作站有它自己的登录）
    CHECK(pc({{"cmd", "stir.set"}, {"ch", 1}, {"rpm", 0}})["ok"] == true);
    CHECK(pc({{"cmd", "auth.login"}, {"id", "admin"}, {"password", UserStore::kFirstPassword}})["ok"] == false);     // 登录只在屏上做

    // 登录：不对的说不出是账号错还是密码错
    json r = local({{"cmd", "auth.login"}, {"id", "admin"}, {"password", "nope!!"}});
    CHECK(r["ok"] == false && r["error_t"] == "账号或密码不对，还能试 {0} 次" && r["error_args"][0] == "4");
    CHECK(local({{"cmd", "auth.login"}, {"id", "ghost"}, {"password", "nope!!"}})["error_t"] == "账号或密码不对，还能试 {0} 次");
    CHECK(last_event()["kind"] == "auth.fail" && last_event()["text"].get<std::string>().find("ghost") != std::string::npos);
    r = local({{"cmd", "auth.login"}, {"id", "admin"}, {"password", UserStore::kFirstPassword}});
    CHECK(r["ok"] == true && r["auth"]["user"]["id"] == "admin" && r["auth"]["user"]["must_change"] == true);
    CHECK(last_event()["kind"] == "auth.login" && last_event()["who"] == "管理员" && last_event()["source"] == "touch");
    // 初始密码没改之前什么都不能做
    CHECK(local({{"cmd", "stir.set"}, {"ch", 1}, {"rpm", 100}})["error_t"] == "先把初始密码改掉才能操作");
    CHECK(local({{"cmd", "auth.passwd"}, {"old", "nope!!"}, {"new", "Admin#2026"}})["ok"] == false);
    CHECK(local({{"cmd", "auth.passwd"}, {"old", UserStore::kFirstPassword}, {"new", "12345"}})["error_t"] == "密码至少要 6 位");
    CHECK(local({{"cmd", "auth.passwd"}, {"old", UserStore::kFirstPassword}, {"new", UserStore::kFirstPassword}})["ok"] == false);
    r = local({{"cmd", "auth.passwd"}, {"old", UserStore::kFirstPassword}, {"new", "Admin#2026"}});
    CHECK(r["ok"] == true && r["auth"]["user"]["must_change"] == false);
    // 管理员：都能做；事件里记的是人名
    CHECK(local({{"cmd", "lamp.set"}, {"ch", 1}, {"on", true}})["ok"] == true);
    CHECK(last_event()["kind"] == "lamp.set" && last_event()["who"] == "管理员" && last_event()["source"] == "touch");
    CHECK(local({{"cmd", "limits.set"}, {"ch", 1}, {"tr_max", 150.0}})["ok"] == true);

    // PC 管账号：每一条自己带管理员的账号密码
    CHECK(pc({{"cmd", "user.list"}})["ok"] == false);
    CHECK(pc({{"cmd", "user.list"}, {"auth", {{"id", "admin"}, {"password", "wrong!"}}}})["error_t"] == "管理员的账号或密码不对");
    CHECK(pc({{"cmd", "hello"}, {"name", "实验室电脑"}})["ok"] == true);
    r = pc({{"cmd", "user.add"}, {"auth", admin_auth}, {"id", "zhangwei"}, {"name", "张伟"}, {"role", "operator"}, {"password", "zw-first"}});
    CHECK(r["ok"] == true);
    CHECK(last_event()["kind"] == "user.add" && last_event()["source"] == "pc" && last_event()["who"] == "实验室电脑 / 管理员");
    // PC 每条请求都带数字的请求编号 id：账号名放在 user 里，不能被它顶掉
    r = pc({{"cmd", "user.add"}, {"auth", admin_auth}, {"id", 41}, {"user", "zhanghui"}, {"name", "张辉"}, {"role", "admin"}, {"password", "zh-first"}});
    CHECK(r["ok"] == true);
    CHECK(pc({{"cmd", "user.set"}, {"auth", admin_auth}, {"id", 42}, {"user", "zhanghui"}, {"name", "张辉辉"}})["ok"] == true);
    CHECK(pc({{"cmd", "user.reset"}, {"auth", admin_auth}, {"id", 43}, {"user", "zhanghui"}, {"password", "zh-reset"}})["ok"] == true);
    CHECK(pc({{"cmd", "user.add"}, {"auth", admin_auth}, {"id", 44}, {"name", "没账号名"}, {"password", "x-first"}})["error_t"] == "账号名要 1 到 20 个字符");
    CHECK(pc({{"cmd", "user.set"}, {"auth", admin_auth}, {"user", "zhanghui"}, {"disabled", true}})["ok"] == true);
    CHECK(pc({{"cmd", "user.add"}, {"auth", admin_auth}, {"id", "lina"}, {"name", "李娜"}, {"role", "viewer"}, {"password", "ln-first"}, {"must_change", false}})["ok"] == true);
    r = pc({{"cmd", "user.list"}, {"auth", admin_auth}});
    CHECK(r["ok"] == true && r["users"].size() == 4 && r.dump().find("hash") == std::string::npos && r.dump().find("salt") == std::string::npos);
    // 操作员拿自己的账号管不了账号
    CHECK(pc({{"cmd", "user.list"}, {"auth", {{"id", "zhangwei"}, {"password", "zw-first"}}}})["error_t"] == "这一项要管理员账号才能改");
    // 关了「允许远程控制」，PC 照样能管账号（它管的不是这台设备在干什么）
    CHECK(local({{"cmd", "settings.set"}, {"tcp", {{"allow_remote_control", false}}}})["ok"] == true);
    CHECK(pc({{"cmd", "stir.set"}, {"ch", 1}, {"rpm", 0}})["ok"] == false);
    CHECK(pc({{"cmd", "user.set"}, {"auth", admin_auth}, {"id", "lina"}, {"name", "李娜娜"}})["ok"] == true);
    CHECK(local({{"cmd", "settings.set"}, {"tcp", {{"allow_remote_control", true}}}})["ok"] == true);

    // 换人：张伟直接登上来，管理员被替下去，各记一条
    r = local({{"cmd", "auth.login"}, {"id", "zhangwei"}, {"password", "zw-first"}});
    CHECK(r["ok"] == true && r["auth"]["user"]["name"] == "张伟" && r["auth"]["user"]["must_change"] == true);
    {
        const json ev = local({{"cmd", "events"}, {"limit", 2}})["events"];
        CHECK(ev.size() == 2 && ev[0]["kind"] == "auth.logout" && ev[0]["who"] == "管理员" && ev[1]["kind"] == "auth.login" && ev[1]["who"] == "张伟");
    }
    CHECK(local({{"cmd", "auth.passwd"}, {"old", "zw-first"}, {"new", "zhangwei88"}})["ok"] == true);
    // 操作员：能运行，管理员的那几样不行
    CHECK(local({{"cmd", "lamp.set"}, {"ch", 1}, {"on", false}})["ok"] == true);
    CHECK(last_event()["who"] == "张伟");
    CHECK(local({{"cmd", "seq.load"}, {"ch", 1}, {"steps", json::array({{{"kind", "wait"}, {"minutes", 5}}})}})["ok"] == true);
    for (const json& q : {json{{"cmd", "limits.set"}, {"ch", 1}, {"tr_max", 100.0}}, json{{"cmd", "tune.start"}, {"ch", 1}}, json{{"cmd", "sys.set_name"}, {"name", "x"}},
                          json{{"cmd", "settings.set"}, {"tcp", {{"port", 5021}}}}, json{{"cmd", "net.wifi"}, {"on", false}}, json{{"cmd", "sys.exit"}}})
        CHECK(local(q)["error_t"] == "这一项要管理员账号才能改");
    CHECK(local({{"cmd", "settings.set"}, {"ch", 1}, {"show_ph", false}})["ok"] == true);        // 设备控制页上那两个显示开关，操作员能动
    // 锁屏：人被请出去，之后又是「先登录」
    CHECK(local({{"cmd", "auth.lock"}})["ok"] == true && last_event()["kind"] == "auth.lock" && last_event()["who"] == "张伟");
    CHECK(local({{"cmd", "stir.set"}, {"ch", 1}, {"rpm", 100}})["error_t"] == "先登录才能操作");
    // 只读账号：登得上，不能操作
    CHECK(local({{"cmd", "auth.login"}, {"id", "lina"}, {"password", "ln-first"}})["ok"] == true);
    CHECK(local({{"cmd", "stir.set"}, {"ch", 1}, {"rpm", 100}})["error_t"] == "这个账号只能查看，不能操作");
    CHECK(local({{"cmd", "alarm.ack"}})["ok"] == true);
    // 正登录着的人被 PC 停用 / 重置密码：马上请出去
    CHECK(pc({{"cmd", "user.set"}, {"auth", admin_auth}, {"id", "lina"}, {"disabled", true}})["ok"] == true);
    CHECK(local({{"cmd", "state"}})["auth"]["user"].is_null());
    CHECK(local({{"cmd", "auth.login"}, {"id", "lina"}, {"password", "ln-first"}})["error_t"] == "这个账号已停用，找管理员");
    CHECK(local({{"cmd", "auth.login"}, {"id", "zhangwei"}, {"password", "zhangwei88"}})["ok"] == true);
    CHECK(pc({{"cmd", "user.reset"}, {"auth", admin_auth}, {"id", "zhangwei"}, {"password", "reset-00"}})["ok"] == true);
    CHECK(local({{"cmd", "state"}})["auth"]["user"].is_null());
    CHECK(local({{"cmd", "auth.login"}, {"id", "zhangwei"}, {"password", "zhangwei88"}})["ok"] == false);
    r = local({{"cmd", "auth.login"}, {"id", "zhangwei"}, {"password", "reset-00"}});
    CHECK(r["ok"] == true && r["auth"]["user"]["must_change"] == true);
    // 最后一个管理员停不掉
    CHECK(pc({{"cmd", "user.set"}, {"auth", admin_auth}, {"id", "admin"}, {"disabled", true}})["ok"] == false);
    // PC 输错管理员密码：按这台电脑的地址记，锁的是这台电脑，不是管理员账号（不然局域网里谁都能把触摸屏上的管理员锁住）
    {
        auto pc2 = [&](const json& q) { return json::parse(app.handle(q.dump(), true, "10.0.0.66")); };
        const json bad_admin = {{"id", "admin"}, {"password", "guess!!"}};
        for (int i = 0; i < 4; i++) CHECK(pc2({{"cmd", "user.list"}, {"auth", bad_admin}})["error_t"] == "管理员的账号或密码不对");
        CHECK(last_event()["kind"] == "auth.fail" && last_event()["source"] == "pc" && last_event()["text"].get<std::string>().find("admin") != std::string::npos);
        CHECK(pc2({{"cmd", "user.list"}, {"auth", bad_admin}})["error_t"] == "这台电脑连着输错管理员密码太多次，{0} 分钟后再试");
        CHECK(pc2({{"cmd", "user.list"}, {"auth", admin_auth}})["error_t"] == "这台电脑连着输错管理员密码太多次，{0} 分钟后再试");     // 锁着：对的也不行
        CHECK(pc({{"cmd", "user.list"}, {"auth", admin_auth}})["ok"] == true);                     // 别的电脑不受影响
        CHECK(local({{"cmd", "auth.login"}, {"id", "admin"}, {"password", "Admin#2026"}})["ok"] == true);      // 触摸屏上管理员照样登得上
        // 输对一次，这台电脑前面输错的清零
        for (int i = 0; i < 4; i++) pc({{"cmd", "user.list"}, {"auth", bad_admin}});
        CHECK(pc({{"cmd", "user.list"}, {"auth", admin_auth}})["ok"] == true);
        CHECK(pc({{"cmd", "user.list"}, {"auth", bad_admin}})["error_t"] == "管理员的账号或密码不对");
        CHECK(pc({{"cmd", "user.list"}, {"auth", admin_auth}})["ok"] == true);
        // 停用了的管理员：和密码不对一样回答
        CHECK(pc({{"cmd", "user.add"}, {"auth", admin_auth}, {"id", "boss2"}, {"name", "副管理员"}, {"role", "admin"}, {"password", "boss2-pw"}, {"must_change", false}})["ok"] == true);
        CHECK(pc({{"cmd", "user.set"}, {"auth", admin_auth}, {"id", "boss2"}, {"disabled", true}})["ok"] == true);
        CHECK(pc({{"cmd", "user.list"}, {"auth", {{"id", "boss2"}, {"password", "boss2-pw"}}}})["error_t"] == "管理员的账号或密码不对");
    }

    // 连着输错五次：锁
    CHECK(local({{"cmd", "auth.logout"}})["ok"] == true);
    for (int i = 0; i < 4; i++) local({{"cmd", "auth.login"}, {"id", "zhangwei"}, {"password", "nope!!"}});
    CHECK(local({{"cmd", "auth.login"}, {"id", "zhangwei"}, {"password", "nope!!"}})["error_t"] == "连着输错太多次，{0} 分钟后再试");
    CHECK(local({{"cmd", "auth.login"}, {"id", "zhangwei"}, {"password", "reset-00"}})["ok"] == false);

    fs::remove_all(base, ec);
    std::printf(fails ? "\n%d 项失败\n" : "账号：全部通过\n", fails);
    return fails ? 1 : 0;
}
