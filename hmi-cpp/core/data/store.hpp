// 配方库和设置的存盘。都是 json 文本文件，放在数据目录下：
//   recipes/<名字>.json        配方库：一个配方 = 一个任务序列（不分通道，两个通道都能装）
//   sequence-ch1.json / -ch2   每个通道现在编着的那个序列（断电重启还在）
//   settings.json              设置：通信、安全限值、搅拌电机、加料、快速升温等
// 设置都在界面上改（用户的习惯：不到现场改文件），这里只管读写。
#pragma once
#include "../sequence/sequence.hpp"
#include "../station/aux_hardware.hpp"
#include "../station/station.hpp"
#include <string>
#include <vector>

namespace tec {

struct RecipeInfo { std::string name; int steps = 0; double est_minutes = 0; std::string saved; };

class RecipeStore {
public:
    explicit RecipeStore(const std::string& data_dir) : dir_(data_dir) {}
    std::vector<RecipeInfo> list() const;                          // 最近存的在前
    bool load(const std::string& name, std::vector<Step>& out) const;
    bool save(const std::string& name, const std::vector<Step>& steps) const;
    bool remove(const std::string& name) const;
    bool load_channel(int ch, std::vector<Step>& out) const;       // ch：0 / 1
    bool save_channel(int ch, const std::vector<Step>& steps) const;
    // 每个通道手动用的那条结晶曲线（设备控制页「结晶」模式编的）：存盘，重启后还在
    bool load_profile(int ch, std::vector<ProfileSegment>& out) const;
    bool save_profile(int ch, const std::vector<ProfileSegment>& segs) const;

private:
    std::string dir_;
};

// 一台设备的通信参数（设置 → 通信设置 → 硬件通信里的一行）
struct DeviceComm {
    std::string key;            // rd105 / io8r / chiller / tr / ph1 / ph2 / stir1 / stir2 / feed
    std::string label;          // 界面上显示的名字
    bool enabled = true;
    std::string port;
    int baud = 9600;
    char parity = 'N';
    int stop_bits = 1;
    int station = 1;
    int poll_ms = 1000;
    // 下面两项排在最后，是为了让 AppSettings::defaults() 里那张出厂接线表不用跟着改——
    // 出厂本来就没有标定过 USB 口。
    //
    // usb_id：记住的 USB 口身份（设备实例 ID）。非空时开机先按它反查今天这台是哪个 COM——
    // COM 号是 Windows 按枚举顺序发的，会平移；USB 的物理位置不会（见 io/serial_ports.hpp）。
    // 空 = 还没标定过这台，只能认死上面那个 port
    std::string usb_id;
    std::string usb_name;       // 设备管理器里那串名字，只给人看（「USB-Enhanced-SERIAL-A CH344」）
};

struct TcpSettings {
    bool enabled = true;
    int port = 5020;
    int timeout_s = 10;         // 超过这么久没收到 PC 的任何东西就算它掉线
    bool allow_remote_control = true;
    // Helm 在控制一个工位（flow.begin）时电脑断了：先报警、保持，等这么久还连不上，设备自己回到那个流程的安全温度。
    // 这是缺省值，每个流程下发时可以带自己的（用户 2026-12-01 定的）
    int reconnect_wait_s = 300;
};

// 每个工位独立的一套控温与自整定硬件特征参数（两路夹套或反应釜规格可能不同，分开存盘）
struct ChannelTuneParams {
    double fast_boost_max = 60.0;   // 快速升温加码上限（K）；0 = 不加码
    double tw = 35.0;               // 夹套 → 釜内壁热滞后（s）；干式模块默认 35 s，自整定带液时自动实测更新
    double tau = 880.0;             // 釜内时间常数起点（s）；自整定带液时自动实测更新
    double rc_nom = 0.185;          // TEC + 冷却水热夹套标称下拉速率（K/s）；自整定制冷段自动实测更新
    double heater_mom_gain = 3.2;   // 满功率电热棒关断后的余热冲高估计（K）；自整定加热段自动实测更新
    std::string tuned_at;           // 最近一次完成自整定的时间（空 = 未整定过）
};

struct AppSettings {
    std::vector<DeviceComm> devices;
    TcpSettings tcp;
    SafetyLimits limits[2];
    StirMotor stir[2];
    AuxConfig aux;
    DoMap do_map;
    // 兼容旧字段：默认与通道 1 的 fast_boost_max 同步；实际各通道独立读 tune[0] / tune[1]
    double fast_boost_max = 60.0;
    ChannelTuneParams tune[2];
    std::string vessel[2] = {"250 mL 玻璃釜", "250 mL 玻璃釜"};
    // 这一路的釜上有没有装釜内温度探头 / pH 电极。没装就别在屏上占着一个「——」——
    // 设备控制页上那两个开关管的就是这个（用户 2026-11-27）。只管屏上显不显示，不影响控温怎么算：
    // 真没插探头，温控器那边本来就读不到数。核心替触摸屏存着，重启以后还是上次那一套（和 vessel、ui_lang 一样）
    bool show_tr[2] = {true, true};
    bool show_ph[2] = {true, true};
    // 默认安全温度：Helm 的流程没带自己的安全温度时用。流程中途停止、出错、电脑断开太久，就把这个工位转到这个温度（尽快）
    double safe_temp[2] = {25.0, 25.0};
    // 触摸屏界面用哪种语言（zh / en / ja / ko / de / fr / es / ru）。核心自己不看它，只负责存着，
    // 好让界面重启、换人开机以后还是上次那一种。PC 工作站有自己的语言设置，不跟这个走
    std::string ui_lang = "zh";
    // 这台设备叫什么（PC 上的设备列表、hello 的应答里显示的就是它）。只能在触摸屏上改（sys.set_name）：
    // 一个车间里好几台，名字是人在机器跟前对着贴纸起的，不该让网上随便哪台 PC 改掉
    std::string device_name = "合成工作站";
    static constexpr size_t kDeviceNameMax = 32;   // 最多 32 个字（按字数，不按字节）

    static AppSettings defaults();                                 // 现场那台的接线（COM7 / COM8 / COM3 / COM12 / COM13 / COM14 / COM11 / COM15）
    static AppSettings load(const std::string& data_dir);          // 文件没有或坏了就用缺省值
    bool save(const std::string& data_dir) const;
    const DeviceComm* device(const std::string& key) const;
};

// 给 TCP 用的：序列 ⇄ json 文本
std::string steps_to_json(const std::vector<Step>& steps);
bool steps_from_json(const std::string& text, std::vector<Step>& out);
double estimate_minutes(const std::vector<Step>& steps);          // 估一下整个序列要多久（尽快到达的温度步不知道多久，按 0 算）

}  // namespace tec
