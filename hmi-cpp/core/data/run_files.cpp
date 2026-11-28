#include "run_files.hpp"
#include "run_recorder.hpp"
#include "../util/utf8_file.hpp"
#include "mbedtls/sha256.h"
#include <algorithm>
#include <filesystem>
#include <fstream>
#include <vector>

namespace fs = std::filesystem;

namespace tec {

namespace {
struct Known { const char* name; const char* kind; };
const Known kFiles[] = {{"samples.csv", "samples"}, {"events.csv", "events"}, {"steps.csv", "steps"}};

bool plain_file(const fs::path& p, unsigned long long* size) {
    std::error_code ec;
    const fs::file_status st = fs::symlink_status(p, ec);
    if (ec || !fs::is_regular_file(st)) return false;          // 链接、文件夹、不存在的：都不认
    const auto n = fs::file_size(p, ec);
    if (ec) return false;
    if (size) *size = static_cast<unsigned long long>(n);
    return true;
}
}  // namespace

bool safe_component(const std::string& name) {
    if (name.empty() || name.size() > 255 || name == "." || name.find("..") != std::string::npos) return false;
    for (unsigned char c : name) if (c == '/' || c == '\\' || c == ':' || c < 0x20 || c == 0x7F) return false;
    return true;
}

bool run_exists(const std::string& data_dir, const std::string& run) {
    if (!safe_component(run)) return false;
    bool listed = false;
    for (const RunInfo& r : RunRecorder::list(data_dir)) if (r.id == run) { listed = true; break; }
    if (!listed) return false;
    std::error_code ec;
    const fs::file_status st = fs::symlink_status(fs_path(data_dir) / "runs" / fs_path(run), ec);
    return !ec && fs::is_directory(st);
}

std::string sha256_file_hex(const std::string& path, bool* ok) {
    if (ok) *ok = false;
    std::ifstream in(fs_path(path), std::ios::binary);
    if (!in) return std::string();
    mbedtls_sha256_context c;
    mbedtls_sha256_init(&c);
    std::string out;
    if (mbedtls_sha256_starts(&c, 0) == 0) {
        std::vector<char> buf(1 << 16);
        bool good = true;
        while (in) {
            in.read(buf.data(), static_cast<std::streamsize>(buf.size()));
            const std::streamsize n = in.gcount();
            if (n > 0 && mbedtls_sha256_update(&c, reinterpret_cast<const unsigned char*>(buf.data()), static_cast<size_t>(n)) != 0) { good = false; break; }
        }
        unsigned char h[32];
        if (good && mbedtls_sha256_finish(&c, h) == 0) {
            static const char* kHex = "0123456789abcdef";
            for (unsigned char b : h) { out += kHex[b >> 4]; out += kHex[b & 0x0F]; }
            if (ok) *ok = true;
        }
    }
    mbedtls_sha256_free(&c);
    return out;
}

bool run_files(const std::string& data_dir, const std::string& run, std::vector<RunFile>& out, std::string* why) {
    out.clear();
    if (!run_exists(data_dir, run)) { if (why) *why = "没有这一炉（炉号要用 runs.list 给的 id）"; return false; }
    const fs::path dir = fs_path(data_dir) / "runs" / fs_path(run);
    for (const Known& k : kFiles) {
        RunFile f;
        if (!plain_file(dir / k.name, &f.size)) continue;
        bool ok = false;
        f.sha256 = sha256_file_hex((dir / k.name).u8string(), &ok);
        if (!ok) continue;
        f.name = k.name; f.kind = k.kind;
        out.push_back(f);
    }
    return true;
}

bool run_read(const std::string& data_dir, const std::string& run, const std::string& file, unsigned long long offset, size_t length,
              std::string& data, unsigned long long& size, std::string* why) {
    auto fail = [&](const char* w) { if (why) *why = w; return false; };
    data.clear(); size = 0;
    if (!run_exists(data_dir, run)) return fail("没有这一炉（炉号要用 runs.list 给的 id）");
    // 文件名先比名单，再拼路径
    bool known = false;
    if (safe_component(file)) for (const Known& k : kFiles) if (file == k.name) known = true;
    if (!known) return fail("这一炉里没有这个文件（文件名要用 runs.files 给的）");
    const fs::path p = fs_path(data_dir) / "runs" / fs_path(run) / fs_path(file);
    if (!plain_file(p, &size)) return fail("这一炉里没有这个文件（文件名要用 runs.files 给的）");
    if (length == 0 || length > kRunReadMax) return fail("length 要在 1 到 262144 之间");
    if (offset > size) return fail("offset 超出了文件长度");
    std::ifstream in(p, std::ios::binary);
    if (!in) return fail("文件打不开");
    in.seekg(static_cast<std::streamoff>(offset));
    const unsigned long long left = size - offset;
    const size_t want = static_cast<size_t>(std::min<unsigned long long>(left, length));
    data.resize(want);
    if (want > 0) {
        in.read(&data[0], static_cast<std::streamsize>(want));
        data.resize(static_cast<size_t>(in.gcount()));
    }
    return true;
}

std::string base64_encode(const std::string& in) {
    static const char* k = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    out.reserve((in.size() + 2) / 3 * 4);
    size_t i = 0;
    for (; i + 2 < in.size(); i += 3) {
        const unsigned v = (static_cast<unsigned char>(in[i]) << 16) | (static_cast<unsigned char>(in[i + 1]) << 8) | static_cast<unsigned char>(in[i + 2]);
        out += k[v >> 18]; out += k[(v >> 12) & 63]; out += k[(v >> 6) & 63]; out += k[v & 63];
    }
    if (i + 1 == in.size()) {
        const unsigned v = static_cast<unsigned char>(in[i]) << 16;
        out += k[v >> 18]; out += k[(v >> 12) & 63]; out += "==";
    } else if (i + 2 == in.size()) {
        const unsigned v = (static_cast<unsigned char>(in[i]) << 16) | (static_cast<unsigned char>(in[i + 1]) << 8);
        out += k[v >> 18]; out += k[(v >> 12) & 63]; out += k[(v >> 6) & 63]; out += '=';
    }
    return out;
}

}  // namespace tec
