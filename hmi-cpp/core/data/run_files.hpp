// PC 把一炉的记录文件整个拿走：runs.files 列出这一炉有哪几个文件（大小、SHA-256），runs.read 一段一段地读。
//
// 这是从网上来的读文件请求，所以只认死这几样，别的一概不给：
//   · 炉号必须是 runs.list 列得出来的那些文件夹名之一，名字里不许有 / \ 和 ..
//   · 文件名必须是这一炉文件夹里列得出来的那三个（samples.csv / events.csv / steps.csv）之一，
//     同样不许有 / \ 和 ..；符号链接不认（防止有人在数据目录里放一个链接指到别处）
// 拼路径之前先比对名单：不是「拼出来再看在不在目录里」，那种查法换个写法就能绕过去
#pragma once
#include <string>
#include <vector>

namespace tec {

struct RunFile {
    std::string name;              // samples.csv
    std::string kind;              // samples / events / steps
    unsigned long long size = 0;
    std::string sha256;            // 64 位小写十六进制
};

// 名字本身像不像一个文件夹名 / 文件名：空的、带 / \ 的、带 .. 的、带控制字符的都不行
bool safe_component(const std::string& name);
// 这一炉在不在（runs.list 列得出来，而且是个真文件夹不是链接）
bool run_exists(const std::string& data_dir, const std::string& run);
// 列这一炉的记录文件。失败返回 false，why 里是原因
bool run_files(const std::string& data_dir, const std::string& run, std::vector<RunFile>& out, std::string* why);
// 读一段：从 offset 起最多 length 字节。size 是文件现在的总长
bool run_read(const std::string& data_dir, const std::string& run, const std::string& file, unsigned long long offset, size_t length,
              std::string& data, unsigned long long& size, std::string* why);
std::string base64_encode(const std::string& bytes);
std::string sha256_file_hex(const std::string& path, bool* ok);

constexpr size_t kRunReadMax = 262144;       // runs.read 一次最多读这么多（256 KiB，base64 以后一行 350 KB 左右）

}  // namespace tec
