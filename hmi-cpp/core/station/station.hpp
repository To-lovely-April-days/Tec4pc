// 整台设备（两个工位）的控温节拍：每 0.5 s 读一次数、两个工位各算一拍、把命令写下去。
// 界面和 TCP 不直接碰控制器：下命令走这里的 start / stop / set_setpoint，看数据取 snapshot()，都是线程安全的。
#pragma once
#include "channel_controller.hpp"
#include "device_health.hpp"
#include "reactor_hardware.hpp"
#include "../control/auto_tuner.hpp"
#include <functional>
#include <atomic>
#include <deque>
#include <mutex>
#include <string>
#include <vector>

namespace tec {

struct ChannelSnapshot {
    bool running = false;
    bool tuning = false;
    ControlMode mode = ControlMode::Off;
    double setpoint = 0;
    double tj = 0;
    std::optional<double> tr;
    double jacket_sp = 0;
    double duty = 0;                 // 设备占空比：正 = TEC 制冷，负 = 加热棒
    HeatSide side = HeatSide::Heater;
    bool output_on = false;
    // 外环的内部量（PID 整定页、诊断用）
    double b_hat = 0, tau_hat = 0, boost = 0, peak = 0;
    double setpoint_now = 0;         // 斜坡 / 曲线上这一拍的目标
    int segment = 0;                 // 结晶：第几段（从 0 数）
    double segment_remaining_s = 0;
    bool ramp_done = true, profile_done = false;
    std::vector<ProfileSegment> profile;   // 结晶模式在跑时：正在走的曲线；别的时候是空的
    double profile_start = 0;        // 那条曲线的起点温度
};

struct StationSnapshot {
    double t = 0;                    // 开机以来的秒数
    ChannelSnapshot ch[2];
    bool valve_open = false;
    bool chiller_run = false;
    double board_c = 0;
    std::optional<double> coolant_c;       // 冷媒温度；没接冷水机就是空的
    bool comm_ok = true;
    std::string problem;
};

// 安全限值，每个工位一组。超了就停止这一路的控温并报警（搅拌不归这里管，照常转）。
// 夹套的两条是设备底线，操作人改不了；釜内的两条和变温速率操作人可以在底线之内收紧。
struct SafetyLimits {
    double tr_min = -40.0, tr_max = 180.0;   // 釜内温度范围（℃）
    double tj_min = -40.0, tj_max = 200.0;   // 夹套温度范围（℃）。上限 200 是用户定的（玻璃釜 + 导热油）
    double rate_max_k_per_min = 0.0;         // 釜内变温速率上限（K/min，按最近 60 s 算）；0 = 不检测
    double tr_lost_grace_s = 30.0;
    double tc_max = 45.0;                    // 冷媒（冷水机冷却水）温度上限：正在用 TEC 制冷时水温超过它，热排不出去，停控并报警           // 需要釜内读数的控温方式下，釜内连续这么久读不到就停控
};

// 一条报警。触发后一直留着，直到操作人确认（设计稿「安全联锁」弹窗的「复位（确认）」）。
//
// 每条报警有一个稳定的 key（照 PR8 加氢仪的写法：ot:1 = 通道 1 釜内超温），说的是「哪一种情况」；
// id 说的是「这一次」。同一个 key 可以先后报好几次，每次一个新 id。PC 认报警靠 key，不靠中文那句话——
// 那句话会改措辞、会带实测值。全部 key 见 docs/通信协议.md 的「报警的 key」一节。
//
// 报警有两件事各自了结：情况没了（cleared：读数回到限值以内）和人确认过了（acked）。
// 两件都了结才算「过去了」（active = false）。触摸屏的弹窗只看 acked，和原来一样
struct Alarm {
    int id = 0;
    double t = 0;           // 控制核心的时间（开机以来的秒数）。重启前报的那些按墙上的钟折算过来，可能是负的
    int ch = 0;             // 0 / 1；−1 = 整机（比如温控器整个读不到）
    std::string key;        // 稳定的键：ot:1、ut:2、ot:tj:1、sensor:tr:1、sensor:tj:1、comm:rd105 …
    std::string title;      // 填好数的中文，如「Tr 超过上限 180.0 ℃（实测 180.6 ℃）」。记录和日志用这一份
    // 同一句话的「原句 + 数」两件：触摸屏换了别的语言时，界面拿原句去查词表，再把数填回去。
    // 核心自己不认得语言，只负责把原句和数分开交出去
    std::string title_t;    // 如「Tr 超过上限 {0} ℃（实测 {1} ℃）」
    std::vector<std::string> args;
    std::string action;     // 安全层做了什么，如「停止控温，搅拌保持」
    // 这一条有没有真把控温停掉。大多数报警是「先停控再报」的联锁，可设备通讯中断那几条只是报警、
    // 控温照常走——弹窗的红标题写着「停止控温」会骗人，所以这件事要说出来，不要靠认中文那句话
    bool stopped = true;
    bool acked = false;
    bool cleared = false;   // 触发它的那个情况已经没了（读数回到限值以内、通信恢复了）
    double raised_wall = 0, cleared_wall = 0, ack_wall = 0;   // 墙上的钟（1970 年起的秒数）；0 = 还没有
    std::string ack_by;     // 谁确认的：touch（触摸屏）/ pc:名字或地址
    bool active() const { return !acked || !cleared; }
};

// 报警的一次变化（报出来 / 情况没了 / 被确认），核心拿去存盘、记事件日志
enum class AlarmOp { Raise, Clear, Ack };
struct AlarmChange { AlarmOp op; Alarm alarm; };

struct StationEvent { double t; int ch; std::string text; };   // ch：0 / 1；−1 = 整机

class Station {
public:
    Station(ReactorHardware& hw, const GainTable& table, const ChannelConfig& cfg);
    Station(ReactorHardware& hw, const GainTable& table0, const GainTable& table1, const ChannelConfig& cfg0, const ChannelConfig& cfg1);
    void set_channel_config(int ch, const ChannelConfig& cfg);
    void start_tune(int ch, const TuneOptions& opt, const GainTable& existing_table, double fb_tw, double fb_tau);
    void stop_tune(int ch);
    TuneStatus tune_status(int ch) const;
    void start(int ch, ControlMode mode, double setpoint);
    void start(int ch, ControlMode mode, const Target& target);
    void start_reflux(int ch, double delta_k);
    void start_profile(int ch, const std::vector<ProfileSegment>& segs);
    void set_limits(int ch, const SafetyLimits& lim);
    SafetyLimits limits(int ch) const;
    std::vector<Alarm> alarms() const;          // 还没确认的在前
    // id < 0 = 全部确认。by：谁确认的（存进报警记录）。返回这一下真的被确认了的那几条的 id（已经确认过的不算）
    std::vector<int> ack_alarm(int id, const std::string& by = std::string());
    // 报警的变化（报出来、情况没了、被确认），按发生的顺序。核心每一拍取走一次去存盘
    std::vector<AlarmChange> take_alarm_changes();
    // 核心自己报的报警（不是安全层的联锁）：电脑断开、设备自己收尾之类。stopped = 这一条有没有停控温。
    // 同一个 key 还挂着没了结就不再报一条新的
    void raise_alarm(int ch, const std::string& key, const std::string& title_t, const std::vector<std::string>& args, const std::string& action, bool stopped);
    // 核心报的那条「情况没了」（比如电脑又连上了）。安全层自己那些 key 由 check_cleared 管，不走这里
    void clear_alarm(const std::string& key);
    // 开机时把存盘的报警放回来（还没了结的 + 最近的一些），id 从 next_id 接着往下发
    void restore_alarms(const std::vector<Alarm>& list, int next_id);
    // 墙上的钟。测试里换成假的
    std::function<double()> wall_clock;
    // 搅拌 / pH / 进料这几台通不通：它们不在控温这条线上，由主程序把这个问法接进来。
    // 「跑着跑着不答话了要报警」这件事只在 check_comm 一处做，免得同一件事在两个地方各报一次
    std::function<std::vector<DeviceHealth>()> aux_health;
    std::vector<DeviceHealth> health() const;    // 各台设备这会儿通不通（「通信设置」页上每行的状态）
    void set_setpoint(int ch, double setpoint);
    void stop(int ch);
    bool water_settling() const { return hw_.water_settling(); }      // 只许在跑 step() 的那个线程里问
    StationSnapshot snapshot() const;
    std::vector<StationEvent> take_events();

    // 在控制那把锁里面做一件事（换增益表之类要保证这时候没有哪一拍正算到一半）
    void locked(const std::function<void()>& f) { std::lock_guard<std::mutex> g(m_); f(); }
    void step();                     // 跑一拍。测试里直接调；真机上由 run() 按节拍调
    void run(const std::atomic<bool>& quit);   // 按 0.5 s 的节拍一直跑到 quit 为真；退出前把两个工位都停掉

    int max_comm_failures = 6;       // 连续这么多拍读不到温控器（约 3 s）就停控：读不到温度还继续出力是不能接受的

private:
    void stop_locked(int ch, const std::string& why);
    void started_locked(int ch, const char* what);
    void check_safety(int ch, double t, const ReactorReadings& r);
    void check_comm(double t, const std::vector<DeviceHealth>& now);
    // 「某台设备通讯中断」这条报警：已经报过还没了结就不重复报
    void note_comm_lost(double t, const std::string& key);
    bool alarm_pending(const std::string& key) const;
    bool cooling_now(int ch) const;          // 这一路正在用 TEC 制冷
    void trip(int ch, double t, const std::string& key, const std::string& title_t, const std::vector<std::string>& args = {});
    void raise_locked(int ch, double t, const std::string& key, const std::string& title_t, const std::vector<std::string>& args, const std::string& action, bool stopped = true);
    void check_cleared(bool ok, const ReactorReadings& r);
    double wall() const;
    SafetyLimits lim_[2];
    std::vector<Alarm> alarms_;
    std::vector<AlarmChange> alarm_changes_;
    // 釜内温度最近 60 s 的读数，不管在不在控温都记：变温速率那条报警「情况没了没有」要靠它判断
    std::deque<std::pair<double, double>> rate_hist_[2];
    int next_alarm_ = 1;
    double tr_missing_since_[2] = {-1, -1};
    std::vector<DeviceHealth> health_;       // 上一拍各台设备通不通（拿来比出「刚断的那一台」）
    bool chiller_down_ = false;              // 冷水机这会儿不答话。正在用 TEC 制冷的通道要停（见 check_safety）
    std::deque<std::pair<double, double>> tr_hist_[2];
    ReactorHardware& hw_;
    ChannelConfig cfg_[2];
    ChannelController ctl_[2];
    AutoTuner tuner_[2];
    mutable std::mutex m_;
    StationSnapshot snap_;
    std::deque<StationEvent> events_;
    bool begun_[2] = {false, false};         // 这一次「开始」的初始化做过了没有
    // 设备这一路上可能还在出力（还没成功关过）。和 begun_ 是两回事：正在控着时又开始一次，begun_ 清掉了，设备可还在出力。
    // 开机时当它是 true：上一次程序要是被杀掉的，TEC 可能还开着，头一拍先关一遍
    bool device_active_[2] = {true, true};
    long starts_[2] = {0, 0};                // 第几次「开始」：写设备的时候没拿锁，中间又来一次开始要认得出来
    bool last_valve_[2] = {false, false}, last_chiller_[2] = {false, false};   // 这一路上一次要的水：这一拍没读到数、或者输出还没关成，就照旧
    int tj_missing_[2] = {0, 0};             // 在控的时候夹套连续几拍没有读数
    // 开机以后这一路的输出确认关过没有。没确认之前，上一次留下的水（冷水机、水阀）原样不动
    bool known_off_[2] = {false, false};
    double chiller_last_run_ = -1e9;         // 冷水机最后一次还要它转的时刻：它停稳之前水阀不能关
    int fails_ = 0;
    long k_ = 0;
};

}  // namespace tec
