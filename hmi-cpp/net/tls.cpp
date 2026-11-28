#include "tls.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <ctime>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <vector>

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
#else
#include <netinet/in.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <unistd.h>
typedef int sock_t;
#endif
#ifndef MSG_NOSIGNAL
#define MSG_NOSIGNAL 0
#endif

#include "mbedtls/ctr_drbg.h"
#include "mbedtls/entropy.h"
#include "mbedtls/error.h"
#include "mbedtls/net_sockets.h"   // 只为了里面那几个错误码；收发还是用我们自己的套接字
#include "mbedtls/oid.h"
#include "mbedtls/pk.h"
#include "mbedtls/sha256.h"
#include "mbedtls/ssl.h"
#include "mbedtls/x509_crt.h"
#include "psa/crypto.h"

// ── 只走 TLS 1.2（2026-11-29）──
// 握手是各连接在自己的线程上同时做的，一把锁都不拿（见 6a8060c）。这在 TLS 1.2 上是安全的，在 TLS 1.3 上不是：
//   · 我们带的这份 mbedTLS 3.6.8 配置里 TLS 1.3 是开着的（MBEDTLS_SSL_PROTO_TLS1_3），
//     而 3.6 的 TLS 1.3 不管 MBEDTLS_USE_PSA_CRYPTO 开没开，密钥交换都走 PSA：每次握手往进程里那一张全局的
//     「PSA 密钥表」里放一把临时密钥（psa_generate_key / psa_import_key），用完再删
//   · 那张表只有开了 MBEDTLS_THREADING_C 才有锁，我们这份配置没开——两条连接同时握手就是两个线程同时改它
// 办法是把服务端和客户端都封顶在 TLS 1.2：MBEDTLS_USE_PSA_CRYPTO 关着时，1.2 的握手（ECDHE-ECDSA、记录层加解密、
// PRF）全走老的那套 ecdh / ecdsa / cipher / md，各连接各一份上下文，不碰 PSA 密钥表。照着这份配置把
// ssl_tls12_server.c、ssl_tls12_client.c、ssl_tls.c、ssl_msg.c、pk*.c、ecp*.c 预处理过一遍核对过：
// 留下来的 PSA 密钥表调用只有 ssl_tls.c 里收尾时那一句 psa_destroy_key(xxdh_psa_privkey)——1.2 不用那把钥匙，
// 它是 0，psa_destroy_key 见 0 直接返回，不碰表。
// 为什么不改成开 MBEDTLS_THREADING_C：third_party 不进仓库，改那份配置要每台编译机都改对，Windows 上还得
// 自己写一套 THREADING_ALT；而 PC 那头（.NET SslStream）和 openssl 都支持 1.2，封顶 1.2 不丢任何东西。
// 下面这道卡：哪天有人把 USE_PSA_CRYPTO 打开了（那样 1.2 也会走 PSA 密钥表），又没开 THREADING_C，编译直接停下
#if defined(MBEDTLS_USE_PSA_CRYPTO) && !defined(MBEDTLS_THREADING_C)
#error "MBEDTLS_USE_PSA_CRYPTO 开着而 MBEDTLS_THREADING_C 没开：并发握手会同时改 PSA 密钥表。见 net/tls.cpp 开头的说明"
#endif

namespace tec {
namespace {

const char* kCertFile = "device-cert.pem";
const char* kKeyFile = "device-key.pem";

// 证书的有效期写死成一个很宽的区间，不按「今天起算」：现场这台工控机没有电池，
// 断电放一阵子开机时间会回到 2000 年左右。要是按开机时间签，时钟一跳证书就「还没生效」或者「过期了」，
// PC 连不上，还查不出为什么。指纹认证不看有效期，所以写宽一点最稳
const char* kNotBefore = "20200101000000";
const char* kNotAfter = "20491231235959";

std::string read_file(const std::filesystem::path& p) {
    std::ifstream f(p, std::ios::binary);
    if (!f) return std::string();
    return std::string((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
}

bool write_file(const std::filesystem::path& p, const std::string& s, bool secret) {
    std::ofstream f(p, std::ios::binary | std::ios::trunc);
    if (!f) return false;
    f.write(s.data(), static_cast<std::streamsize>(s.size()));
    f.close();
    if (!f) return false;
    if (secret) {
        // 私钥只给本人读写。Windows 上这一句不起作用（权限不是这么管的），不当错误
        std::error_code ec;
        std::filesystem::permissions(p, std::filesystem::perms::owner_read | std::filesystem::perms::owner_write,
                                     std::filesystem::perm_options::replace, ec);
    }
    return true;
}

std::string hostname_ascii() {
    char h[256] = {0};
#ifdef _WIN32
    DWORD n = sizeof h;
    if (!GetComputerNameA(h, &n)) h[0] = 0;
#else
    if (gethostname(h, sizeof h - 1) != 0) h[0] = 0;
#endif
    std::string out;
    for (char c : std::string(h)) if ((c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || c == '-') out += c;
    if (out.empty()) out = "tec-device";
    if (out.size() > 40) out.resize(40);
    return out;
}

std::string mbed_why(int rc) {
    char b[160] = {0};
    mbedtls_strerror(rc, b, sizeof b);
    return std::string(b) + "（mbedTLS " + std::to_string(rc) + "）";
}

// 等套接字可读，最多 ms 毫秒。1 可读 / 0 超时 / −1 出错
int wait_readable(long long s, int ms) {
    fd_set fds; FD_ZERO(&fds); FD_SET(static_cast<sock_t>(s), &fds);
    timeval tv; tv.tv_sec = ms / 1000; tv.tv_usec = (ms % 1000) * 1000;
    return select(static_cast<int>(s) + 1, &fds, nullptr, nullptr, &tv);
}

long long now_ms() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

// mbedTLS 自己那套 net_sockets 不用：它另有一套上下文，Windows 上还要先 init。
// 这两个回调直接对着我们已经 accept 好的那个套接字收发就行
int sock_send(void* ctx, const unsigned char* buf, size_t len) {
    const long long s = *static_cast<long long*>(ctx);
    const auto n = send(static_cast<sock_t>(s), reinterpret_cast<const char*>(buf), static_cast<int>(len), MSG_NOSIGNAL);
    if (n > 0) return static_cast<int>(n);
    return MBEDTLS_ERR_NET_SEND_FAILED;
}
int sock_recv(void* ctx, unsigned char* buf, size_t len) {
    const long long s = *static_cast<long long*>(ctx);
    const int w = wait_readable(s, 200);
    if (w == 0) return MBEDTLS_ERR_SSL_WANT_READ;       // 这会儿没有，让上面的循环自己决定还等不等
    if (w < 0) return MBEDTLS_ERR_NET_RECV_FAILED;
    const auto n = recv(static_cast<sock_t>(s), reinterpret_cast<char*>(buf), static_cast<int>(len), 0);
    if (n > 0) return static_cast<int>(n);
    if (n == 0) return MBEDTLS_ERR_NET_CONN_RESET;      // 对方关了
    return MBEDTLS_ERR_NET_RECV_FAILED;
}

}  // namespace

// 一条加密连接。每条连接自带一套随机数发生器、一份 ssl 配置，服务端这头连证书和私钥也是自己的一份
// （从 PEM 现解），彼此什么都不共用，所以握手不用排队、也不拿锁（只走 TLS 1.2 的理由见文件开头）
namespace {
struct TlsStream : Stream {
    ~TlsStream() override {
        if (ok_) mbedtls_ssl_close_notify(&ssl_);       // 告诉对面「我正常关的」，不是断线
        mbedtls_ssl_free(&ssl_);
        mbedtls_ssl_config_free(&conf_);
        if (own_cert_) { mbedtls_pk_free(&key_); mbedtls_x509_crt_free(&crt_); }
        mbedtls_ctr_drbg_free(&drbg_);
        mbedtls_entropy_free(&ent_);
    }
    bool pending() const override { return mbedtls_ssl_get_bytes_avail(&ssl_) > 0; }
    int read(char* buf, size_t n) override {
        const int r = mbedtls_ssl_read(&ssl_, reinterpret_cast<unsigned char*>(buf), n);
        if (r > 0) return r;
        if (r == MBEDTLS_ERR_SSL_WANT_READ || r == MBEDTLS_ERR_SSL_WANT_WRITE) return 0;
        ok_ = false;                                    // 已经断了，别再去发 close_notify
        return -1;
    }
    bool write(const char* data, size_t n) override {
        size_t off = 0;
        while (off < n) {
            const int r = mbedtls_ssl_write(&ssl_, reinterpret_cast<const unsigned char*>(data) + off, n - off);
            if (r > 0) { off += static_cast<size_t>(r); continue; }
            if (r == MBEDTLS_ERR_SSL_WANT_READ || r == MBEDTLS_ERR_SSL_WANT_WRITE) continue;
            ok_ = false;
            return false;
        }
        return true;
    }
    bool secure() const override { return true; }

    long long sock_ = -1;
    bool ok_ = false;
    bool own_cert_ = false;          // 服务端这头：证书和私钥是这条连接自己的一份
    mbedtls_entropy_context ent_;
    mbedtls_ctr_drbg_context drbg_;
    mbedtls_ssl_config conf_;
    mbedtls_ssl_context ssl_;
    mbedtls_x509_crt crt_;
    mbedtls_pk_context key_;
};
}  // namespace

struct TlsIdentity::Impl {
    std::string dir;
    mbedtls_entropy_context ent;
    mbedtls_ctr_drbg_context drbg;   // 只给「生成证书」用；每条连接握手时用的是它自己的
    // 这把锁只护下面三样（两段 PEM 文本和算好的证书信息），拿着它只做字符串拷贝，微秒级。
    // **握手期间一定不能拿着任何锁**：握手最长要等 10 秒（对方不说话就一直等），
    // 而设置页问一次 sys.info 就要读这里的指纹，它是在控制核心那把大锁里问的——
    // 一条卡住的握手会顺着「证书锁 → 核心锁 → 节拍线程」把整个控制循环停 10 秒。
    // 炉子十秒不刷输出、不查联锁，是安全问题（用户 2026-11-29 指出来的）。
    // 所以每条连接自己拿一份证书和私钥（从这两段 PEM 现解，几十微秒），彼此不共用
    mutable std::mutex mu;
    std::string cert_pem, key_pem;
    CertInfo info;

    Impl() {
        mbedtls_entropy_init(&ent);
        mbedtls_ctr_drbg_init(&drbg);
    }
    ~Impl() {
        mbedtls_ctr_drbg_free(&drbg);
        mbedtls_entropy_free(&ent);
    }
};

TlsIdentity::~TlsIdentity() = default;

namespace {
// 从证书的 PEM 文本算出指纹和名字。解一次扔一次，不留共用的对象
bool cert_facts(const std::string& cert_pem, CertInfo& out) {
    mbedtls_x509_crt c;
    mbedtls_x509_crt_init(&c);
    struct G { mbedtls_x509_crt* p; ~G() { mbedtls_x509_crt_free(p); } } g{&c};
    if (mbedtls_x509_crt_parse(&c, reinterpret_cast<const unsigned char*>(cert_pem.c_str()), cert_pem.size() + 1) != 0) return false;
    unsigned char h[32];
    if (mbedtls_sha256(c.raw.p, c.raw.len, h, 0) != 0) return false;
    static const char* kHex = "0123456789ABCDEF";
    std::string fp;
    for (int i = 0; i < 32; i++) { if (i) fp += ':'; fp += kHex[h[i] >> 4]; fp += kHex[h[i] & 0x0F]; }
    out.fingerprint = fp;
    char name[256] = {0};
    if (mbedtls_x509_dn_gets(name, sizeof name, &c.subject) > 0) out.subject = name;
    out.expires = "2049-12-31";
    return true;
}
std::string now_text() {
    const std::time_t tt = std::time(nullptr);
    char b[32] = {0}; std::tm tm{};
#ifdef _WIN32
    localtime_s(&tm, &tt);
#else
    localtime_r(&tt, &tm);
#endif
    std::strftime(b, sizeof b, "%Y-%m-%d %H:%M", &tm);
    return b;
}
}  // namespace

namespace {
// 真正生成一对「私钥 + 自签证书」，PEM 文本从两个出参返回
bool make_pair(mbedtls_ctr_drbg_context& drbg, std::string& cert_pem, std::string& key_pem, std::string* error) {
    auto fail = [&](const char* what, int rc) { if (error) *error = std::string(what) + "：" + mbed_why(rc); return false; };
    mbedtls_pk_context key;
    mbedtls_pk_init(&key);
    struct Guard { mbedtls_pk_context* k; ~Guard() { mbedtls_pk_free(k); } } g{&key};

    int rc = mbedtls_pk_setup(&key, mbedtls_pk_info_from_type(MBEDTLS_PK_ECKEY));
    if (rc != 0) return fail("建密钥", rc);
    // 椭圆曲线 P-256：比 RSA 快得多、证书也小，Windows 那边（.NET 的 SslStream）本来就支持
    rc = mbedtls_ecp_gen_key(MBEDTLS_ECP_DP_SECP256R1, mbedtls_pk_ec(key), mbedtls_ctr_drbg_random, &drbg);
    if (rc != 0) return fail("生成密钥", rc);

    std::vector<unsigned char> buf(4096);
    rc = mbedtls_pk_write_key_pem(&key, buf.data(), buf.size());
    if (rc != 0) return fail("写私钥", rc);
    key_pem = reinterpret_cast<char*>(buf.data());

    const std::string name = "CN=" + hostname_ascii() + ",O=HTLAB,OU=TEC";
    mbedtls_x509write_cert crt;
    mbedtls_x509write_crt_init(&crt);
    struct Guard2 { mbedtls_x509write_cert* c; ~Guard2() { mbedtls_x509write_crt_free(c); } } g2{&crt};
    mbedtls_x509write_crt_set_subject_key(&crt, &key);
    mbedtls_x509write_crt_set_issuer_key(&crt, &key);          // 自己给自己签
    if ((rc = mbedtls_x509write_crt_set_subject_name(&crt, name.c_str())) != 0) return fail("写证书名字", rc);
    if ((rc = mbedtls_x509write_crt_set_issuer_name(&crt, name.c_str())) != 0) return fail("写证书名字", rc);
    mbedtls_x509write_crt_set_version(&crt, MBEDTLS_X509_CRT_VERSION_3);
    mbedtls_x509write_crt_set_md_alg(&crt, MBEDTLS_MD_SHA256);
    unsigned char serial[16];
    if ((rc = mbedtls_ctr_drbg_random(&drbg, serial, sizeof serial)) != 0) return fail("取随机数", rc);
    serial[0] &= 0x7F;                                         // 序列号是个正整数，最高位得是 0
    if ((rc = mbedtls_x509write_crt_set_serial_raw(&crt, serial, sizeof serial)) != 0) return fail("写序列号", rc);
    if ((rc = mbedtls_x509write_crt_set_validity(&crt, kNotBefore, kNotAfter)) != 0) return fail("写有效期", rc);
    if ((rc = mbedtls_x509write_crt_set_basic_constraints(&crt, 0, -1)) != 0) return fail("写证书属性", rc);
    if ((rc = mbedtls_x509write_crt_set_subject_key_identifier(&crt)) != 0) return fail("写证书属性", rc);
    if ((rc = mbedtls_x509write_crt_set_authority_key_identifier(&crt)) != 0) return fail("写证书属性", rc);
    if ((rc = mbedtls_x509write_crt_set_key_usage(&crt, MBEDTLS_X509_KU_DIGITAL_SIGNATURE | MBEDTLS_X509_KU_KEY_AGREEMENT)) != 0) return fail("写证书属性", rc);
    // 「这张证书是给服务器用的」：DER 写出来就是 SEQUENCE { OID 1.3.6.1.5.5.7.3.1 }。
    // mbedTLS 没有现成的函数写这一条，照着 DER 填就行。Windows 那边建连接时会看这一项
    static const unsigned char kServerAuth[] = {0x30, 0x0A, 0x06, 0x08, 0x2B, 0x06, 0x01, 0x05, 0x05, 0x07, 0x03, 0x01};
    if ((rc = mbedtls_x509write_crt_set_extension(&crt, MBEDTLS_OID_EXTENDED_KEY_USAGE, MBEDTLS_OID_SIZE(MBEDTLS_OID_EXTENDED_KEY_USAGE),
                                                  0, kServerAuth, sizeof kServerAuth)) != 0) return fail("写证书属性", rc);

    std::fill(buf.begin(), buf.end(), 0);
    rc = mbedtls_x509write_crt_pem(&crt, buf.data(), buf.size(), mbedtls_ctr_drbg_random, &drbg);
    if (rc != 0) return fail("签证书", rc);
    cert_pem = reinterpret_cast<char*>(buf.data());
    return true;
}
}  // namespace

std::unique_ptr<TlsIdentity> TlsIdentity::load_or_create(const std::string& dir, std::string* error) {
    // PSA 那套接口要先初始化一次（只走 1.2 以后握手用不着它，但库里别的地方可能查它初始化过没有，留着无害）
    static const psa_status_t psa_rc = psa_crypto_init();
    if (psa_rc != PSA_SUCCESS) { if (error) *error = "加密库起不来（psa " + std::to_string(psa_rc) + "）"; return nullptr; }

    std::unique_ptr<TlsIdentity> self(new TlsIdentity());
    self->p_.reset(new Impl());
    Impl& im = *self->p_;
    im.dir = dir;

    static const char kSeed[] = "tec-hmi device certificate";
    int rc = mbedtls_ctr_drbg_seed(&im.drbg, mbedtls_entropy_func, &im.ent,
                                   reinterpret_cast<const unsigned char*>(kSeed), sizeof kSeed - 1);
    if (rc != 0) { if (error) *error = "随机数发生器起不来：" + mbed_why(rc); return nullptr; }

    const std::filesystem::path cp = std::filesystem::u8path(dir) / kCertFile;
    const std::filesystem::path kp = std::filesystem::u8path(dir) / kKeyFile;
    std::string cert_pem = read_file(cp), key_pem = read_file(kp);
    CertInfo facts;
    // 读坏了（拷贝时截断、手动改过）就当没有，下面重新生成一张——总比开不了机强
    bool have = !cert_pem.empty() && !key_pem.empty() && cert_facts(cert_pem, facts);
    if (have) {
        mbedtls_pk_context k;
        mbedtls_pk_init(&k);
        have = mbedtls_pk_parse_key(&k, reinterpret_cast<const unsigned char*>(key_pem.c_str()), key_pem.size() + 1,
                                    nullptr, 0, mbedtls_ctr_drbg_random, &im.drbg) == 0;
        mbedtls_pk_free(&k);
    }
    if (have) {
        std::error_code ec;
        const auto ft = std::filesystem::last_write_time(cp, ec);
        if (!ec) {
            const auto sys = std::chrono::time_point_cast<std::chrono::system_clock::duration>(
                ft - std::filesystem::file_time_type::clock::now() + std::chrono::system_clock::now());
            const std::time_t tt = std::chrono::system_clock::to_time_t(sys);
            char b[32] = {0}; std::tm tm{};
#ifdef _WIN32
            localtime_s(&tm, &tt);
#else
            localtime_r(&tt, &tm);
#endif
            std::strftime(b, sizeof b, "%Y-%m-%d %H:%M", &tm);
            facts.created = b;
        }
        std::lock_guard<std::mutex> g(im.mu);
        im.cert_pem = cert_pem; im.key_pem = key_pem; im.info = facts;
        return self;
    }
    if (!self->regenerate(error)) return nullptr;
    return self;
}

bool TlsIdentity::regenerate(std::string* error) {
    Impl& im = *p_;
    std::string cert_pem, key_pem;
    if (!make_pair(im.drbg, cert_pem, key_pem, error)) return false;
    CertInfo facts;
    if (!cert_facts(cert_pem, facts)) { if (error) *error = "新证书自己读不回来"; return false; }
    facts.created = now_text();

    const std::filesystem::path cp = std::filesystem::u8path(im.dir) / kCertFile;
    const std::filesystem::path kp = std::filesystem::u8path(im.dir) / kKeyFile;
    std::error_code ec;
    std::filesystem::create_directories(std::filesystem::u8path(im.dir), ec);
    // 先存盘再换：存不下就不换，免得重启以后指纹又变回去
    if (!write_file(kp, key_pem, true) || !write_file(cp, cert_pem, false)) {
        if (error) *error = "证书存不进数据目录：" + im.dir;
        return false;
    }
    std::lock_guard<std::mutex> g(im.mu);
    im.cert_pem = cert_pem; im.key_pem = key_pem; im.info = facts;
    return true;
}

CertInfo TlsIdentity::info() const {
    Impl& im = *p_;
    std::lock_guard<std::mutex> g(im.mu);      // 只拷一份算好的，不在锁里做运算
    return im.info;
}

std::unique_ptr<Stream> TlsIdentity::accept(long long sock) {
    Impl& im = *p_;
    // 证书和私钥先拷成两段文本（锁只拿这一下，微秒级），后面解析和握手一把锁都不拿。
    // 握手最长要等 10 秒，期间若还攥着这把锁，设置页问一次指纹就会连着控制核心那把大锁一起卡住，
    // 炉子十秒不刷输出、不查联锁（用户 2026-11-29 指出来的安全问题）
    std::string cert_pem, key_pem;
    {
        std::lock_guard<std::mutex> g(im.mu);
        cert_pem = im.cert_pem; key_pem = im.key_pem;
    }
    if (cert_pem.empty() || key_pem.empty()) return nullptr;

    std::unique_ptr<TlsStream> s(new TlsStream());
    s->sock_ = sock;
    mbedtls_entropy_init(&s->ent_);
    mbedtls_ctr_drbg_init(&s->drbg_);
    mbedtls_ssl_config_init(&s->conf_);
    mbedtls_ssl_init(&s->ssl_);
    mbedtls_x509_crt_init(&s->crt_);
    mbedtls_pk_init(&s->key_);
    s->own_cert_ = true;

    static const char kSeed[] = "tec-hmi tls session";
    if (mbedtls_ctr_drbg_seed(&s->drbg_, mbedtls_entropy_func, &s->ent_,
                              reinterpret_cast<const unsigned char*>(kSeed), sizeof kSeed - 1) != 0) return nullptr;
    // 这一条连接自己的一份证书和私钥：各连接之间不共用，签名时也就不会一起去写
    // mbedTLS 椭圆曲线内部那张懒加载的表，不用再为此排队
    if (mbedtls_x509_crt_parse(&s->crt_, reinterpret_cast<const unsigned char*>(cert_pem.c_str()), cert_pem.size() + 1) != 0) return nullptr;
    if (mbedtls_pk_parse_key(&s->key_, reinterpret_cast<const unsigned char*>(key_pem.c_str()), key_pem.size() + 1,
                             nullptr, 0, mbedtls_ctr_drbg_random, &s->drbg_) != 0) return nullptr;
    if (mbedtls_ssl_config_defaults(&s->conf_, MBEDTLS_SSL_IS_SERVER, MBEDTLS_SSL_TRANSPORT_STREAM, MBEDTLS_SSL_PRESET_DEFAULT) != 0) return nullptr;
    // 只走 TLS 1.2：1.3 的握手要动进程全局的 PSA 密钥表，而这里是好几条连接同时握手、不拿锁（见文件开头）
    mbedtls_ssl_conf_min_tls_version(&s->conf_, MBEDTLS_SSL_VERSION_TLS1_2);
    mbedtls_ssl_conf_max_tls_version(&s->conf_, MBEDTLS_SSL_VERSION_TLS1_2);
    mbedtls_ssl_conf_rng(&s->conf_, mbedtls_ctr_drbg_random, &s->drbg_);
    mbedtls_ssl_conf_authmode(&s->conf_, MBEDTLS_SSL_VERIFY_NONE);      // 不查对方的证书：PC 不带证书，认的是「设备的指纹」这一个方向
    if (mbedtls_ssl_conf_own_cert(&s->conf_, &s->crt_, &s->key_) != 0) return nullptr;
    if (mbedtls_ssl_setup(&s->ssl_, &s->conf_) != 0) return nullptr;
    mbedtls_ssl_set_bio(&s->ssl_, &s->sock_, sock_send, sock_recv, nullptr);

    const long long give_up = now_ms() + 10000;     // 握手最多给 10 秒：挂住的连接不能占着线程不放
    for (;;) {
        const int rc = mbedtls_ssl_handshake(&s->ssl_);
        if (rc == 0) break;
        if (rc != MBEDTLS_ERR_SSL_WANT_READ && rc != MBEDTLS_ERR_SSL_WANT_WRITE) return nullptr;
        if (now_ms() > give_up) return nullptr;
    }
    s->ok_ = true;
    return std::unique_ptr<Stream>(s.release());
}

std::unique_ptr<Stream> tls_connect(long long sock, const std::string& pin, std::string* fingerprint, std::string* error) {
    auto fail = [&](const std::string& why) { if (error) *error = why; return std::unique_ptr<Stream>(); };
    static const psa_status_t psa_rc = psa_crypto_init();
    if (psa_rc != PSA_SUCCESS) return fail("加密库起不来");

    std::unique_ptr<TlsStream> s(new TlsStream());
    s->sock_ = sock;
    mbedtls_entropy_init(&s->ent_);
    mbedtls_ctr_drbg_init(&s->drbg_);
    mbedtls_ssl_config_init(&s->conf_);
    mbedtls_ssl_init(&s->ssl_);

    static const char kSeed[] = "tec-hmi tls client";
    if (mbedtls_ctr_drbg_seed(&s->drbg_, mbedtls_entropy_func, &s->ent_,
                              reinterpret_cast<const unsigned char*>(kSeed), sizeof kSeed - 1) != 0) return fail("随机数发生器起不来");
    if (mbedtls_ssl_config_defaults(&s->conf_, MBEDTLS_SSL_IS_CLIENT, MBEDTLS_SSL_TRANSPORT_STREAM, MBEDTLS_SSL_PRESET_DEFAULT) != 0) return fail("配不起来");
    // 客户端这头也封顶 1.2：PC 工作站里嵌的界面库可能同时连好几台（换机器、重连），一样不能并发动 PSA 密钥表
    mbedtls_ssl_conf_min_tls_version(&s->conf_, MBEDTLS_SSL_VERSION_TLS1_2);
    mbedtls_ssl_conf_max_tls_version(&s->conf_, MBEDTLS_SSL_VERSION_TLS1_2);
    mbedtls_ssl_conf_rng(&s->conf_, mbedtls_ctr_drbg_random, &s->drbg_);
    // 不查证书链、不查名字：设备的证书是自己签的，认的是指纹
    mbedtls_ssl_conf_authmode(&s->conf_, MBEDTLS_SSL_VERIFY_NONE);
    if (mbedtls_ssl_setup(&s->ssl_, &s->conf_) != 0) return fail("配不起来");
    mbedtls_ssl_set_bio(&s->ssl_, &s->sock_, sock_send, sock_recv, nullptr);

    const long long give_up = now_ms() + 10000;
    for (;;) {
        const int rc = mbedtls_ssl_handshake(&s->ssl_);
        if (rc == 0) break;
        if (rc != MBEDTLS_ERR_SSL_WANT_READ && rc != MBEDTLS_ERR_SSL_WANT_WRITE) return fail("握手没成：" + mbed_why(rc));
        if (now_ms() > give_up) return fail("握手超时");
    }
    const mbedtls_x509_crt* peer = mbedtls_ssl_get_peer_cert(&s->ssl_);
    if (peer == nullptr) return fail("对方没给证书");
    unsigned char h[32];
    if (mbedtls_sha256(peer->raw.p, peer->raw.len, h, 0) != 0) return fail("算不出指纹");
    static const char* kHex = "0123456789ABCDEF";
    std::string fp;
    for (int i = 0; i < 32; i++) { if (i) fp += ':'; fp += kHex[h[i] >> 4]; fp += kHex[h[i] & 0x0F]; }
    if (fingerprint) *fingerprint = fp;
    // 认过指纹的，对不上就不连：这正是这整套东西要挡的那件事
    if (!pin.empty() && pin != fp) return fail("证书指纹和记下的那串对不上：" + fp);
    s->ok_ = true;
    return std::unique_ptr<Stream>(s.release());
}

}  // namespace tec
