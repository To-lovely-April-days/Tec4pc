// CoreApp 里管账号的那几条命令。单独放一个文件，只是为了不让 core_app.cpp 再长下去。
//
//   触摸屏登录用的（只收本机的）：
//     auth.login id password      auth.logout      auth.lock（锁屏：和注销一样把人请出去，只是记录里写的是「锁屏」）
//     auth.passwd old new         改自己的密码（登录着的那个人）
//     auth.status                 只读：要不要登录、现在登录着谁（state 里也带着同一项）
//   PC 工作站管账号用的（每一条都带 "auth":{"id":"…","password":"…"}，必须是一个没停用的管理员）：
//     user.list      user.add user name role password [must_change]
//     user.set user [name] [role] [disabled]      user.reset user password（重置密码，下次登录必须改）
//     （user = 账号名；老写法放在 id 里也还认，但 id 是请求编号，PC 别这么发）
//
// 为什么 user.* 每条自己带账号密码，而不是「PC 先登录、之后一直算数」：核心认 PC 只认得到地址，
// 连接断了它不知道——登录状态挂在地址上，换一台同地址的机器接上来就白捡一个管理员。每条自己带，就没有这回事。
// 密码走的是加密的那条线（PC 过来的连接是 TLS），本机的不出这台机器。
#include "core_app.hpp"
#include "../../third_party/nlohmann/json.hpp"
#include <chrono>
#include <cmath>
#include <cstdio>
#include <optional>

namespace tec {
using nlohmann::json;

namespace {
json fail(const Text& why) {
    json r = {{"ok", false}, {"error", why.filled()}, {"error_t", why.t}};
    r["error_args"] = json::array();
    for (const std::string& v : why.args) r["error_args"].push_back(v);
    return r;
}
json fail(const std::string& why) { return fail(Text{why, {}}); }
double wall_now() { return std::chrono::duration<double>(std::chrono::system_clock::now().time_since_epoch()).count(); }
std::string str(const json& q, const char* k) { return q.contains(k) && q[k].is_string() ? q[k].get<std::string>() : std::string(); }
const char* role_name(const std::string& r) { return r == "admin" ? "管理员" : r == "viewer" ? "只读" : "操作员"; }
json user_json(const User& u) {
    return {{"id", u.id}, {"name", u.name}, {"role", u.role}, {"must_change", u.must_change}, {"disabled", u.disabled},
            {"created", u.created_wall}, {"last_login", u.last_login_wall}, {"created_by", u.created_by}};
}
}  // namespace

CoreApp::AdminCheck CoreApp::pc_admin_check(const json& q, const std::string& from) {
    const json a = q.contains("auth") && q["auth"].is_object() ? q["auth"] : json::object();
    const std::string id = str(a, "id"), pw = str(a, "password");
    AdminCheck out; out.tried = id;
    auto locked = [&](double wait_s) { return compose("这台电脑连着输错管理员密码太多次，{0} 分钟后再试", {val(std::to_string(static_cast<int>(std::ceil(wait_s / 60.0))))}); };
    std::optional<User> u;
    {
        std::lock_guard<std::mutex> g(m_);
        const double now = wall_now();
        const PcFails& f = pc_fails_[from];
        if (f.until > now) { out.why = locked(f.until - now); return out; }       // 锁着：连哈希都不算，刷再多条也不费事
        if (const User* p = users_->find(id)) u = *p;
    }
    const bool good = UserStore::matches(u ? &*u : nullptr, pw);           // 两万遍哈希：在锁外面算
    std::lock_guard<std::mutex> g(m_);
    const double now = wall_now();
    PcFails& f = pc_fails_[from];
    if (!good) {
        if (++f.n >= UserStore::kMaxFails) { f = PcFails{0, now + UserStore::kLockSeconds}; out.why = locked(UserStore::kLockSeconds); }
        else out.why = Text{"管理员的账号或密码不对", {}};
        return out;
    }
    f = PcFails{};
    if (u->disabled) { out.why = Text{"管理员的账号或密码不对", {}}; return out; }       // 停用了的和不对一样回答
    if (u->role != "admin") { out.why = Text{"这一项要管理员账号才能改", {}}; return out; }
    out.ok = true; out.admin = *u;
    return out;
}

json CoreApp::handle_auth(const std::string& cmd, const json& q, bool remote, const std::string& from, const AdminCheck* pre) {
    const double now = wall_now();
    if (cmd == "auth.status") { json r = {{"ok", true}}; r["auth"] = auth_json(); return r; }

    // ── 触摸屏登录 ──
    if (cmd.rfind("auth.", 0) == 0) {
        if (remote) return fail("登录、注销只在触摸屏上做");
        if (cmd == "auth.login") {
            const std::string id = str(q, "id");
            int left = 0; double wait_s = 0;
            const LoginResult res = users_->check(id, str(q, "password"), now, &left, &wait_s);
            if (res != LoginResult::Ok) {
                // 没登上也记一笔：有人在试密码这件事，事后要查得到。记的是他输的账号名，不记密码
                log_event(-1, "touch", "", "auth.fail", "登录没成功：输的账号是「" + id + "」");
                if (res == LoginResult::Locked) return fail(compose("连着输错太多次，{0} 分钟后再试", {val(std::to_string(static_cast<int>(std::ceil(wait_s / 60.0))))}));
                if (res == LoginResult::Disabled) return fail("这个账号已停用，找管理员");
                return fail(compose("账号或密码不对，还能试 {0} 次", {val(std::to_string(left))}));
            }
            // 上一个人还登着就直接换成这一个（「换人」）：先替他记一条注销，记录里两个人的起止才接得上
            if (const User* was = op()) if (was->id != id) log_event(-1, "touch", was->name, "auth.logout", "注销（换人）");
            op_id_ = id;
            users_->note_login(id, now);
            const User* u = op();
            log_event(-1, "touch", u->name, "auth.login", std::string("登录（") + role_name(u->role) + "）");
            json r = {{"ok", true}}; r["auth"] = auth_json();
            return r;
        }
        if (cmd == "auth.logout" || cmd == "auth.lock") {
            if (const User* u = op()) log_event(-1, "touch", u->name, cmd, cmd == "auth.lock" ? (q.value("auto", false) ? "没人操作，自动锁屏" : "锁屏") : "注销");
            op_id_.clear();
            return {{"ok", true}};
        }
        if (cmd == "auth.passwd") {
            const User* u = op();
            if (!u) return fail("先登录才能改密码");
            const std::string id = u->id, name = u->name;
            int left = 0; double wait_s = 0;
            const LoginResult res = users_->check(id, str(q, "old"), now, &left, &wait_s);
            if (res == LoginResult::Locked) { op_id_.clear(); return fail(compose("连着输错太多次，{0} 分钟后再试", {val(std::to_string(static_cast<int>(std::ceil(wait_s / 60.0))))})); }
            if (res != LoginResult::Ok) return fail(compose("原来的密码不对，还能试 {0} 次", {val(std::to_string(left))}));
            if (str(q, "new") == str(q, "old")) return fail("新密码不能和原来的一样");
            const std::string bad = users_->set_password(id, str(q, "new"), false);
            if (!bad.empty()) return fail(bad);
            log_event(-1, "touch", name, "auth.passwd", "改了自己的密码");
            json r = {{"ok", true}}; r["auth"] = auth_json();
            return r;
        }
        return fail(compose("不认识的命令：{0}", {val(cmd)}));
    }

    // ── PC 工作站管账号 ──
    // PC 来的：管理员密码已经在锁外面验过了（pc_admin_check）；没验过的（触摸屏本机发的）照原来的走
    const User* adm = nullptr;
    if (remote) {
        if (!pre) return fail("管理员的账号或密码不对");
        if (!pre->ok) {
            // 没验过也记一笔：有人在 PC 上试管理员密码，事后要查得到。记输的账号名，不记密码
            log_event(-1, "pc", who_of(true, from), "auth.fail", "PC 管账号时管理员密码没对上：输的账号是「" + pre->tried + "」");
            return fail(pre->why);
        }
        adm = users_->find(pre->admin.id);
        if (!adm || adm->disabled || adm->role != "admin") return fail("管理员的账号或密码不对");     // 验完到拿锁之间被停用、降级了
    } else {
        const json a = q.contains("auth") && q["auth"].is_object() ? q["auth"] : json::object();
        const std::string admin_id = str(a, "id");
        int left = 0; double wait_s = 0;
        const LoginResult res = users_->check(admin_id, str(a, "password"), now, &left, &wait_s);
        adm = users_->find(admin_id);
        if (res == LoginResult::Locked) return fail(compose("连着输错太多次，{0} 分钟后再试", {val(std::to_string(static_cast<int>(std::ceil(wait_s / 60.0))))}));
        if (res != LoginResult::Ok || !adm) return fail("管理员的账号或密码不对");
        if (adm->role != "admin") return fail("这一项要管理员账号才能改");
    }
    // 记录里「谁做的」：哪台 PC（它报的名字或地址）上的哪个管理员
    const std::string src = remote ? "pc" : "touch";
    const std::string who = (remote ? who_of(true, from) + " / " : std::string()) + adm->name;

    if (cmd == "user.list") {
        json r = {{"ok", true}, {"users", json::array()}};
        for (const User& u : users_->list()) r["users"].push_back(user_json(u));
        return r;
    }
    // 账号名放在 "user"。以前放在 "id"，可 "id" 同时是「请求编号」（应答原样带回）：PC 每条请求都带一个数字 id，
    // 把账号名顶掉了，user.add 回「账号名要 1 到 20 个字符」。老写法（"id" 是字符串）还认，给老版本的 PC 用
    const std::string id = q.contains("user") ? str(q, "user") : str(q, "id");
    if (cmd == "user.add") {
        User u; u.id = id; u.name = str(q, "name"); u.role = q.contains("role") ? str(q, "role") : "operator";
        u.must_change = q.value("must_change", true); u.created_by = adm->id; u.created_wall = now;
        const std::string bad = users_->add(u, str(q, "password"));
        if (!bad.empty()) return fail(bad);
        log_event(-1, src, who, "user.add", "新建账号「" + u.name + "」（" + u.id + "，" + role_name(u.role) + "）");
        return {{"ok", true}};
    }
    const User* tgt = users_->find(id);
    if (!tgt) return fail("没有这个账号");
    const std::string tname = tgt->name;
    if (cmd == "user.reset") {
        const std::string bad = users_->set_password(id, str(q, "password"), true);
        if (!bad.empty()) return fail(bad);
        if (op_id_ == id) op_id_.clear();           // 正登录着的人被重置了密码：请出去，拿新密码重新进
        log_event(-1, src, who, "user.reset", "重置了「" + tname + "」（" + id + "）的密码");
        return {{"ok", true}};
    }
    if (cmd == "user.set") {
        const bool has_name = q.contains("name") && q["name"].is_string(), has_role = q.contains("role") && q["role"].is_string(), has_dis = q.contains("disabled") && q["disabled"].is_boolean();
        const std::string name = str(q, "name"), role = str(q, "role");
        const bool dis = has_dis && q["disabled"].get<bool>();
        const std::string was_role = tgt->role; const bool was_dis = tgt->disabled;
        const std::string bad = users_->update(id, has_name ? &name : nullptr, has_role ? &role : nullptr, has_dis ? &dis : nullptr);
        if (!bad.empty()) return fail(bad);
        std::string what;
        auto add = [&](const std::string& s) { what += (what.empty() ? "" : "，") + s; };
        if (has_name && name != tname) add("姓名改为「" + name + "」");
        if (has_role && role != was_role) add(std::string("角色从") + role_name(was_role) + "改为" + role_name(role));
        if (has_dis && dis != was_dis) add(dis ? "停用" : "重新启用");
        if (has_dis && dis && op_id_ == id) op_id_.clear();       // 正登录着的人被停用了：马上请出去
        if (!what.empty()) log_event(-1, src, who, "user.set", "账号「" + tname + "」（" + id + "）：" + what);
        return {{"ok", true}};
    }
    return fail(compose("不认识的命令：{0}", {val(cmd)}));
}

}  // namespace tec
