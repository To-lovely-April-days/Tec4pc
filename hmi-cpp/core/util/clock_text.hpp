// 墙上的钟：现在是几点（从 1970 年起的秒数，带小数），和「ISO 8601 本地时间 + 时区偏移」那种写法。
// 事件日志、报警记录对外交的时间都是这种写法（2026-11-29T14:03:12+11:00）：
// PC 那边不用猜设备在哪个时区，拿到就能和自己的钟对上。
//
// 时区偏移不用 strftime 的 %z：MSVC 上它在有些版本里给的是时区的名字（「中国标准时间」），不是 +0800。
// 这里拿同一个时刻的本地时间和 UTC 时间一减，自己算。
#pragma once
#include <chrono>
#include <cstdio>
#include <ctime>
#include <string>

namespace tec {

inline double wall_now() {
    return std::chrono::duration<double>(std::chrono::system_clock::now().time_since_epoch()).count();
}

inline std::string iso_local(double wall) {
    const std::time_t w = static_cast<std::time_t>(wall);
    std::tm lt{}, gt{};
#ifdef _WIN32
    localtime_s(&lt, &w);
    gmtime_s(&gt, &w);
#else
    localtime_r(&w, &lt);
    gmtime_r(&w, &gt);
#endif
    int days = lt.tm_yday - gt.tm_yday;
    if (lt.tm_year != gt.tm_year) days = lt.tm_year > gt.tm_year ? 1 : -1;      // 跨年的那一天
    const long off = days * 86400L + (lt.tm_hour - gt.tm_hour) * 3600L + (lt.tm_min - gt.tm_min) * 60L;
    const long a = off < 0 ? -off : off;
    char b[48];
    std::snprintf(b, sizeof b, "%04d-%02d-%02dT%02d:%02d:%02d%c%02ld:%02ld", lt.tm_year + 1900, lt.tm_mon + 1, lt.tm_mday,
                  lt.tm_hour, lt.tm_min, lt.tm_sec, off < 0 ? '-' : '+', a / 3600, a / 60 % 60);
    return b;
}

// 本地日期 YYYY-MM-DD（事件日志按天分文件用）
inline std::string local_date(double wall) {
    const std::time_t w = static_cast<std::time_t>(wall);
    std::tm lt{};
#ifdef _WIN32
    localtime_s(&lt, &w);
#else
    localtime_r(&w, &lt);
#endif
    char b[16];
    std::snprintf(b, sizeof b, "%04d-%02d-%02d", lt.tm_year + 1900, lt.tm_mon + 1, lt.tm_mday);
    return b;
}

}  // namespace tec
