// 报警记录存盘：<数据目录>/alarms.jsonl，一行一条 json，只往后追加：
//   {"op":"raise","id":12,"key":"ot:1","ch":1,"wall":…,"t":"2026-11-29T14:03:12+11:00","title":…,"title_t":…,"args":[…],"action":…}
//   {"op":"clear","id":12,"wall":…,"t":…}
//   {"op":"ack","id":12,"wall":…,"t":…,"by":"touch"}
// 为什么是追加的流水、不是一份「现在的报警表」：断电只会丢最后一行，前面的不会坏；
// 报出来、没了、被谁确认，每一下都留着底，事后查得清。
// 开机时把整份读一遍、按 id 叠起来（报警很少，一年也就几百行），内存里留一份全的，翻历史不用再读盘。
#pragma once
#include "../station/station.hpp"
#include <map>
#include <mutex>
#include <string>
#include <vector>

namespace tec {

class AlarmStore {
public:
    explicit AlarmStore(const std::string& data_dir);
    void record(const AlarmChange& c);                 // 追加一行并更新内存里那份
    int max_id() const;                                // 存过的最大 id；一条都没有是 0
    // 开机放回 Station 的那些：还没了结的全要，再加上最近的，凑够 n 条。按 id 从小到大
    std::vector<Alarm> recent(size_t n) const;
    // 翻历史：id 比 before_id 小的（before_id <= 0 = 从最新的翻起），最新的在前，最多 limit 条。more = 后面还有更早的
    std::vector<Alarm> history(int before_id, size_t limit, bool* more) const;
    size_t size() const;

private:
    std::string path_;
    mutable std::mutex m_;
    std::map<int, Alarm> all_;
    bool need_nl_ = false;
};

}  // namespace tec
