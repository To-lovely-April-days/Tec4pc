#include "event_log.hpp"
#include "../util/clock_text.hpp"
#include "../util/utf8_file.hpp"
#include "../../third_party/nlohmann/json.hpp"
#include <algorithm>
#include <filesystem>
#include <fstream>
#include <sstream>

namespace fs = std::filesystem;
using json = nlohmann::json;

namespace tec {

namespace {
std::string slurp(const std::string& path) {
    std::ifstream in(fs_path(path), std::ios::binary);
    std::ostringstream ss;
    ss << in.rdbuf();
    return ss.str();
}
// 一行里的 id（不整行解析：开机时只要每个文件头尾两条的 id，几百个文件也是一眨眼）
long long id_of(const std::string& line) {
    const json j = json::parse(line, nullptr, false);
    if (j.is_discarded() || !j.is_object() || !j.contains("id") || !j["id"].is_number_integer()) return 0;
    return j["id"].get<long long>();
}
bool from_json_line(const std::string& line, EventRec& e) {
    try {
        const json j = json::parse(line, nullptr, false);
        if (j.is_discarded() || !j.is_object() || !j.contains("id") || !j["id"].is_number_integer()) return false;
        e = EventRec();
        e.id = j["id"].get<long long>();
        e.wall = j.value("wall", 0.0);
        e.ch = j.contains("ch") && j["ch"].is_number_integer() ? j["ch"].get<int>() : 0;
        e.source = j.value("source", "");
        e.who = j.contains("who") && j["who"].is_string() ? j["who"].get<std::string>() : std::string();
        e.kind = j.value("kind", "");
        e.text = j.value("text", "");
        e.run = j.contains("run") && j["run"].is_string() ? j["run"].get<std::string>() : std::string();
        if (j.contains("alarm") && j["alarm"].is_object()) { e.alarm_id = j["alarm"].value("id", 0); e.alarm_key = j["alarm"].value("key", ""); }
        return true;
    } catch (const std::exception&) { return false; }
}
}  // namespace

std::string EventLog::to_json_line(const EventRec& e) {
    json j = {{"id", e.id}, {"t", iso_local(e.wall)}, {"wall", e.wall},
              {"ch", e.ch == 1 || e.ch == 2 ? json(e.ch) : json(nullptr)},
              {"source", e.source}, {"who", e.who.empty() ? json(nullptr) : json(e.who)},
              {"kind", e.kind}, {"text", e.text}, {"run", e.run.empty() ? json(nullptr) : json(e.run)}};
    if (e.alarm_id > 0) j["alarm"] = {{"id", e.alarm_id}, {"key", e.alarm_key}};
    // 坏的 UTF-8（PC 发来的名字里夹了半个汉字）不许让整行写不出来：换成替换字符
    return j.dump(-1, ' ', false, json::error_handler_t::replace);
}

EventLog::EventLog(const std::string& data_dir) : dir_((fs_path(data_dir) / "events").u8string()) {
    std::error_code ec;
    for (auto& f : fs::directory_iterator(fs_path(dir_), ec)) {
        if (f.path().extension() != ".jsonl") continue;
        const std::string path = f.path().u8string();
        const std::string body = slurp(path);
        FileIdx ix; ix.path = path;
        // 头一条和最后一条的 id。最后一行可能是断电写了一半的：从两头往里找，各找第一条读得通的
        std::vector<std::string> lines;
        for (size_t at = 0; at < body.size();) { size_t nl = body.find('\n', at); if (nl == std::string::npos) nl = body.size(); lines.push_back(body.substr(at, nl - at)); at = nl + 1; }
        for (size_t i = 0; i < lines.size() && !ix.first; i++) ix.first = id_of(lines[i]);
        for (size_t i = lines.size(); i > 0 && !ix.last; i--) ix.last = id_of(lines[i - 1]);
        if (!ix.first) continue;
        if (!ix.last) ix.last = ix.first;
        files_.push_back(ix);
        last_ = std::max(last_, ix.last);
    }
    std::sort(files_.begin(), files_.end(), [](const FileIdx& x, const FileIdx& y) { return x.first < y.first; });
    // 最近的那些读进内存：从 id 最大的文件往前读，够数为止
    std::vector<EventRec> got;
    for (auto it = files_.rbegin(); it != files_.rend() && got.size() < kMem; ++it) {
        auto v = read_file(it->path);
        got.insert(got.end(), v.begin(), v.end());
    }
    std::sort(got.begin(), got.end(), [](const EventRec& x, const EventRec& y) { return x.id < y.id; });
    if (got.size() > kMem) got.erase(got.begin(), got.end() - kMem);
    mem_.assign(got.begin(), got.end());
}

std::vector<EventRec> EventLog::read_file(const std::string& path) const {
    std::vector<EventRec> out;
    std::ifstream in(fs_path(path), std::ios::binary);
    std::string line;
    EventRec e;
    while (std::getline(in, line)) if (from_json_line(line, e)) out.push_back(e);
    return out;
}

long long EventLog::add(EventRec e) {
    std::lock_guard<std::mutex> g(m_);
    if (e.wall <= 0) e.wall = wall_now();
    e.id = ++last_;
    const std::string path = (fs_path(dir_) / (local_date(e.wall) + ".jsonl")).u8string();
    if (path != cur_path_) {
        // 换了一个文件（新的一天、刚开机）：看看它最后有没有换行，写到一半断电的那一行别和新的粘在一起
        cur_path_ = path;
        const std::string body = slurp(path);
        need_nl_ = !body.empty() && body.back() != '\n';
    }
    std::error_code ec;
    fs::create_directories(fs_path(dir_), ec);
    if (std::FILE* f = open_file(fs_path(path), "ab")) {
        const std::string s = (need_nl_ ? "\n" : "") + to_json_line(e) + "\n";
        need_nl_ = false;
        std::fwrite(s.data(), 1, s.size(), f);
        std::fflush(f);               // 每条都落盘：这本账要的就是「断电之前最后发生了什么」
        std::fclose(f);
    }
    bool found = false;
    for (auto& f : files_) if (f.path == path) { f.last = e.id; found = true; }
    if (!found) files_.push_back({path, e.id, e.id});
    mem_.push_back(e);
    if (mem_.size() > kMem) mem_.pop_front();
    return e.id;
}

long long EventLog::last_id() const {
    std::lock_guard<std::mutex> g(m_);
    return last_;
}

std::vector<EventRec> EventLog::scan_after(long long after_id) const {
    std::vector<FileIdx> files;
    { std::lock_guard<std::mutex> g(m_); files = files_; }
    std::vector<EventRec> out;
    for (const FileIdx& f : files) {
        if (f.last <= after_id) continue;
        for (EventRec& e : read_file(f.path)) if (e.id > after_id) out.push_back(std::move(e));
    }
    std::sort(out.begin(), out.end(), [](const EventRec& x, const EventRec& y) { return x.id < y.id; });
    out.erase(std::unique(out.begin(), out.end(), [](const EventRec& x, const EventRec& y) { return x.id == y.id; }), out.end());
    return out;
}

EventLog::Page EventLog::query(std::optional<long long> after_id, size_t limit, int ch) const {
    Page p;
    std::deque<EventRec> mem;
    long long last = 0;
    { std::lock_guard<std::mutex> g(m_); mem = mem_; last = last_; }
    auto want = [&](const EventRec& e) { return ch == 0 || e.ch == ch; };
    p.last_id = last;
    if (limit == 0) return p;
    if (after_id) {
        const long long after = std::max(0LL, *after_id);
        // 要的都还在内存里：不读盘。读盘在锁外面读，读多久都不挡着别人往里记
        const bool in_mem = !mem.empty() && after >= mem.front().id - 1;
        std::vector<EventRec> src;
        if (in_mem) { for (auto& e : mem) if (e.id > after) src.push_back(e); }
        else if (after < last) src = scan_after(after);
        for (const EventRec& e : src) {
            if (!want(e)) continue;
            if (p.events.size() >= limit) { p.more = true; break; }
            p.events.push_back(e);
        }
        if (p.more) p.last_id = p.events.back().id;
        return p;
    }
    // 没给 after_id：最新的 limit 条
    std::vector<EventRec> tail;
    for (auto it = mem.rbegin(); it != mem.rend() && tail.size() < limit; ++it) if (want(*it)) tail.push_back(*it);
    const bool mem_has_all = mem.empty() || mem.front().id <= 1;
    if (tail.size() < limit && !mem_has_all) {
        // 筛了通道、内存里那些不够数：到盘上把更早的也翻出来（少见，慢一点没关系）
        tail.clear();
        const std::vector<EventRec> all = scan_after(0);
        for (auto it = all.rbegin(); it != all.rend() && tail.size() < limit; ++it) if (want(*it)) tail.push_back(*it);
    }
    p.events.assign(tail.rbegin(), tail.rend());
    return p;
}

}  // namespace tec
