// 设备证书和加密连接的测试。要盯住的是三件事：
//   1. 证书第一次开机自己生成、以后重启还是同一张（指纹不能每次开机都变——变了 PC 每次都要重认）
//   2. 「重新生成证书」真换了一张，而且存了盘
//   3. 同一个端口上，明文的老客户端和加密的新客户端都能说上话（现场换代时不能停机）
#include "../net/tcp_server.hpp"
#include "../net/tls.hpp"
#include <chrono>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <string>
#include <thread>
#include <atomic>
#include <vector>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
typedef SOCKET sock_t;
#else
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
typedef int sock_t;
#endif

#include "mbedtls/ctr_drbg.h"
#include "mbedtls/entropy.h"
#include "mbedtls/net_sockets.h"
#include "mbedtls/sha256.h"
#include "mbedtls/ssl.h"
#include "mbedtls/x509_crt.h"

using namespace tec;
namespace fs = std::filesystem;
static int fails = 0;
#define CHECK(c) do { if (!(c)) { std::printf("失败 %s:%d  %s\n", __FILE__, __LINE__, #c); fails++; } } while (0)

namespace {

// 扮一台 PC：连上去、握手、发一行、收一行，顺便把对方证书的指纹算出来
// （PC 认设备就是这么认的：指纹对上了才认这台机器）
struct FakePc {
    std::string fingerprint, reply, version;
    bool only_tls13 = false;            // 装成一台只会 TLS 1.3 的客户端（设备只走 1.2，这台应当握不上手）
    // 这台假 PC 自己也封顶 1.2。并发那一段要用：几台假 PC 是同一个进程里的几个线程，缺省配置的客户端
    // 一开口就按 TLS 1.3 生成 key_share，那一下就是在没锁的 PSA 密钥表上并发写——试过，会报
    // MBEDTLS_ERR_ERROR_CORRUPTION_DETECTED（−0x006E）、握手失败。这正是设备那头要躲开的那件事，
    // 只不过这回出在测试自己身上。真的 PC 各是各的进程，碰不到这个
    bool max_tls12 = false;
    int rounds = 1;                     // 握完手以后来回说几句（每句一行，等一行回来再说下一句）
    std::vector<std::string> replies;
    bool run(int port, const std::string& line) {
        mbedtls_net_context net; mbedtls_net_init(&net);
        mbedtls_entropy_context ent; mbedtls_entropy_init(&ent);
        mbedtls_ctr_drbg_context drbg; mbedtls_ctr_drbg_init(&drbg);
        mbedtls_ssl_config conf; mbedtls_ssl_config_init(&conf);
        mbedtls_ssl_context ssl; mbedtls_ssl_init(&ssl);
        struct Guard {
            mbedtls_net_context* n; mbedtls_entropy_context* e; mbedtls_ctr_drbg_context* d;
            mbedtls_ssl_config* c; mbedtls_ssl_context* s;
            ~Guard() { mbedtls_ssl_free(s); mbedtls_ssl_config_free(c); mbedtls_ctr_drbg_free(d); mbedtls_entropy_free(e); mbedtls_net_free(n); }
        } g{&net, &ent, &drbg, &conf, &ssl};

        static const char kSeed[] = "test client";
        if (mbedtls_ctr_drbg_seed(&drbg, mbedtls_entropy_func, &ent, reinterpret_cast<const unsigned char*>(kSeed), sizeof kSeed - 1) != 0) return false;
        if (mbedtls_net_connect(&net, "127.0.0.1", std::to_string(port).c_str(), MBEDTLS_NET_PROTO_TCP) != 0) return false;
        if (mbedtls_ssl_config_defaults(&conf, MBEDTLS_SSL_IS_CLIENT, MBEDTLS_SSL_TRANSPORT_STREAM, MBEDTLS_SSL_PRESET_DEFAULT) != 0) return false;
        // 不查证书链：设备的证书是自己签的，PC 认的是指纹，不是哪个机构签的
        mbedtls_ssl_conf_authmode(&conf, MBEDTLS_SSL_VERIFY_NONE);
        mbedtls_ssl_conf_rng(&conf, mbedtls_ctr_drbg_random, &drbg);
        if (max_tls12) mbedtls_ssl_conf_max_tls_version(&conf, MBEDTLS_SSL_VERSION_TLS1_2);
        if (only_tls13) {
            mbedtls_ssl_conf_min_tls_version(&conf, MBEDTLS_SSL_VERSION_TLS1_3);
            mbedtls_ssl_conf_max_tls_version(&conf, MBEDTLS_SSL_VERSION_TLS1_3);
        }
        if (mbedtls_ssl_setup(&ssl, &conf) != 0) return false;
        mbedtls_ssl_set_bio(&ssl, &net, mbedtls_net_send, mbedtls_net_recv, nullptr);
        for (;;) {
            const int rc = mbedtls_ssl_handshake(&ssl);
            if (rc == 0) break;
            if (rc != MBEDTLS_ERR_SSL_WANT_READ && rc != MBEDTLS_ERR_SSL_WANT_WRITE) return false;
        }
        const mbedtls_x509_crt* peer = mbedtls_ssl_get_peer_cert(&ssl);
        if (peer == nullptr) return false;
        unsigned char h[32];
        if (mbedtls_sha256(peer->raw.p, peer->raw.len, h, 0) != 0) return false;
        static const char* kHex = "0123456789ABCDEF";
        fingerprint.clear();
        for (int i = 0; i < 32; i++) { if (i) fingerprint += ':'; fingerprint += kHex[h[i] >> 4]; fingerprint += kHex[h[i] & 0x0F]; }

        version = mbedtls_ssl_get_version(&ssl);

        std::string pending;
        for (int k = 0; k < rounds; k++) {
            const std::string msg = (rounds > 1 ? line.substr(0, line.size() - 1) + ",\"n\":" + std::to_string(k) + "}" : line) + "\n";
            size_t off = 0;
            while (off < msg.size()) {
                const int rc = mbedtls_ssl_write(&ssl, reinterpret_cast<const unsigned char*>(msg.data()) + off, msg.size() - off);
                if (rc > 0) { off += static_cast<size_t>(rc); continue; }
                if (rc != MBEDTLS_ERR_SSL_WANT_READ && rc != MBEDTLS_ERR_SSL_WANT_WRITE) return false;
            }
            unsigned char buf[512];
            while (pending.find('\n') == std::string::npos) {
                const int rc = mbedtls_ssl_read(&ssl, buf, sizeof buf - 1);
                if (rc > 0) { pending.append(reinterpret_cast<char*>(buf), static_cast<size_t>(rc)); continue; }
                if (rc != MBEDTLS_ERR_SSL_WANT_READ && rc != MBEDTLS_ERR_SSL_WANT_WRITE) return false;
            }
            const size_t nl = pending.find('\n');
            reply = pending.substr(0, nl);
            pending.erase(0, nl + 1);
            while (!reply.empty() && reply.back() == '\r') reply.pop_back();
            replies.push_back(reply);
        }
        return true;
    }
};

// 扮一台老版本的 PC（或者本机界面）：不加密，连上去直接发一行
std::string plain_ask(int port, const std::string& line) {
#ifdef _WIN32
    WSADATA w; WSAStartup(MAKEWORD(2, 2), &w);
#endif
    const sock_t s = socket(AF_INET, SOCK_STREAM, 0);
    sockaddr_in a{};
    a.sin_family = AF_INET; a.sin_port = htons(static_cast<unsigned short>(port));
    inet_pton(AF_INET, "127.0.0.1", &a.sin_addr);
    if (::connect(s, reinterpret_cast<sockaddr*>(&a), sizeof a) != 0) {
#ifdef _WIN32
        closesocket(s);
#else
        ::close(s);
#endif
        return std::string();
    }
    const std::string msg = line + "\n";
    send(s, msg.data(), static_cast<int>(msg.size()), 0);
    char buf[512] = {0};
    const auto n = recv(s, buf, sizeof buf - 1, 0);
    std::string out = n > 0 ? std::string(buf, static_cast<size_t>(n)) : std::string();
#ifdef _WIN32
    closesocket(s);
#else
    ::close(s);
#endif
    while (!out.empty() && (out.back() == '\n' || out.back() == '\r')) out.pop_back();
    return out;
}

}  // namespace

int main() {
    const fs::path base = fs::temp_directory_path() / "tec_tls_test";
    fs::remove_all(base);
    fs::create_directories(base);
    const std::string dir = base.u8string();

    // 1. 第一次开机：目录里什么都没有，应当自己生成一张
    std::string err;
    auto id = TlsIdentity::load_or_create(dir, &err);
    CHECK(id != nullptr);
    if (!id) { std::printf("证书建不出来：%s\n", err.c_str()); return 1; }
    const CertInfo first = id->info();
    CHECK(first.fingerprint.size() == 95);            // 32 组两位十六进制，中间 31 个冒号
    CHECK(first.subject.find("HTLAB") != std::string::npos);
    CHECK(fs::exists(base / "device-cert.pem") && fs::exists(base / "device-key.pem"));

    // 2. 重启（再 load 一次）：必须还是同一张。这条要是挂了，现场每次开机 PC 都要重认一次指纹
    auto again = TlsIdentity::load_or_create(dir, &err);
    CHECK(again != nullptr && again->info().fingerprint == first.fingerprint);
    again.reset();

    // 3. 「重新生成证书」：换一张，指纹变了，而且存进了盘（再 load 一次还是新的那张）
    CHECK(id->regenerate(&err));
    const std::string second = id->info().fingerprint;
    CHECK(second != first.fingerprint && second.size() == 95);
    auto third = TlsIdentity::load_or_create(dir, &err);
    CHECK(third != nullptr && third->info().fingerprint == second);
    third.reset();

    // 4. 同一个口上，加密和明文两种客户端都要能说上话
    TcpServer srv(0, [](const std::string& line, bool local, const std::string&) {
        // 「hold」这一条故意答得慢：下面要趁这条连接还在，看服务端有没有把它记成加密的
        if (line.find("hold") != std::string::npos) std::this_thread::sleep_for(std::chrono::milliseconds(500));
        return std::string("{\"echo\":\"") + line + "\",\"local\":" + (local ? "true" : "false") + "}";
    }, 5);
    srv.set_tls([&id](long long sock) { return id->accept(sock); });
    CHECK(srv.start(&err));
    const int port = srv.port();

    FakePc pc;
    CHECK(pc.run(port, "{\"cmd\":\"state\"}"));
    CHECK(pc.fingerprint == second);                   // PC 看到的指纹 = 设置页上显示的那一串
    CHECK(pc.reply.find("\"echo\"") != std::string::npos);

    CHECK(plain_ask(port, "{\"cmd\":\"state\"}").find("\"echo\"") != std::string::npos);

    // 服务端要分得清这两条连接谁是加密的
    FakePc pc2;
    std::thread th([&] { pc2.run(port, "{\"cmd\":\"hold\"}"); });
    std::this_thread::sleep_for(std::chrono::milliseconds(300));   // 等它握完手、命令已经发出去（服务端正卡在上面那 500 ms 里）
    int secure = 0, plain = 0;
    for (auto& c : srv.clients()) (c.secure ? secure : plain)++;
    CHECK(secure >= 1);
    th.join();

    // 5. 界面程序那头（TcpClient）：连远处的触摸屏时也要走加密，而且认得出指纹对不对。
    //    这条线是「PC 工作站里那扇手动控制面板」用的——它和 .NET 那条线连的是同一台设备
    {
        TcpClient cli;
        std::string fp, why;
        cli.set_tls([&](long long sock) { return tls_connect(sock, std::string(), &fp, &why); });
        std::string reply;
        CHECK(cli.connect("127.0.0.1", port) && cli.secure());
        CHECK(cli.request("{\"cmd\":\"state\"}", reply) && reply.find("\"echo\"") != std::string::npos);
        CHECK(fp == second);                           // 看到的指纹 = 设置页上那一串
        cli.close();
    }
    {   // 指纹对上了：照连
        TcpClient cli;
        cli.set_tls([&](long long sock) { return tls_connect(sock, second, nullptr, nullptr); });
        std::string reply;
        CHECK(cli.connect("127.0.0.1", port) && cli.request("{\"cmd\":\"state\"}", reply));
    }
    {   // 指纹对不上：不连。这一条就是整套东西要挡的那件事——有人冒充这台设备
        TcpClient cli;
        const std::string wrong(second.size(), 'A');
        cli.set_tls([&](long long sock) { return tls_connect(sock, wrong, nullptr, nullptr); });
        CHECK(!cli.connect("127.0.0.1", port));
    }

    // 6. 一条卡住的握手不许挡住别人。
    //    握手最长要等 10 秒（对方发个 0x16 就不说话了）。要是握手期间攥着证书那把锁，
    //    设置页问一次指纹就会跟着卡住——而那一问是在控制核心的大锁里做的，
    //    于是节拍线程也停 10 秒：炉子十秒不刷输出、不查联锁（用户 2026-11-29 指出来的安全问题）
    {
#ifdef _WIN32
        WSADATA w; WSAStartup(MAKEWORD(2, 2), &w);
#endif
        const sock_t st = socket(AF_INET, SOCK_STREAM, 0);
        sockaddr_in a{};
        a.sin_family = AF_INET; a.sin_port = htons(static_cast<unsigned short>(port));
        inet_pton(AF_INET, "127.0.0.1", &a.sin_addr);
        CHECK(::connect(st, reinterpret_cast<sockaddr*>(&a), sizeof a) == 0);
        const char hello = 0x16;                        // 装成 TLS 的开头，然后就不说话了
        send(st, &hello, 1, 0);
        std::this_thread::sleep_for(std::chrono::milliseconds(300));    // 让服务端那头真的卡进握手里

        const auto t0 = std::chrono::steady_clock::now();
        const CertInfo quick = id->info();                              // 改之前：这里要等那条握手超时，十秒
        const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
        CHECK(quick.fingerprint == second);
        CHECK(ms < 500);
        if (ms >= 500) std::printf("  （读一次指纹等了 %.0f ms）\n", ms);
        // 别的连接也不该被它挡着
        const auto t1 = std::chrono::steady_clock::now();
        CHECK(plain_ask(port, "{\"cmd\":\"state\"}").find("\"echo\"") != std::string::npos);
        CHECK(std::chrono::duration<double>(std::chrono::steady_clock::now() - t1).count() < 1.0);
#ifdef _WIN32
        closesocket(st);
#else
        ::close(st);
#endif
    }

    // 7. 只走 TLS 1.2，而且好几条连接同时握手、同时说话都没事（2026-11-29）。
    //    设备这份 mbedTLS 里 TLS 1.3 是编进去的，但它的握手要动进程全局的 PSA 密钥表，那张表没有锁；
    //    我们的握手又是各连接在自己线程上同时做的——所以两头都封顶在 1.2（见 net/tls.cpp 开头）
    {
        FakePc v;
        CHECK(v.run(port, "{\"cmd\":\"state\"}") && v.version == "TLSv1.2");
        FakePc only13;                                   // 只会 1.3 的客户端：设备不陪它，握不上手
        only13.only_tls13 = true;
        CHECK(!only13.run(port, "{\"cmd\":\"state\"}"));
        // 并发：10 条连接同时握手，每条再来回说 20 句，再加 4 条界面那种客户端（tls_connect）一起连
        // （服务端同时最多 16 条，留两条的余量给前面刚关掉、还没收完摊的）。
        // 每一句的应答都要原样对得上（串了、丢了、某条握手卡死，都算错）
        constexpr int kPcs = 10, kRounds = 20, kClients = 4;
        std::vector<FakePc> pcs(kPcs);
        std::vector<std::thread> ths;
        std::atomic<int> ok_pcs{0}, ok_clients{0};
        for (int i = 0; i < kPcs; i++) {
            pcs[i].rounds = kRounds;
            pcs[i].max_tls12 = true;
            ths.emplace_back([&, i] {
                const std::string line = "{\"cmd\":\"state\",\"who\":" + std::to_string(i) + "}";
                if (!pcs[i].run(port, line) || pcs[i].fingerprint != second || pcs[i].version != "TLSv1.2" || static_cast<int>(pcs[i].replies.size()) != kRounds) return;
                for (int k = 0; k < kRounds; k++) {
                    const std::string want = "\"who\":" + std::to_string(i) + ",\"n\":" + std::to_string(k) + "}";
                    if (pcs[i].replies[k].find(want) == std::string::npos) return;
                }
                ok_pcs++;
            });
        }
        for (int i = 0; i < kClients; i++) {
            ths.emplace_back([&, i] {
                TcpClient cli;
                cli.set_tls([&](long long sock) { return tls_connect(sock, second, nullptr, nullptr); });
                if (!cli.connect("127.0.0.1", port, 5000) || !cli.secure()) return;
                for (int k = 0; k < kRounds; k++) {
                    std::string r;
                    const std::string tag = "c" + std::to_string(i) + "-" + std::to_string(k);
                    if (!cli.request("{\"cmd\":\"" + tag + "\"}", r, 5000) || r.find(tag) == std::string::npos) return;
                }
                ok_clients++;
            });
        }
        for (auto& t : ths) t.join();
        CHECK(ok_pcs == kPcs);
        CHECK(ok_clients == kClients);
        if (ok_pcs != kPcs || ok_clients != kClients) std::printf("  （并发：PC %d / %d，界面客户端 %d / %d）\n", ok_pcs.load(), kPcs, ok_clients.load(), kClients);
    }

    srv.stop();
    fs::remove_all(base);
    std::printf(fails ? "测试没过：%d 处\n" : "测试全过\n", fails);
    return fails ? 1 : 0;
}
