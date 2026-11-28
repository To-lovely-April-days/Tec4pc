// 设备的「身份证」：一张自己给自己签的证书，加上用它把 PC 那条连接加密起来。
//
// 为什么要这个（用户 2026-11-29 定的「必须」）：这台炉子和 PC 之间没有账号密码，
// 谁连上来都一样。那就靠证书指纹——设置页上显示一串指纹，PC 第一次连上来显示同一串，
// 人对一眼、点「就是它」，PC 就把这串记下来。以后再连，指纹对不上就不认：
// 有人在网上冒充这台设备，PC 一眼就能看出来。顺带连接本身也加密了，抓包看不到配方和数据。
//
// 用的是 mbedTLS（third_party/mbedtls-3.6.8，Apache-2.0，整份源码在仓库里）。
// 证书和私钥生成在数据目录里（device-cert.pem / device-key.pem），第一次开机自动生成，
// 以后一直用这一张；设置页上那个「重新生成证书」会换一张新的（换完各台 PC 都要重新认一次）。
#pragma once
#include <memory>
#include <mutex>
#include <string>
#include "tcp_server.hpp"

namespace tec {

// 证书上能给人看的几样东西
struct CertInfo {
    std::string fingerprint;     // SHA-256 指纹，形如 A1:B2:…，32 组两位十六进制。界面和 PC 上对的就是它
    std::string subject;         // 证书上写的是谁（CN=机器名）
    std::string created;         // 生成时间，YYYY-MM-DD HH:MM
    std::string expires;         // 有效期到哪天
};

class TlsIdentity {
public:
    ~TlsIdentity();
    // 从 dir 里读 device-cert.pem / device-key.pem。没有、或者读坏了，就现生成一张新的存进去。
    // 失败（目录写不了、生成不出来）返回空指针，error 里是原因
    static std::unique_ptr<TlsIdentity> load_or_create(const std::string& dir, std::string* error);
    // 换一张新的（设置页上那个按钮）。换完已经连着的那些连接不受影响，它们下次重连才会发现指纹变了
    bool regenerate(std::string* error);
    CertInfo info() const;

    // 一条刚 accept 回来的连接：握手，成了返回加密的那层壳，没成返回空
    std::unique_ptr<Stream> accept(long long sock);

private:
    TlsIdentity() = default;
    struct Impl;
    std::unique_ptr<Impl> p_;
};

// 客户端那一头：把一条已经连上的套接字包成加密的（界面程序嵌在 PC 工作站里跑时用——
// 它和触摸屏之间也是走网线的，不能只有 .NET 那条线加密、这条明文）。
//   pin 非空：核对指纹，对不上返回空（有人冒充）
//   fingerprint：看到的指纹，出参。第一次连、还没认过的时候拿它给人看
// 失败返回空指针，error 里是原因
std::unique_ptr<Stream> tls_connect(long long sock, const std::string& pin, std::string* fingerprint, std::string* error);

}  // namespace tec
