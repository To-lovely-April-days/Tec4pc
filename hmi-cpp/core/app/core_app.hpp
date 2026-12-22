// 控制核心：把控温、搅拌和加料、序列、记录、配方库、设置都拢在一起，对外只有两个入口：
//   tick()            每 0.5 s 一拍（节拍线程调）
//   handle(一行 json)  收一条命令，回一行 json（TCP 服务和本机界面都走它）
// 触摸屏界面和 PC 工作站用的是同一套命令，所以两边看到的、能做的完全一样。
//
// 命令和应答都是一行一条的 json。命令：{"cmd":"名字", ...参数, "id":可选}；应答：{"ok":true, ...} 或 {"ok":false,"error":"原因"}，带回 id。
// 命令清单见 core_app.cpp 里 handle() 上面的表。
#pragma once
#include <map>
#include "port_scan.hpp"
#include "../../net/net_config.hpp"
#include "../../third_party/nlohmann/json.hpp"
#include "../data/alarm_store.hpp"
#include "../data/user_store.hpp"
#include "../data/event_log.hpp"
#include "../data/run_recorder.hpp"
#include "../data/store.hpp"
#include "../sequence/sequence.hpp"
#include "../station/aux_runner.hpp"
#include "../station/station.hpp"
#include <chrono>
#include <atomic>
#include <functional>
#include <deque>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace tec {

class CoreApp {
public:
    // hw / aux：真设备或仿真；data_dir：放设置、配方、记录的目录
    CoreApp(ReactorHardware& hw, AuxHardware& aux, const std::string& data_dir, const std::string& gain_table_path);
    ~CoreApp();
    void tick();
    // remote = true：命令是从 TCP 来的（PC）。设置里关了「允许远程控制」时，远程只能看、不能下会改变设备状态的命令
    // from = 这一行是谁发来的（PC 的地址）。本机界面不用填；主程序自己下的（退出前停机那几条）填 "core"，
    // 事件日志里记成「核心自己做的」，不记成有人在触摸屏上点的。
    // 记它是为了顶栏那块「PC 控制中 · 谁」的牌子：现场要一眼看出炉子这会儿听谁的（用户 2026-11-29）
    std::string handle(const std::string& line, bool remote, const std::string& from = std::string());
    double period_s() const { return cfg_[0].inner_period_s; }
    bool water_open() const { return station_->snapshot().valve_open || station_->water_settling(); }     // 冷却水阀还开着没有：主程序退出前要等它关上
    // 主程序要退出了：从这一刻起 tick 只管把设备停下来、等水阀关上，序列和 Helm 流程都不再往下走，
    // 哪条路又让控温开起来了也立刻停掉。不这样的话，等关阀的这几十秒里 Helm 流程的「等重连」要是刚好到点，
    // 会自己转去安全温度，程序跟着就退了，加热没人管
    void leave() { leaving_ = true; }
    bool pump_unsettled() const { return aux_->pump_unsettled(); }        // 加料泵还没确认停下来：退出前也要等
    const AppSettings& settings() const { return settings_; }
    // 触摸屏要不要先登录才能操作。真机上的主程序开着它；测试和「--no-login」不开，那时候和没有账号这回事之前一样。
    // 做成开关而不是写死：账号是 2026-12-01 才加的，原来那几百条测试都是不登录直接下命令的
    void require_login(bool on) { std::lock_guard<std::mutex> g(m_); require_login_ = on; }
    size_t gain_rows(int ch = 0) const { return (ch >= 0 && ch < 2) ? table_[ch].rows().size() : 0; }      // 0 = 增益表没装上，内环不出力（主程序开机要喊一声）
    std::string data_dir() const { return dir_; }
    // 通信设置页要看的东西（各设备连没连上、连着哪些 PC、本机地址）核心自己不知道，由主程序接进来：返回一个 json 对象的文本
    std::function<std::string()> comm_info;
    // 真串口只有 Windows 有，核心自己不建，由主程序接进来：自动检测要靠它一个口一个口地开。
    // 不接（仿真、测试）= 这台机器上没有真串口可扫，自动检测会如实说不能扫
    PortOpenFn open_serial;
    // 自动检测要独占串口，可那些口平时都在主程序手上开着（Windows 上串口是独占打开的，同一个进程
    // 再开一次也会被拒）。扫之前调一次 (true) 让主程序把口全关掉，扫完调一次 (false) 开回来。
    // 不接（仿真、测试）= 本来就没有占着谁，扫描照跑
    std::function<void(bool release)> lend_ports;
    // 退出控制核心（sys.exit）时调它：核心自己不知道怎么结束进程，由主程序把自己的主循环停掉。
    // 不接 = 这个程序不支持退出（嵌在别人里跑的时候），sys.exit 会如实拒绝
    std::function<void()> on_exit;
    // 重启控制核心（sys.restart）：和 on_exit 一样由主程序执行——停好机、把串口和端口都还掉，
    // 再把自己原样启动一遍。改完设备串口要重启才生效，自动检测点「应用」以后就走这里，不用人去敲命令。
    // 不接 = 这个程序不支持重启，sys.restart 会如实拒绝
    std::function<void()> on_restart;
    // 「重新生成证书」（设置页上那个按钮）：换一张新的自签证书，返回新指纹；失败返回空串、error 里是原因。
    // 证书在主程序手里（核心不碰网络），所以和上面几个一样由主程序接进来。
    // 不接（仿真、测试）= 这台机器上没有证书，命令会如实拒绝
    std::function<std::string(std::string* error)> regen_cert;
    // 网络设置（连 WiFi、给有线网口写死一个 IP）：核心不碰系统，和证书、串口一样由主程序接进来。
    // 做一件事要几秒，所以 submit 是「交进去就回来」，做到哪儿从 progress 里问（见 net/net_config.hpp）。
    // 不接（仿真、测试）= 这台机器上改不了网络，net.* 命令会如实拒绝
    struct NetHooks {
        std::function<NetStatus()> status;
        std::function<std::vector<WifiAp>()> networks;
        std::function<bool(const NetJob&, std::string*)> submit;
        std::function<void(std::string& doing, bool& ok, std::string& last_error)> progress;
        explicit operator bool() const { return status && networks && submit && progress; }
    };
    NetHooks net;
    // 不空 = 控温用的设备没连上（主程序开机时发现的），里面是原因。这时核心照常跑、照常答命令，只是不收开始控温 / 开始序列
    std::string offline_reason;
    static constexpr const char* kVersion = "0.1.0";      // 控制核心的版本号（系统设置页、PC 端都看它）

private:
    // 趋势曲线用的最近几小时读数：不管有没有在控温都记，每 2 秒一点，只放内存里（重启就从头记；一炉的完整数据在记录文件里）
    struct TrendPoint { double t = 0; long long wall = 0; double tr = 0, tj = 0, tj_sp = 0, sp = 0, ph = 0, rpm = 0; bool on = false; };
    static constexpr size_t kTrendMax = 5400;      // 2 秒一点 × 5400 = 3 小时
    struct Chan {
        std::unique_ptr<StationChannelOps> ops;
        std::unique_ptr<SequenceRunner> seq;
        std::unique_ptr<RunRecorder> rec;
        double rec_t0 = 0;
        int last_step = -1;
        double step_t0 = 0;
        bool was_active = false;
        std::string run_name;
        std::vector<ProfileSegment> manual_profile;     // 这个通道手动用的结晶曲线（存盘的那一份）
        std::deque<TrendPoint> trend;
        struct Mark { double t; long long wall; std::string text; };
        std::deque<Mark> marks;                         // 操作人在趋势图上打的时间标记（最近 200 个，只在内存；这一炉在跑时同时记进事件日志）
        bool lamp = false;                              // 照明的开关状态。现在只记状态，还没接到哪一路输出上（用户 2026-11-24：通信以后再接）
        // Helm 接管着这个工位（flow.begin 到 flow.end / flow.ack，用户 2026-12-01 定的）：
        // 带仪器、逻辑的流程只在 Helm 里跑，Helm 一次给这个工位下一步（flow.step），设备照常自己跑这一步，
        // 做完就保持，等电脑下下一步。电脑断了：先报警、保持，等 wait_s 还连不上，设备自己回到这个流程的安全温度
        struct Flow {
            bool on = false;
            std::string name, label, owner;             // 流程名、正在做的这一步（Helm 起的名）、哪台电脑（它的地址）
            double safe_temp = 25.0, wait_s = 300.0;    // 这个流程的安全温度、电脑断开后等重连多久
            double last_seen = 0;                       // 最近一次收到那台电脑的任何东西（读状态也算）
            enum class Link { Ok, Lost, SelfEnded } link = Link::Ok;
            double lost_since = 0;
            std::string local_action, local_who;        // 触摸屏上有人按了停止 / 暂停 / 接手：Helm 连回来要看到，不能接着往下跑
            std::string ended_why;                      // 设备自己收尾了：为什么
        };
        Flow flow;
    };
    // 自动检测在自己的线程上跑（一个口几百毫秒，八个口几秒，不能卡住 0.5 s 一拍的控制循环）。
    // 界面开扫以后每隔一会儿问一次 ports.scan.status 拿进度和结果。
    struct Scanner {
        std::thread th;
        std::mutex mu;
        bool running = false, want_stop = false, has_result = false;
        int done = 0, total = 0;
        std::string now_port;
        double started = 0;
        std::vector<ScanHit> hits;
        ~Scanner() { if (th.joinable()) th.join(); }
    };
    Scanner scan_;
    // 扫描期间串口全让给扫描了，这段时间一拍也不要去问设备（问了只会一路报读不到，还会白记一堆没用的点）
    std::atomic<bool> leaving_{false};       // 主程序正在退出（见 leave()）
    std::atomic<bool> scanning_{false};

    void record(double t);
    void begin_run(int ch, const std::string& name, double t);
    // ── 事件日志（events 命令）和报警存盘 ──
    // ch0：0 / 1 是通道，−1 是整机。source：touch / pc / core；who：PC 的名字或地址
    void log_event(int ch0, const std::string& source, const std::string& who, const std::string& kind, const std::string& text,
                   int alarm_id = 0, const std::string& alarm_key = std::string());
    // 几种固定说法的事件（一炉开始 / 结束、自整定完成、改名）：话怎么写在 core_events.cpp 里
    void note_event(int ch0, const std::string& source, const std::string& who, const std::string& kind, const std::vector<std::string>& args);
    // 一条做成了的命令记进事件日志。CmdCtx 是下命令之前的样子（本来就没在做的「停」不记）
    struct CmdCtx { bool was_running = false, was_dosing = false, seq_busy = false, needs_ch = false, was_remote_ok = true; SeqState ss = SeqState::Idle; };
    void log_command(const std::string& cmd, const nlohmann::json& q, const nlohmann::json& r, int c, const CmdCtx& x, const std::string& src, const std::string& who);
    // 把 Station 攒下的报警变化存盘、记事件（报出来、情况没了记成核心的事；确认记成 source / who 的事）
    void drain_alarms(const std::string& source = "core", const std::string& who = std::string());
    // 每一拍比一比序列和加料的状态，变了就记一条（换步、做完、出错、等人确认、加料开始 / 结束）
    void watch_changes();
    // Helm 接管的那几个工位：电脑多久没说话了，该报警的报警、该自己收尾的收尾（每拍调，拿着 m_）
    void flow_watch(double t);
    Text chiller_problem() const;               // 冷水机启用了却用不了的原因；空 = 没毛病（或者没启用）
    bool scan_blocked() const;                  // 有东西在跑，不许占串口做自动检测
    // 收尾：序列记成结束、停加料、转到这个流程的安全温度（尽快），搅拌不动。电脑断开太久和 Helm 走「中途停止」都走这里
    void flow_safe_stop(int c, double t, const std::string& why);
    nlohmann::json flow_json(int c, double t) const;
    static std::string step_line(const Step& s);       // 一步写成一句话（core_events.cpp 里那张表）
    static std::string num_text(double v);             // 一位小数
    std::string who_of(bool remote, const std::string& from) const;     // 要拿着 m_ 调
    // ── 账号（auth.* 是触摸屏登录用的，user.* 是 PC 工作站管账号用的；都在 core_auth.cpp）──
    // PC 管账号那几条带的管理员账号密码：在核心大锁外面先验好（两万遍哈希，拿着锁算会挡住节拍线程）。
    // 输错按 PC 的地址记：连着错 5 次锁这台电脑 5 分钟——不算在管理员账号头上，不然局域网里谁都能把触摸屏上的管理员锁住
    struct AdminCheck { bool ok = false; Text why; User admin; std::string tried; };
    AdminCheck pc_admin_check(const nlohmann::json& q, const std::string& from);      // 不拿 m_ 调（里面自己拿）
    struct PcFails { int n = 0; double until = 0; };
    std::map<std::string, PcFails> pc_fails_;          // PC 地址 → 管账号时连着输错几次、锁到什么时候（m_ 护着）
    nlohmann::json handle_auth(const std::string& cmd, const nlohmann::json& q, bool remote, const std::string& from, const AdminCheck* pre = nullptr);
    // 这条命令现在让不让下（要登录、角色够不够）；让下是空的 Text
    Text login_refusal(const std::string& cmd, const nlohmann::json& q, bool remote, const std::string& from) const;     // 要拿着 m_ 调
    nlohmann::json auth_json() const;                  // state 里的 auth 那一项
    const User* op() const;                            // 触摸屏上现在登录着的人；没人登录是 nullptr
    std::unique_ptr<UserStore> users_;
    std::string op_id_;                                // 触摸屏上现在登录着谁（账号名）；空 = 没人登录
    bool require_login_ = false;
    // 暂停着改序列时用的两样（都在 core_events.cpp）：
    // 一步里的数出没出范围（没出是空的 Text；n = 第几步，从 1 数）；改动写成一句给人看的话（没改动是空的）
    static Text step_out_of_range(const Step& s, int n, const SafetyLimits& lim);
    static std::string seq_edit_text(const std::vector<Step>& before, const std::vector<Step>& after, int first);
    // 不拿核心那把大锁的几条只读命令：读文件、翻日志可能要好一会儿，不能挡着节拍线程
    bool handle_unlocked(const std::string& cmd, const nlohmann::json& q, nlohmann::json& r, bool remote, const std::string& from);
    ChannelConfig make_channel_cfg(int ch) const;
    void check_tune_done(double t);
    std::string state_json();

    std::string dir_, gain_path_[2];
    AppSettings settings_;
    // 「这会儿是哪台 PC 在控制」：PC 下过一条会改东西的命令就记一笔，过一分钟没再下就算它撒手了。
    // 名字优先用 PC 自报的（hello 命令），没自报过就显示它的地址
    struct PcControl { double t = -1e9; std::string who; };
    PcControl pc_;
    std::map<std::string, std::string> pc_names_;      // 地址 → 它自报的名字
    // 开机那一刻的设备参数。设备是开机时连的，之后改设置不会重连，所以「这台连上没有」说的
    // 一直是开机那一套参数的结果。改过以后再拿那个结果当真就会骗人——现场把冷水机启用了，
    // 屏上还写着「未启用」（用户 2026-11-27）。所以留一份底，和现在的一比就知道该说「要重启」
    std::vector<DeviceComm> boot_devices_;
    GainTable table_[2];
    ChannelConfig cfg_[2];
    bool tune_saved_[2] = {false, false};
    RecipeStore recipes_;
    std::unique_ptr<Station> station_;
    std::unique_ptr<AuxRunner> aux_;
    Chan ch_[2];
    std::chrono::steady_clock::time_point started_ = std::chrono::steady_clock::now();
    std::unique_ptr<EventLog> events_;
    std::unique_ptr<AlarmStore> alarm_store_;
    SeqState seen_seq_[2] = {SeqState::Idle, SeqState::Idle};     // 上一拍看到的序列状态、第几步、在不在加料
    int seen_step_[2] = {-1, -1};
    bool seen_dose_[2] = {false, false};
    std::mutex m_;            // 护着序列、记录、设置；Station 和 AuxRunner 自己有锁
    long k_ = 0;
};

}  // namespace tec
