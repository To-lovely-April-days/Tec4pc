#include "user_store.hpp"
#include "../../third_party/nlohmann/json.hpp"
#include "mbedtls/sha256.h"
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <random>
#ifdef _WIN32
#include <io.h>
#else
#include <unistd.h>
#endif

namespace tec {
using nlohmann::json;
namespace fs = std::filesystem;

namespace {
constexpr int kIters = 20000;

std::string hex(const unsigned char* p, size_t n) {
    static const char* d = "0123456789abcdef";
    std::string s;
    for (size_t i = 0; i < n; i++) { s += d[p[i] >> 4]; s += d[p[i] & 15]; }
    return s;
}
// 盐 + 密码反复算 iters 遍 SHA-256。为什么要反复算：让「一个一个试密码」这件事每试一次都贵
std::string stretch(const std::string& salt, const std::string& password, int iters) {
    unsigned char h[32];
    const std::string first = salt + password;
    mbedtls_sha256(reinterpret_cast<const unsigned char*>(first.data()), first.size(), h, 0);
    std::string buf;
    for (int i = 1; i < iters; i++) {
        buf.assign(reinterpret_cast<const char*>(h), 32);
        buf += salt; buf += password;
        mbedtls_sha256(reinterpret_cast<const unsigned char*>(buf.data()), buf.size(), h, 0);
    }
    return hex(h, 32);
}
std::string new_salt() {
    std::random_device rd;
    unsigned char b[16];
    for (unsigned char& c : b) c = static_cast<unsigned char>(rd());
    return hex(b, sizeof b);
}
// 比两串字不提前跳出：不让「错在第几个字」从用时上漏出去
bool same(const std::string& a, const std::string& b) {
    if (a.size() != b.size()) return false;
    unsigned char d = 0;
    for (size_t i = 0; i < a.size(); i++) d |= static_cast<unsigned char>(a[i] ^ b[i]);
    return d == 0;
}
size_t utf8_len(const std::string& s) { size_t n = 0; for (unsigned char c : s) if ((c & 0xC0) != 0x80) n++; return n; }
double wall_now() { return std::chrono::duration<double>(std::chrono::system_clock::now().time_since_epoch()).count(); }
}  // namespace

void UserStore::set_hash(User& u, const std::string& password) {
    u.salt = new_salt(); u.iters = kIters; u.hash = stretch(u.salt, password, u.iters);
}

UserStore::UserStore(const std::string& data_dir) : path_((fs::u8path(data_dir) / "users.json").u8string()) {
    std::ifstream in(fs::u8path(path_));
    const json j = in ? json::parse(in, nullptr, false) : json();
    // 文件在、可读不出来（写到一半断电之类）：下面会放回出厂管理员并把文件重写。
    // 重写之前把坏的那份留下来，并且说一声——不然现场只看到「又叫我设密码」，查不出是文件坏了还是数据目录换了
    if (in && !(j.is_object() && j.contains("users"))) {
        std::error_code ec;
        fs::path bad = fs::u8path(path_); bad += ".bad";
        fs::copy_file(fs::u8path(path_), bad, fs::copy_options::overwrite_existing, ec);
        std::printf("账号文件读不出来，已放回出厂管理员；坏的那份留在 %s\n", bad.u8string().c_str());
    } else if (!in) {
        std::printf("数据目录里没有账号文件（%s），按第一次开机处理：放一个出厂管理员\n", path_.c_str());
    }
    if (j.is_object() && j.contains("users") && j["users"].is_array()) {
        for (const json& x : j["users"]) {
            if (!x.is_object()) continue;
            User u;
            u.id = x.value("id", ""); u.name = x.value("name", ""); u.role = x.value("role", "operator");
            u.salt = x.value("salt", ""); u.hash = x.value("hash", ""); u.iters = x.value("iters", kIters);
            u.must_change = x.value("must_change", false); u.disabled = x.value("disabled", false);
            u.created_wall = x.value("created", 0.0); u.last_login_wall = x.value("last_login", 0.0); u.created_by = x.value("created_by", "");
            if (!u.id.empty() && role_ok(u.role)) users_.push_back(u);
        }
    }
    // 一个能用的管理员都没有（第一次开机、文件坏了）：放一个出厂的，不然谁也登不上、也没人能建账号
    if (enabled_admins() == 0) {
        User* a = get("admin");
        if (!a) { users_.push_back(User()); a = &users_.back(); a->id = "admin"; a->name = "管理员"; a->created_wall = wall_now(); a->created_by = "出厂"; }
        a->role = "admin"; a->disabled = false; a->must_change = true;
        set_hash(*a, kFirstPassword);
        save();
    }
}

bool UserStore::save() const {
    json a = json::array();
    for (const User& u : users_)
        a.push_back({{"id", u.id}, {"name", u.name}, {"role", u.role}, {"salt", u.salt}, {"hash", u.hash}, {"iters", u.iters}, {"must_change", u.must_change},
                     {"disabled", u.disabled}, {"created", u.created_wall}, {"last_login", u.last_login_wall}, {"created_by", u.created_by}});
    // 先写临时文件再改名：写到一半断电，原来那份还在
    std::error_code ec;
    const fs::path p = fs::u8path(path_);
    fs::create_directories(p.parent_path(), ec);
    fs::path tmp = p; tmp += ".tmp";
    // 换名之前先让系统把临时文件真写到盘上。不这样的话：换名这件事先记进了盘，里面的字还在内存里排队，
    // 这时候拔电，开机看到的是一个名字对、内容是空的或半截的 users.json——读不出来就当成「第一次开机」，
    // 管理员被放回出厂密码、又要人重设一遍（现场 2026-12-02：关机重启之后又叫重设管理员密码）
    {
        const std::string text = json{{"users", a}}.dump(2);
#ifdef _WIN32
        std::FILE* f = _wfopen(tmp.c_str(), L"wb");
#else
        std::FILE* f = std::fopen(tmp.c_str(), "wb");
#endif
        if (!f) return false;
        bool ok = std::fwrite(text.data(), 1, text.size(), f) == text.size() && std::fflush(f) == 0;
#ifdef _WIN32
        ok = ok && _commit(_fileno(f)) == 0;
#else
        ok = ok && fsync(fileno(f)) == 0;
#endif
        std::fclose(f);
        if (!ok) return false;
    }
    fs::rename(tmp, p, ec);
    return !ec;
}

User* UserStore::get(const std::string& id) { for (User& u : users_) if (u.id == id) return &u; return nullptr; }
const User* UserStore::find(const std::string& id) const { for (const User& u : users_) if (u.id == id) return &u; return nullptr; }
int UserStore::enabled_admins() const { int n = 0; for (const User& u : users_) if (u.role == "admin" && !u.disabled) n++; return n; }

LoginResult UserStore::check(const std::string& id, const std::string& password, double wall, int* left, double* wait_s) {
    User* u = get(id);
    if (!u) {
        stretch("0000000000000000", password, kIters);      // 没有这个账号也照算一遍：不让「回答得快」说明账号不存在
        if (left) *left = kMaxFails - 1;
        return LoginResult::Wrong;
    }
    if (u->locked_until_wall > wall) { if (wait_s) *wait_s = u->locked_until_wall - wall; return LoginResult::Locked; }
    if (same(stretch(u->salt, password, u->iters), u->hash)) {
        u->fails = 0; u->locked_until_wall = 0;
        return u->disabled ? LoginResult::Disabled : LoginResult::Ok;       // 密码对了才告诉他「停用了」：不对的人什么都问不出来
    }
    if (++u->fails >= kMaxFails) {
        u->fails = 0; u->locked_until_wall = wall + kLockSeconds;
        if (wait_s) *wait_s = kLockSeconds;
        return LoginResult::Locked;
    }
    if (left) *left = kMaxFails - u->fails;
    return LoginResult::Wrong;
}

bool UserStore::matches(const User* u, const std::string& password) {
    if (!u) { stretch("0000000000000000", password, kIters); return false; }
    return same(stretch(u->salt, password, u->iters), u->hash);
}

void UserStore::note_login(const std::string& id, double wall) { if (User* u = get(id)) { u->last_login_wall = wall; save(); } }

std::string UserStore::password_problem(const std::string& password) {
    const size_t n = utf8_len(password);
    if (n < kPasswordMin) return "密码至少要 6 位";
    if (n > kPasswordMax) return "密码最多 32 位";
    return "";
}

std::string UserStore::add(const User& in, const std::string& password) {
    if (in.id.empty() || in.id.size() > 20) return "账号名要 1 到 20 个字符";
    for (char c : in.id) if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '.' || c == '-')) return "账号名只能用字母、数字和 _ . -";
    if (get(in.id)) return "这个账号名已经有了";
    if (in.name.empty() || utf8_len(in.name) > 16) return "姓名要 1 到 16 个字";
    if (!role_ok(in.role)) return "角色只能是管理员、操作员或只读";
    const std::string bad = password_problem(password);
    if (!bad.empty()) return bad;
    User u = in;
    u.fails = 0; u.locked_until_wall = 0; u.last_login_wall = 0; u.disabled = false;
    if (u.created_wall <= 0) u.created_wall = wall_now();
    set_hash(u, password);
    users_.push_back(u);
    return save() ? "" : "账号没存进去";
}

std::string UserStore::set_password(const std::string& id, const std::string& password, bool must_change) {
    User* u = get(id);
    if (!u) return "没有这个账号";
    const std::string bad = password_problem(password);
    if (!bad.empty()) return bad;
    set_hash(*u, password);
    u->must_change = must_change; u->fails = 0; u->locked_until_wall = 0;
    return save() ? "" : "账号没存进去";
}

std::string UserStore::update(const std::string& id, const std::string* name, const std::string* role, const bool* disabled) {
    User* u = get(id);
    if (!u) return "没有这个账号";
    if (name && (name->empty() || utf8_len(*name) > 16)) return "姓名要 1 到 16 个字";
    if (role && !role_ok(*role)) return "角色只能是管理员、操作员或只读";
    // 最后一个能用的管理员不能停用、也不能降成别的角色：那以后就没人能管账号了
    const bool loses_admin = u->role == "admin" && !u->disabled && ((role && *role != "admin") || (disabled && *disabled));
    if (loses_admin && enabled_admins() <= 1) return "这是最后一个管理员，不能停用也不能改成别的角色";
    if (name) u->name = *name;
    if (role) u->role = *role;
    if (disabled) u->disabled = *disabled;
    return save() ? "" : "账号没存进去";
}

}  // namespace tec
