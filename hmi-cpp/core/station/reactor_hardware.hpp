// 把控温主循环接到真设备上的那一层：读数从哪来、命令写到哪去。
// 抽成一个接口，是为了控制核心的其余部分（主循环线程、序列、通信）不接硬件也能跑、能测。
#pragma once
#include "../util/flaky.hpp"
#include "channel_controller.hpp"
#include "device_health.hpp"
#include <optional>
#include <stdexcept>
#include <string>

namespace tec {

class Rd105;
class Io8r;
class YudianProbe;
class Chiller;

struct ReactorReadings {
    double tj[2] = {0, 0};              // 两个工位的夹套温度；没接探头是 NaN
    std::optional<double> tr[2];        // 两个工位的釜内温度；读不到 / 探头故障就空着
    double board_c = 0;                 // 温控器板上温度
    std::optional<double> coolant_c;    // 冷媒温度 = 冷水机的冷却水温度；没接冷水机 / 读不到就空着
    std::string problem;                // 这一拍读数出的问题（空 = 正常）
};

// 继电器模块上每一路接的是什么（从 0 数）。现场接线：加热棒 DO0 / DO1，TEC 功率 DO7 / DO6，冷却水阀 DO4。
// DO2 / DO3 是使能继电器：程序绝不去关它们（用户定的），所以这里根本没有它们的位置。
struct DoMap {
    int heater[2] = {0, 1};
    int tec[2] = {7, 6};
    int water = 4;
};

class ReactorHardware {
public:
    virtual ~ReactorHardware() = default;
    virtual ReactorReadings read() = 0;
    // ch：0 = 工位 A，1 = 工位 B。正在控着的时候又「开始」一次也走这里（序列换温度步就是这样）：设备上可能还在出力
    virtual void begin_control(int ch) = 0;
    virtual void apply(int ch, const ChannelCommand& cmd) = 0;      // 每拍一次
    virtual void end_control(int ch) = 0;                           // 停控：输出关、这一路的加热棒和 TEC 继电器断开
    virtual void set_water(bool valve_open, bool chiller_run) = 0;  // 冷却水阀整机只有一只，两个工位谁要都开
    // 刚开机、上一次留下的水阀还没处理完（等冷水机停稳再关）。这时候退出要接着等，不然阀没人关
    virtual bool water_settling() const { return false; }
    // 这几台设备现在通不通（见 device_health.hpp）。默认什么都不报：测试里的假硬件不管这件事
    virtual std::vector<DeviceHealth> health() const { return {}; }
};

// 温控器或继电器模块没连上时顶在那里的「空设备」：读数一律报读不到，什么都不往外写。
// 有了它，控制核心在串口配错的时候也能起来——不能控温，但触摸屏还连得上、还能进「通信设置」把串口改对。
class OfflineReactorHardware : public ReactorHardware {
public:
    explicit OfflineReactorHardware(std::string why) : why_(std::move(why)) {}
    ReactorReadings read() override { throw std::runtime_error(why_); }
    void begin_control(int) override { throw std::runtime_error(why_); }
    void apply(int, const ChannelCommand&) override {}
    void end_control(int) override {}
    void set_water(bool, bool) override {}
private:
    std::string why_;
};

class RealReactorHardware : public ReactorHardware {
public:
    // yudian / chiller 可以没有（给 nullptr）：没有釜内探头就只能夹套控温；没接冷水机串口就只管阀
    RealReactorHardware(Rd105& rd, Io8r& io, YudianProbe* yudian, Chiller* chiller, const DoMap& map = {});
    ReactorReadings read() override;
    void begin_control(int ch) override;
    void apply(int ch, const ChannelCommand& cmd) override;
    void end_control(int ch) override;
    void set_water(bool valve_open, bool chiller_run) override;
    bool water_settling() const override { return valve_ == -1 && boot_wait_ > 0; }
    std::vector<DeviceHealth> health() const override;

private:
    void relay(int index, bool closed);
    void output_off(int ch);            // 占空比清 0、关输出
    Rd105& rd_;
    Io8r& io_;
    YudianProbe* yudian_;
    Chiller* chiller_;
    DoMap map_;
    // 下面几个记的都是「设备现在是什么样」。写之前先改成「不知道」，写成了才记新的：应答丢了的时候设备可能已经照做了，
    // 还按老样子记着的话，下一次要的刚好和老样子一样，这一句就再也不发了（显示在加热、继电器却断着；TEC 在出力、水阀却关着）
    int enabled_[2] = {0, 0};           // 0 输出关着，1 开着，−1 不知道
    int side_[2] = {-2, -2};            // −2 不知道（程序刚起来，上一次怎么走的不清楚），−1 两只都断着，0 加热棒合着，1 TEC 合着
    int settle_[2] = {0, 0};            // 还要空过几拍才许动继电器：关了输出要等 1 s（0.5 s 一拍，空两拍）
    int valve_ = -1, chiller_run_ = -1; // 0 关，1 开；水阀：−1 = 开机到现在还没写过，−2 = 写了没答话；冷水机：−1 = 不知道
    int water_ticks_ = 0;               // 水阀确认打开以后过了几拍（0.5 s 一拍）
    int chiller_want_ = -1;             // 上一次要冷水机停还是转
    int chiller_tries_ = 0, chiller_next_ = 0;      // 刚变过以后还有几次不等「晾一会儿」的机会、隔几拍再试
    bool boot_checked_ = false;
    int boot_wait_ = 60;                // 开机后过这么多拍（0.5 s 一拍，共 30 s）才许写关阀
    int coolant_tick_ = 0;              // 冷水机水温不用每拍都读（它变得慢，串口也慢）：四拍读一次
    // 读不到的先晾 10 秒再问：釜内探头没接的时候，每拍都要为它白等两秒，控温循环就跑不到点上
    //（夹套那一路是温控器给的，不走这里；温控器和继电器是控温的命根子，不晾）
    Flaky gate_tr_;
    // 冷水机晾得比别人久一点（30 s）：它不答话多半是没接 / 口配错，不会十秒内自己好；
    // 而每试一次就是一个超时加重试（非关键设备 300×2），试得勤了整拍都慢
    Flaky gate_coolant_{3, 30.0};
    std::optional<double> coolant_;
    // 温控器是控温的命根子，没有「晾一会儿」这回事（读不到就一路往上抛，连着几拍由 Station 停控）。
    // 可「现在通不通」这件事还是要报出来，不然屏上那张设备表永远写着开机时的「正常」
    bool rd_ok_ = true;
    std::string rd_why_;
};

}  // namespace tec
