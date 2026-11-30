// 这台机器自己的网络：连车间的 WiFi、给有线网口写死一个 IP。
//
// 为什么要（用户 2026-11-30）：车间里不一定有路由器。没网络的时候，一根网线把设备和 PC 直接对插，
// 两头各写死一个地址（设备 192.168.1.50、PC 192.168.1.20，掩码都 255.255.255.0）就能通，
// 不用交换机也不用人去 Windows 的网络设置里翻。
//
// 只有 Windows 上是真的能改：WiFi 走 wlanapi（搜、连、忘），网口状态走 iphlpapi，
// 写死地址和开关网卡走 netsh。别的系统（开发机）编出来的是一个老实说「这台机器上改不了」的桩，
// 这样仿真和测试照样跑得起来。
//
// 做一件事要几秒（搜一次 WiFi 三四秒，连上要十几秒，netsh 一两秒），所以这里不让调用方等：
// 交一件事给 NetAgent，它在自己的线程里做，界面照常刷；做到哪儿、成没成，从 progress() 里问。
// 控制核心那把大锁更是一下都不能拿着等——节拍线程跟着停，炉子就几秒不刷输出了。
#pragma once
#include <functional>
#include <string>
#include <vector>

namespace tec {

struct WifiAp {
    std::string ssid;
    int quality = 0;        // 0..100，系统给的信号强度
    int level = 0;          // 0..3：屏上亮几道弧（quality 分的四挡）
    bool secured = false;   // 要不要密码
    bool saved = false;     // 以前连过、密码还记着，点一下就能连
};

struct NetStatus {
    bool wifi_present = false;     // 这台机器有没有无线网卡
    bool wifi_on = false;          // 网卡是开着的
    bool wifi_connected = false;
    std::string wifi_ssid;
    int wifi_quality = 0, wifi_level = 0;
    std::string wifi_ip;
    bool lan_present = false;      // 有没有有线网口
    bool lan_plugged = false;      // 网线插没插
    bool lan_dhcp = true;          // 地址是自动拿的（true）还是自己填的
    std::string lan_ip, lan_mask, lan_gw;
    std::string lan_name;          // 网口在系统里叫什么（「以太网」）；出错时说给人听
};

struct NetJob {
    enum Kind { Scan, Connect, Forget, Disconnect, WifiOn, WifiOff, LanDhcp, LanStatic };
    Kind kind = Scan;
    std::string ssid, password, ip, mask, gw;
};

// 地址怎么算合法：不碰系统，哪台机器上都一样，界面和命令都用它
bool valid_ipv4(const std::string& s);
// 掩码必须是前面一串 1、后面一串 0（255.255.255.0 行，255.0.255.0 不行）
bool valid_mask(const std::string& s);
// 网关要和本机在同一个网段，否则填了也出不去。网关留空 = 不设网关（直连 PC 时本来就不需要）
bool same_subnet(const std::string& ip, const std::string& gw, const std::string& mask);

// 这台机器能不能改网络（Windows 上 true）
bool net_supported();

// 交活儿给它、在自己的线程里一件一件做。整个程序就一个，用 NetAgent::instance()
class NetAgent {
public:
    static NetAgent& instance();

    // 现在什么样（直接问系统，很快）。改不了网络的机器上回一个全空的
    NetStatus status();
    // 上一次搜到的那些网络（没搜过就是空的）
    std::vector<WifiAp> networks();
    // 交一件事。正忙着就不收，why 里写着在忙什么
    bool submit(const NetJob& job, std::string* why);
    // doing 非空 = 正在做这件事（给人看的话）；做完了 doing 空，ok / last_error 是上一件事的结果
    void progress(std::string& doing, bool& ok, std::string& last_error);

    ~NetAgent();

private:
    NetAgent();
    NetAgent(const NetAgent&) = delete;
    NetAgent& operator=(const NetAgent&) = delete;
    struct Impl;
    Impl* p_;
};

}  // namespace tec
