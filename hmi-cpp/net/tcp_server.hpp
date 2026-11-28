// 对外的 TCP 服务：一行一条 json 命令，回一行 json。PC 工作站和本机的界面程序都连它。
// 自己用系统的套接字写的（Windows 上是 Winsock），不依赖第三方网络库。每个连进来的客户端一个线程——
// 连接数很少（界面 1 个 + PC 1、2 个），这样最简单，也最不容易出怪问题。
#pragma once
#include <atomic>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace tec {

// 这台机器对外的那个 IPv4 地址（界面上「本机地址」那一行用）。没连网时返回空串
std::string local_ip();

struct ClientInfo { std::string address; double connected_s = 0; long rx = 0, tx = 0; bool secure = false; };

// 一条连接上的收发。明文就是直接对着套接字收发；加密的那层壳（net/tls.cpp）继承它。
// 这么分一层是为了让这个文件不认识 mbedTLS：界面程序也编 tcp_server.cpp，
// 它只用下面的 TcpClient，不该把一个加密库拖进触摸屏那两个产物里
struct Stream {
    virtual ~Stream() = default;
    virtual bool pending() const { return false; }          // 库里还攒着已经解开、还没取走的内容（加密时有，明文永远没有）
    virtual int read(char* buf, size_t n) = 0;              // >0 读到多少 / 0 这会儿没有 / <0 断了
    virtual bool write(const char* data, size_t n) = 0;
    virtual bool secure() const { return false; }
};

class TcpServer {
public:
    // handler(一行命令, 客户端是不是本机, 它的地址) → 一行应答。会在各客户端自己的线程里被调，handler 要自己保证线程安全。
    // 地址是给「谁在控制这台机器」用的：顶栏要显示是哪台 PC 下的命令（用户 2026-11-29）
    using Handler = std::function<std::string(const std::string& line, bool local, const std::string& address)>;
    TcpServer(int port, Handler h, int idle_timeout_s = 10);
    ~TcpServer();
    bool start(std::string* error = nullptr);     // 开始监听。端口被占用等返回 false
    void stop();
    int port() const { return port_; }
    std::vector<ClientInfo> clients() const;
    // 接上这个，对外这个口就同时收明文和加密两种连接：连进来的第一个字节是 0x16（TLS 握手的开头）
    // 就交给它包一层，别的照明文走。这样换代时不用停机——新版 PC 走加密，老版和本机界面照旧
    void set_tls(std::function<std::unique_ptr<Stream>(long long sock)> f) { tls_ = std::move(f); }
    void drop_clients();                          // 把连着的 PC 全断掉（换了证书以后用：让各台 PC 重新认一次）。本机那条不动

private:
    void accept_loop();
    void client_loop(long long sock, std::string addr, bool local, size_t slot);
    static constexpr size_t kMaxClients = 16;     // 同时连着的上限：一条连接一个线程，不封顶会被连垮
    int port_, idle_timeout_s_;
    Handler handler_;
    std::function<std::unique_ptr<Stream>(long long sock)> tls_;
    long long listen_ = -1;
    std::atomic<bool> quit_{false};
    std::thread accept_thread_;
    mutable std::mutex m_;
    struct Slot { bool used = false; ClientInfo info; long long t0 = 0; long long sock = -1; std::thread th; };
    std::vector<Slot> slots_;
};

// 测试和小工具用的客户端：连上、发一行、收一行
class TcpClient {
public:
    ~TcpClient();
    bool connect(const std::string& host, int port, int timeout_ms = 2000);
    /// 不等的连接：调一次只往前走一步，立刻返回。回 true = 已经连上可以收发了。
    /// 界面要用这个：界面嵌在 PC 工作站里跑，机器关着的时候一等就是整个工作站卡住。
    /// 连失败了会自己歇一会儿再试，不用调用方管
    bool connect_async(const std::string& host, int port);
    bool request(const std::string& line, std::string& reply, int timeout_ms = 3000);
    void close();
    // 接上这个，连上以后就先握手、后面的收发都走加密（见 net/tls.cpp 的 tls_connect）。
    // 界面程序嵌在 PC 工作站里跑的时候要用：它和触摸屏之间也是走网线的。
    // 本机连本机（127.0.0.1）不用接，明文就行
    void set_tls(std::function<std::unique_ptr<Stream>(long long sock)> f) { tls_ = std::move(f); }
    bool secure() const { return io_ && io_->secure(); }

private:
    bool finish_connect();
    bool wrap_tls();

    std::function<std::unique_ptr<Stream>(long long sock)> tls_;
    std::unique_ptr<Stream> io_;
    long long sock_ = -1;
    std::string buf_;
    bool pending_ = false;          // 正在连、还没有结果
    long long give_up_at_ = 0;      // 这次连接等到什么时候算了
    long long retry_at_ = 0;        // 上次没连上，到这个时候才再试
};

}  // namespace tec
