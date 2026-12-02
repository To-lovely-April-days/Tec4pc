// 这台设备上的账号：谁能在触摸屏上登录、是什么角色。
//
// 为什么要有：事件日志里「谁做的」原来只分得出「触摸屏」和「哪台 PC」，分不出是哪个人——
// 完整的实验记录（GLP）最该答的那一问答不上（用户 2026-12-01）。
// 账号只在 PC 工作站上建和管（user.* 那几条命令），触摸屏只管登录、锁屏、换人、改自己的密码。
//
// 存盘：<数据目录>/users.json。密码不存原文，存的是「盐 + 反复算两万遍的 SHA-256」：
// 文件被人拷走也读不出密码，要一个一个试，每试一个都得把这两万遍算一次。
// 第一次开机没有这个文件：自动放一个管理员 admin（初始密码见 kFirstPassword），第一次登录必须改密码。
#pragma once
#include <string>
#include <vector>

namespace tec {

struct User {
    std::string id;                 // 账号名：登录时输的就是它。字母、数字、_ . -，定了不能改（记录靠它认人）
    std::string name;               // 姓名：记录里、屏上显示的是它
    std::string role = "operator";  // admin 管理员 / operator 操作员 / viewer 只读
    std::string salt, hash;         // 十六进制
    int iters = 0;
    bool must_change = false;       // 下次登录必须改密码（新建的、被重置过的）
    bool disabled = false;          // 停用。账号不删：以前的记录里写着这个名字
    double created_wall = 0, last_login_wall = 0;
    std::string created_by;
    int fails = 0;                  // 连着输错了几次
    double locked_until_wall = 0;   // 输错太多次，锁到什么时候
};

enum class LoginResult { Ok, Wrong, Locked, Disabled };

class UserStore {
public:
    static constexpr const char* kFirstPassword = "123456";
    static constexpr int kMaxFails = 5;            // 连着输错这么多次就锁
    static constexpr double kLockSeconds = 300;    // 锁多久
    static constexpr size_t kPasswordMin = 6, kPasswordMax = 32;

    explicit UserStore(const std::string& data_dir);
    std::vector<User> list() const { return users_; }
    const User* find(const std::string& id) const;
    // 验密码。Wrong 时 left = 还能试几次；Locked 时 wait_s = 还要等多少秒。
    // 账号不存在也回 Wrong（left 照满的给）：不让人靠试出来的回答知道有哪些账号
    LoginResult check(const std::string& id, const std::string& password, double wall, int* left = nullptr, double* wait_s = nullptr);
    void note_login(const std::string& id, double wall);
    // 下面几条成了返回空串，不成返回一句话（整句，界面拿去查词表）
    std::string add(const User& u, const std::string& password);
    std::string set_password(const std::string& id, const std::string& password, bool must_change);
    std::string update(const std::string& id, const std::string* name, const std::string* role, const bool* disabled);
    static std::string password_problem(const std::string& password);       // 密码合不合规矩；合规是空串
    // 只验密码，什么都不改（不记输错、不看锁没锁）：PC 管账号时用，输错按 PC 的地址记，不算在账号头上。
    // u = 拿锁时抄出来的那一份（没有这个账号给 nullptr，也照算一遍）。不碰本子，能在核心大锁外面调
    static bool matches(const User* u, const std::string& password);
    static bool role_ok(const std::string& role) { return role == "admin" || role == "operator" || role == "viewer"; }

private:
    User* get(const std::string& id);
    int enabled_admins() const;
    bool save() const;
    static void set_hash(User& u, const std::string& password);
    std::string path_;
    std::vector<User> users_;
};

}  // namespace tec
