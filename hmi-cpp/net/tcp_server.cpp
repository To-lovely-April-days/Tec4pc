#include "tcp_server.hpp"
#include <chrono>
#include <cstring>
#include <cstdio>
#include <cstdlib>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
typedef SOCKET sock_t;
static void sock_close(long long s) { closesocket(static_cast<SOCKET>(s)); }
static void net_init() { static bool done = false; if (!done) { WSADATA w; WSAStartup(MAKEWORD(2, 2), &w); done = true; } }
#else
#include <arpa/inet.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <fcntl.h>
#include <unistd.h>
typedef int sock_t;
static void sock_close(long long s) { ::close(static_cast<int>(s)); }
static void net_init() {}
#endif
// 「对方已经断开时别发信号把程序弄死」这个标志只有 Linux 有；Windows 和 macOS 上没有这个名字，当 0 用
// （Windows 上发失败只是返回错误，不会弄死程序；macOS 用下面的 SO_NOSIGPIPE）
#ifndef MSG_NOSIGNAL
#define MSG_NOSIGNAL 0
#endif

namespace tec {

namespace {
long long now_ms() { return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count(); }
// 等这个套接字可读，最多等 ms 毫秒。返回 1 可读 / 0 超时 / −1 出错
int wait_readable(long long s, int ms) {
    fd_set fds; FD_ZERO(&fds); FD_SET(static_cast<sock_t>(s), &fds);
    timeval tv; tv.tv_sec = ms / 1000; tv.tv_usec = (ms % 1000) * 1000;
    return select(static_cast<int>(s) + 1, &fds, nullptr, nullptr, &tv);
}
bool send_all(long long s, const std::string& data) {
    size_t off = 0;
    while (off < data.size()) {
        const auto n = send(static_cast<sock_t>(s), data.data() + off, static_cast<int>(data.size() - off), MSG_NOSIGNAL);
        if (n <= 0) return false;
        off += static_cast<size_t>(n);
    }
    return true;
}
// 明文连接：Stream 的最普通那一种，直接对着套接字收发
struct PlainStream : Stream {
    explicit PlainStream(long long s) : s_(s) {}
    int read(char* buf, size_t n) override {
        const auto r = recv(static_cast<sock_t>(s_), buf, static_cast<int>(n), 0);
        return r > 0 ? static_cast<int>(r) : -1;        // 0 = 对方关了，这里也当断了
    }
    bool write(const char* data, size_t n) override { return send_all(s_, std::string(data, n)); }
    long long s_;
};
}  // namespace

TcpServer::TcpServer(int port, Handler h, int idle_timeout_s) : port_(port), idle_timeout_s_(idle_timeout_s), handler_(std::move(h)) {}
TcpServer::~TcpServer() { stop(); }

bool TcpServer::start(std::string* error) {
    net_init();
    const sock_t s = socket(AF_INET, SOCK_STREAM, 0);
    int yes = 1;
    setsockopt(s, SOL_SOCKET, SO_REUSEADDR, reinterpret_cast<const char*>(&yes), sizeof yes);
#ifdef SO_NOSIGPIPE
    setsockopt(s, SOL_SOCKET, SO_NOSIGPIPE, reinterpret_cast<const char*>(&yes), sizeof yes);
#endif
    sockaddr_in a{};
    a.sin_family = AF_INET; a.sin_addr.s_addr = htonl(INADDR_ANY); a.sin_port = htons(static_cast<unsigned short>(port_));
    if (bind(s, reinterpret_cast<sockaddr*>(&a), sizeof a) != 0 || listen(s, 8) != 0) {
        if (error) *error = "端口 " + std::to_string(port_) + " 开不了监听（多半是被别的程序占着）";
        sock_close(s);
        return false;
    }
    if (port_ == 0) { socklen_t len = sizeof a; getsockname(s, reinterpret_cast<sockaddr*>(&a), &len); port_ = ntohs(a.sin_port); }   // 端口给 0 = 让系统挑一个（测试用）
    listen_ = s;
    quit_ = false;
    accept_thread_ = std::thread([this] { accept_loop(); });
    return true;
}

void TcpServer::stop() {
    if (quit_.exchange(true)) return;
    if (listen_ >= 0) { sock_close(listen_); listen_ = -1; }
    if (accept_thread_.joinable()) accept_thread_.join();
    std::vector<std::thread> ths;
    { std::lock_guard<std::mutex> g(m_); for (auto& sl : slots_) { if (sl.used && sl.sock >= 0) sock_close(sl.sock); if (sl.th.joinable()) ths.push_back(std::move(sl.th)); } }
    for (auto& t : ths) t.join();
}

std::vector<ClientInfo> TcpServer::clients() const {
    std::lock_guard<std::mutex> g(m_);
    std::vector<ClientInfo> out;
    for (auto& sl : slots_) if (sl.used) { ClientInfo c = sl.info; c.connected_s = (now_ms() - sl.t0) / 1000.0; out.push_back(c); }
    return out;
}

void TcpServer::accept_loop() {
    while (!quit_) {
        if (wait_readable(listen_, 200) <= 0) continue;
        sockaddr_in a{}; socklen_t len = sizeof a;
        const sock_t c = accept(static_cast<sock_t>(listen_), reinterpret_cast<sockaddr*>(&a), &len);
        if (static_cast<long long>(c) < 0) continue;
        int yes = 1;
        setsockopt(c, IPPROTO_TCP, TCP_NODELAY, reinterpret_cast<const char*>(&yes), sizeof yes);   // 一问一答的小包，不要攒着发
#ifdef SO_NOSIGPIPE
        setsockopt(c, SOL_SOCKET, SO_NOSIGPIPE, reinterpret_cast<const char*>(&yes), sizeof yes);
#endif
        char ip[64] = {0};
        inet_ntop(AF_INET, &a.sin_addr, ip, sizeof ip);
        const bool local = ntohl(a.sin_addr.s_addr) == INADDR_LOOPBACK;
        std::lock_guard<std::mutex> g(m_);
        size_t slot = slots_.size();
        for (size_t i = 0; i < slots_.size(); i++) if (!slots_[i].used) { if (slots_[i].th.joinable()) slots_[i].th.join(); slot = i; break; }
        // 同时连着的上限：一条连接一个线程，不封顶的话外面连上几百条就能把线程和句柄耗光，
        // 控制核心跟着一起倒。正常用最多三四条（本机界面 1 + PC 1、2 台），16 远够
        if (slot == slots_.size() && slots_.size() >= kMaxClients) { sock_close(static_cast<long long>(c)); continue; }
        if (slot == slots_.size()) slots_.emplace_back();
        Slot& sl = slots_[slot];
        sl.used = true; sl.info = ClientInfo(); sl.info.address = ip; sl.t0 = now_ms(); sl.sock = static_cast<long long>(c);
        sl.th = std::thread([this, c, ip, local, slot] { client_loop(static_cast<long long>(c), ip, local, slot); });
    }
}

void TcpServer::client_loop(long long sock, std::string addr, bool local, size_t slot) {
    std::string buf;
    char tmp[4096];
    long long last_rx = now_ms();
    // 这条连接是明文还是加密：看它开口第一个字节。TLS 握手永远是 0x16，我们自己的 json 命令是 '{'，
    // 分得干干净净。先偷看一眼（MSG_PEEK，不取走），是 0x16 就交给上面接进来的那层壳去握手。
    // 握手放在这条连接自己的线程里做，不放在 accept 那边——握手要几十毫秒，不能挡住别人连进来
    std::unique_ptr<Stream> io;
    if (tls_ && wait_readable(sock, 3000) > 0) {
        char first = 0;
        if (recv(static_cast<sock_t>(sock), &first, 1, MSG_PEEK) == 1 && static_cast<unsigned char>(first) == 0x16) io = tls_(sock);
    }
    const bool secure = io != nullptr;
    if (!io) io.reset(new PlainStream(sock));
    {
        std::lock_guard<std::mutex> g(m_);
        slots_[slot].info.secure = secure;
    }
    while (!quit_) {
        // 加密时库里可能还攒着上一个记录里没取完的内容，这种时候套接字上是「没数据」的，不能等
        const int w = io->pending() ? 1 : wait_readable(sock, 200);
        if (w < 0) break;
        if (w == 0) {
            // 太久没动静就当它掉线了：网线被拔的时候系统不一定马上告诉我们，不能让一个死连接一直占着
            if (idle_timeout_s_ > 0 && now_ms() - last_rx > idle_timeout_s_ * 1000LL) break;
            continue;
        }
        const int n = io->read(tmp, sizeof tmp);
        if (n < 0) break;
        if (n == 0) continue;
        last_rx = now_ms();
        buf.append(tmp, static_cast<size_t>(n));
        if (buf.size() > (1u << 20)) break;         // 一行超过 1 MB：不是我们的客户端
        size_t pos;
        bool ok = true;
        while (ok && (pos = buf.find('\n')) != std::string::npos) {
            std::string line = buf.substr(0, pos);
            buf.erase(0, pos + 1);
            if (!line.empty() && line.back() == '\r') line.pop_back();
            if (line.empty()) continue;
            const std::string reply = handler_(line, local, addr) + "\n";
            ok = io->write(reply.data(), reply.size());
            std::lock_guard<std::mutex> g(m_);
            slots_[slot].info.rx++; slots_[slot].info.tx++;
        }
        if (!ok) break;
    }
    io.reset();                 // 加密时这里会把「我要关了」那条记录发出去，所以要赶在关套接字之前
    sock_close(sock);
    std::lock_guard<std::mutex> g(m_);
    slots_[slot].used = false; slots_[slot].sock = -1;
}

void TcpServer::drop_clients() {
    // 把每条连接「关掉两头」：各自线程里的 select 立刻醒过来、收到 0 字节，自己收摊、自己关套接字。
    // 这里不能直接 close——号码会马上被新连进来的人用上，那就成了把别人的连接关掉。
    // 本机的那条不动：触摸屏自己的界面程序就是从 127.0.0.1 连进来的，证书跟它没关系；
    // 连它一起断的话，「重新生成证书」这条命令的应答还没发出去线就断了，界面上看着像是失败了
    std::lock_guard<std::mutex> g(m_);
    for (auto& sl : slots_) {
        if (!sl.used || sl.sock < 0 || sl.info.address.rfind("127.", 0) == 0) continue;
        shutdown(static_cast<sock_t>(sl.sock), 2);   // 2 = 收发都关（SHUT_RDWR / SD_BOTH）
    }
}

TcpClient::~TcpClient() { close(); }
void TcpClient::close() { io_.reset(); if (sock_ >= 0) { sock_close(sock_); sock_ = -1; } buf_.clear(); pending_ = false; }

// 这个套接字设成「不等」模式：下面的 connect 发出去就返回，不在这儿干等
static bool set_nonblocking(sock_t s, bool on) {
#ifdef _WIN32
    u_long v = on ? 1 : 0;
    return ioctlsocket(s, FIONBIO, &v) == 0;
#else
    const int f = fcntl(s, F_GETFL, 0);
    return f >= 0 && fcntl(s, F_SETFL, on ? (f | O_NONBLOCK) : (f & ~O_NONBLOCK)) == 0;
#endif
}

bool TcpClient::connect(const std::string& host, int port, int timeout_ms) {
    net_init();
    close();
    const sock_t s = socket(AF_INET, SOCK_STREAM, 0);
    sockaddr_in a{};
    a.sin_family = AF_INET; a.sin_port = htons(static_cast<unsigned short>(port));
    if (inet_pton(AF_INET, host.c_str(), &a.sin_addr) != 1) { sock_close(s); return false; }
    // 连不上的地址（机器关着、网线拔了）要是傻等，系统要拖几十秒才放弃。
    // 界面嵌在 PC 工作站里跑的时候，这一等就是整个工作站卡住——所以这里限定时间：发出去、等这么久、不成就算了
    bool ok = false;
    if (set_nonblocking(s, true)) {
        const int r = ::connect(s, reinterpret_cast<sockaddr*>(&a), sizeof a);
        if (r == 0) ok = true;                                  // 本机连本机常常一下就通
        else {
            fd_set w; FD_ZERO(&w); FD_SET(s, &w);
            fd_set e; FD_ZERO(&e); FD_SET(s, &e);
            timeval tv; tv.tv_sec = timeout_ms / 1000; tv.tv_usec = (timeout_ms % 1000) * 1000;
            if (select(static_cast<int>(s) + 1, nullptr, &w, &e, &tv) > 0 && FD_ISSET(s, &w)) {
                int err = 0; socklen_t len = sizeof err;         // 可写了也可能是「连失败了」，要问一句到底成没成
                ok = getsockopt(s, SOL_SOCKET, SO_ERROR, reinterpret_cast<char*>(&err), &len) == 0 && err == 0;
            }
        }
        if (ok) ok = set_nonblocking(s, false);                  // 连上以后换回普通模式：后面的收发照原样走
    }
    if (!ok) { sock_close(s); return false; }
    int yes = 1;
    setsockopt(s, IPPROTO_TCP, TCP_NODELAY, reinterpret_cast<const char*>(&yes), sizeof yes);
#ifdef SO_NOSIGPIPE
    setsockopt(s, SOL_SOCKET, SO_NOSIGPIPE, reinterpret_cast<const char*>(&yes), sizeof yes);
#endif
    sock_ = static_cast<long long>(s);
    if (!wrap_tls()) { close(); return false; }
    return true;
}

bool TcpClient::connect_async(const std::string& host, int port) {
    const long long now = now_ms();
    static const bool trace = std::getenv("TEC_NET_TRACE") != nullptr;
    if (trace) std::fprintf(stderr, "[net] async %s:%d pending=%d retry_in=%lld\n", host.c_str(), port, (int)pending_, retry_at_ - now);
    if (!pending_) {
        if (now < retry_at_) return false;                   // 刚连失败过，歇一会儿再说，别一直发
        net_init();
        close();
        const sock_t s = socket(AF_INET, SOCK_STREAM, 0);
        sockaddr_in a{};
        a.sin_family = AF_INET; a.sin_port = htons(static_cast<unsigned short>(port));
        if (inet_pton(AF_INET, host.c_str(), &a.sin_addr) != 1 || !set_nonblocking(s, true)) { sock_close(s); retry_at_ = now + 2000; return false; }
        const int r = ::connect(s, reinterpret_cast<sockaddr*>(&a), sizeof a);
        sock_ = static_cast<long long>(s);
        if (r == 0) { pending_ = false; return finish_connect(); }      // 本机连本机常常一下就通
        pending_ = true;
        give_up_at_ = now + 3000;
        return false;
    }
    // 连着呢：问一句通没通，一秒都不等
    const sock_t s = static_cast<sock_t>(sock_);
    fd_set w; FD_ZERO(&w); FD_SET(s, &w);
    timeval tv{0, 0};
    if (select(static_cast<int>(s) + 1, nullptr, &w, nullptr, &tv) > 0 && FD_ISSET(s, &w)) {
        int err = 0; socklen_t len = sizeof err;              // 可写也可能是「连失败了」，要问一句到底成没成
        pending_ = false;
        if (getsockopt(s, SOL_SOCKET, SO_ERROR, reinterpret_cast<char*>(&err), &len) == 0 && err == 0) return finish_connect();
        close(); retry_at_ = now + 2000; return false;
    }
    if (now >= give_up_at_) { pending_ = false; close(); retry_at_ = now + 2000; }
    return false;
}

// 连上了：换回普通模式，该设的选项设上
bool TcpClient::finish_connect() {
    const sock_t s = static_cast<sock_t>(sock_);
    if (!set_nonblocking(s, false)) { close(); retry_at_ = now_ms() + 2000; return false; }
    int yes = 1;
    setsockopt(s, IPPROTO_TCP, TCP_NODELAY, reinterpret_cast<const char*>(&yes), sizeof yes);
#ifdef SO_NOSIGPIPE
    setsockopt(s, SOL_SOCKET, SO_NOSIGPIPE, reinterpret_cast<const char*>(&yes), sizeof yes);
#endif
    buf_.clear();
    if (!wrap_tls()) { close(); retry_at_ = now_ms() + 2000; return false; }
    return true;
}

// 连上以后：要加密的话先握手。不加密（本机、或者没接 tls_）就用最普通那层壳
bool TcpClient::wrap_tls() {
    io_.reset();
    if (tls_) { io_ = tls_(sock_); if (!io_) return false; }   // 握不上手 / 指纹对不上：这条连接不要
    else io_.reset(new PlainStream(sock_));
    return true;
}

bool TcpClient::request(const std::string& line, std::string& reply, int timeout_ms) {
    const std::string msg = line + "\n";
    if (sock_ < 0 || !io_ || !io_->write(msg.data(), msg.size())) return false;
    const long long deadline = now_ms() + timeout_ms;
    char tmp[4096];
    for (;;) {
        const size_t pos = buf_.find('\n');
        if (pos != std::string::npos) { reply = buf_.substr(0, pos); buf_.erase(0, pos + 1); return true; }
        const long long left = deadline - now_ms();
        if (left <= 0) return false;
        // 加密时库里可能还攒着已经解开、没取走的内容，这种时候套接字上是「没数据」的，不能等
        if (!io_->pending() && wait_readable(sock_, static_cast<int>(left)) <= 0) return false;
        const int n = io_->read(tmp, sizeof tmp);
        if (n < 0) return false;
        if (n == 0) continue;
        buf_.append(tmp, static_cast<size_t>(n));
    }
}

// 取本机对外的地址：拿一个 UDP 套接字「假装」要连外面的一个地址（不会真发任何东西），看系统给它挑了哪个本机地址
std::string local_ip() {
    net_init();
    const long long s = static_cast<long long>(::socket(AF_INET, SOCK_DGRAM, 0));
    if (s < 0) return "";
    sockaddr_in to{};
    to.sin_family = AF_INET; to.sin_port = htons(53);
    inet_pton(AF_INET, "192.168.255.254", &to.sin_addr);
    std::string out;
    if (::connect(s, reinterpret_cast<sockaddr*>(&to), sizeof to) == 0) {
        sockaddr_in me{};
        socklen_t len = sizeof me;
        if (::getsockname(s, reinterpret_cast<sockaddr*>(&me), &len) == 0) { char b[64] = {}; if (inet_ntop(AF_INET, &me.sin_addr, b, sizeof b)) out = b; }
    }
    sock_close(s);
    return out == "0.0.0.0" || out.rfind("127.", 0) == 0 ? "" : out;
}

}  // namespace tec
