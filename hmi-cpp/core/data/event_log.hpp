// 整机的事件日志：谁（触摸屏 / 哪台 PC / 核心自己）在什么时候做了什么、出了什么事。
// 和每一炉里的 events.csv 不是一回事：那个只在这一炉跑着时记、跟着这一炉走；这个整机一直记，PC 用 events 命令来取。
//
// 存盘：<数据目录>/events/YYYY-MM-DD.jsonl（按本地日期一天一个文件），一行一条：
//   {"id":1203,"t":"2026-11-29T14:03:12+11:00","wall":…,"ch":1,"source":"pc","who":"实验室电脑","kind":"seq.start","text":"…","run":"…"}
// id 重启以后接着往下数（开机时把盘上的都扫一遍，取最大的那个），永远不回头、不重复：PC 拿「上次看到哪一条」来接着要。
// 现场那台工控机没有电池，断电开机时钟会回到 2000 年——文件名会乱，但 id 不受影响，取的时候按 id 排，不按文件名。
#pragma once
#include <deque>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

namespace tec {

struct EventRec {
    long long id = 0;
    double wall = 0;               // 墙上的钟（1970 年起的秒数）
    int ch = 0;                    // 1 / 2；0 = 不属于哪个通道（整机）
    std::string source;            // touch / pc / core
    std::string who;               // PC 的名字或地址；触摸屏和核心是空的
    std::string kind;              // seq.start、alarm.raised …（见 docs/通信协议.md）
    std::string text;              // 给人看的中文
    std::string run;               // 那时这个通道正在记的那一炉（runs.list 里的 id）；没有是空的
    int alarm_id = 0;              // 报警那几种事件：哪一条报警
    std::string alarm_key;
};

class EventLog {
public:
    explicit EventLog(const std::string& data_dir);
    long long add(EventRec e);                       // id 和 wall 由这里填（wall 已经填了的照用）；返回分到的 id
    struct Page { std::vector<EventRec> events; long long last_id = 0; bool more = false; };
    // after_id 给了：id 比它大的，从旧到新，最多 limit 条；more = 后面还有（last_id 是这一页最后一条，接着拿它来要）。
    // 没给：最新的 limit 条（从旧到新）。ch = 0 是两个通道加整机的全要，1 / 2 只要这个通道的
    Page query(std::optional<long long> after_id, size_t limit, int ch) const;
    long long last_id() const;
    static std::string to_json_line(const EventRec& e);     // 存盘那一行（不带换行），也是 events 命令里每一条的样子

private:
    struct FileIdx { std::string path; long long first = 0, last = 0; };
    std::vector<EventRec> read_file(const std::string& path) const;
    std::vector<EventRec> scan_after(long long after_id) const;      // 盘上 id > after_id 的全部，按 id 排
    std::string dir_;
    mutable std::mutex m_;
    long long last_ = 0;
    std::deque<EventRec> mem_;                       // 最近的 kMem 条，常用的「从上次那条往后要」不用读盘
    std::vector<FileIdx> files_;
    std::string cur_path_;
    bool need_nl_ = false;
    static constexpr size_t kMem = 2000;
};

}  // namespace tec
