#include "alarm_store.hpp"
#include "../util/clock_text.hpp"
#include "../util/utf8_file.hpp"
#include "../../third_party/nlohmann/json.hpp"
#include <algorithm>
#include <filesystem>
#include <fstream>

namespace fs = std::filesystem;
using json = nlohmann::json;

namespace tec {

AlarmStore::AlarmStore(const std::string& data_dir) : path_((fs_path(data_dir) / "alarms.jsonl").u8string()) {
    std::ifstream in(fs_path(path_), std::ios::binary);
    std::string line;
    while (std::getline(in, line)) {
        need_nl_ = in.eof();          // 最后一行后面没有换行 = 写到一半断了电：下一行先补个换行，别和它粘在一起
        // 一行坏了（手改过、字段类型不对）只丢这一行：开机读不过去就是整个核心起不来
        try {
            const json j = json::parse(line, nullptr, false);
            if (j.is_discarded() || !j.is_object() || !j.contains("id") || !j["id"].is_number_integer()) continue;   // 断电截断的半行：跳过
            const int id = j["id"].get<int>();
            const std::string op = j.value("op", "");
            if (op == "raise") {
                Alarm a;
                a.id = id; a.key = j.value("key", ""); a.ch = j.value("ch", 0) - 1;
                a.title = j.value("title", ""); a.title_t = j.value("title_t", a.title); a.action = j.value("action", "");
                if (j.contains("args") && j["args"].is_array()) for (auto& x : j["args"]) if (x.is_string()) a.args.push_back(x.get<std::string>());
                a.raised_wall = j.value("wall", 0.0);
                a.stopped = j.value("stopped", true);     // 老文件里没有这一项：那时候每一条都是真停控的
                all_[id] = a;
                continue;
            }
            auto it = all_.find(id);
            if (it == all_.end()) continue;
            if (op == "clear") { it->second.cleared = true; it->second.cleared_wall = j.value("wall", 0.0); }
            else if (op == "ack") { it->second.acked = true; it->second.ack_wall = j.value("wall", 0.0); it->second.ack_by = j.value("by", ""); }
        } catch (const std::exception&) {}
    }
}

void AlarmStore::record(const AlarmChange& c) {
    const Alarm& a = c.alarm;
    json j;
    if (c.op == AlarmOp::Raise) {
        j = {{"op", "raise"}, {"id", a.id}, {"key", a.key}, {"ch", a.ch + 1}, {"wall", a.raised_wall}, {"t", iso_local(a.raised_wall)},
             {"title", a.title}, {"title_t", a.title_t}, {"args", a.args}, {"action", a.action}, {"stopped", a.stopped}};
    } else if (c.op == AlarmOp::Clear) {
        j = {{"op", "clear"}, {"id", a.id}, {"wall", a.cleared_wall}, {"t", iso_local(a.cleared_wall)}};
    } else {
        j = {{"op", "ack"}, {"id", a.id}, {"wall", a.ack_wall}, {"t", iso_local(a.ack_wall)}, {"by", a.ack_by}};
    }
    std::lock_guard<std::mutex> g(m_);
    if (c.op == AlarmOp::Raise) all_[a.id] = a;
    else {
        auto it = all_.find(a.id);
        if (it != all_.end()) {
            if (c.op == AlarmOp::Clear) { it->second.cleared = true; it->second.cleared_wall = a.cleared_wall; }
            else { it->second.acked = true; it->second.ack_wall = a.ack_wall; it->second.ack_by = a.ack_by; }
        } else all_[a.id] = a;
    }
    std::error_code ec;
    fs::create_directories(fs_path(path_).parent_path(), ec);
    if (std::FILE* f = open_file(fs_path(path_), "ab")) {
        const std::string s = (need_nl_ ? "\n" : "") + j.dump() + "\n";
        need_nl_ = false;
        std::fwrite(s.data(), 1, s.size(), f);
        std::fflush(f);              // 报警少而要紧，每条都落盘
        std::fclose(f);
    }
}

int AlarmStore::max_id() const {
    std::lock_guard<std::mutex> g(m_);
    return all_.empty() ? 0 : all_.rbegin()->first;
}

size_t AlarmStore::size() const {
    std::lock_guard<std::mutex> g(m_);
    return all_.size();
}

std::vector<Alarm> AlarmStore::recent(size_t n) const {
    std::lock_guard<std::mutex> g(m_);
    std::vector<Alarm> keep;
    for (auto& kv : all_) if (kv.second.active()) keep.push_back(kv.second);
    for (auto it = all_.rbegin(); it != all_.rend() && keep.size() < n; ++it) if (!it->second.active()) keep.push_back(it->second);
    std::sort(keep.begin(), keep.end(), [](const Alarm& a, const Alarm& b) { return a.id < b.id; });
    return keep;
}

std::vector<Alarm> AlarmStore::history(int before_id, size_t limit, bool* more) const {
    std::lock_guard<std::mutex> g(m_);
    std::vector<Alarm> out;
    if (more) *more = false;
    auto it = before_id > 0 ? std::map<int, Alarm>::const_reverse_iterator(all_.lower_bound(before_id)) : all_.crbegin();
    for (; it != all_.crend(); ++it) {
        if (out.size() >= limit) { if (more) *more = true; break; }
        out.push_back(it->second);
    }
    return out;
}

}  // namespace tec
