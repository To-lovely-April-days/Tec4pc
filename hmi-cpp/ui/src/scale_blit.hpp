// 把画面放大到屏幕的大小（不是整数倍的那种：1280×720 的画面铺到 1920×1080 的屏上是 150 %）。
//
// 为什么自己算，不用系统的 StretchBlt：LVGL 每次只重画变了的那一小块，窗口也只把那一小块放大贴上去。
// 系统那个「柔和放大」（HALFTONE）放大一小块时，结果跟这一块多大、从哪儿起有关——同一处画面，
// 这一次是跟着左边的东西一起贴的、下一次是跟着右边的一起贴的，出来的颜色和位置就差一点。
// 底下有东西一直在动（釜的动画、跳动的数、弹窗图标外面那圈光）的时候，周围就跟着抖、忽明忽暗；
// 开着弹窗时压暗的那两边最显眼（现场 2026-12-02 报过一次，对齐格子以后 12-03 还在）。
// 这里每个屏幕像素的颜色只由它自己的位置决定（取画面上对应那一点周围四个点，按远近掺），
// 跟这一次贴的是哪一块没有关系：贴一小块和整屏重贴，同一个像素算出来一模一样，所以不会抖。
#pragma once
#include <cstdint>
#include <vector>
#include <algorithm>

struct ScaleBlit {
    int sw = 0, sh = 0, dw = 0, dh = 0, zoom = 100;
    std::vector<int> xi, xf, yi, yf;      // 每个屏幕像素对着画面上的哪一点：整数部分、小数部分（1/256）

    void init(int src_w, int src_h, int zoom_pct) {
        sw = src_w; sh = src_h; zoom = zoom_pct; dw = sw * zoom / 100; dh = sh * zoom / 100;
        auto table = [&](int dn, int sn, std::vector<int>& i, std::vector<int>& f) {
            i.resize(static_cast<size_t>(dn)); f.resize(static_cast<size_t>(dn));
            for (int d = 0; d < dn; d++) {
                // 像素中心对中心：(d + 0.5) × 100 / zoom − 0.5，用 1/256 做单位
                long long p = (2LL * d + 1) * 100 * 256 / (2LL * zoom) - 128;
                p = std::max(0LL, std::min(p, (sn - 1) * 256LL));
                i[static_cast<size_t>(d)] = static_cast<int>(p >> 8); f[static_cast<size_t>(d)] = static_cast<int>(p & 255);
            }
        };
        table(dw, sw, xi, xf); table(dh, sh, yi, yf);
    }

    // 画面上 (x1,y1)-(x2,y2) 这一块变了：把屏幕上受它影响的那一块重算进 dst，并说出是哪一块（含两头）
    void run(const uint32_t* src, uint32_t* dst, int x1, int y1, int x2, int y2, int& dx1, int& dy1, int& dx2, int& dy2) const {
        // 多带一圈：边上的屏幕像素要掺隔壁的点。带多了不要紧，算出来和原来一样
        dx1 = std::max(0, (x1 - 1) * zoom / 100 - 1); dx2 = std::min(dw - 1, (x2 + 2) * zoom / 100 + 1);
        dy1 = std::max(0, (y1 - 1) * zoom / 100 - 1); dy2 = std::min(dh - 1, (y2 + 2) * zoom / 100 + 1);
        for (int dy = dy1; dy <= dy2; dy++) {
            const int sy = yi[static_cast<size_t>(dy)], fy = yf[static_cast<size_t>(dy)];
            const uint32_t* r0 = src + static_cast<size_t>(sy) * sw;
            const uint32_t* r1 = src + static_cast<size_t>(std::min(sy + 1, sh - 1)) * sw;
            uint32_t* out = dst + static_cast<size_t>(dy) * dw;
            for (int dx = dx1; dx <= dx2; dx++) {
                const int sx = xi[static_cast<size_t>(dx)], fx = xf[static_cast<size_t>(dx)], sx1 = std::min(sx + 1, sw - 1);
                const uint32_t a = r0[sx], b = r0[sx1], c = r1[sx], d = r1[sx1];
                // 红蓝两个通道并排算，绿单独算：一个像素四次乘法就够
                auto mix = [](uint32_t p, uint32_t q, int f) {
                    const uint32_t rb = (((p & 0xFF00FF) * static_cast<uint32_t>(256 - f) + (q & 0xFF00FF) * static_cast<uint32_t>(f)) >> 8) & 0xFF00FF;
                    const uint32_t g = (((p & 0x00FF00) * static_cast<uint32_t>(256 - f) + (q & 0x00FF00) * static_cast<uint32_t>(f)) >> 8) & 0x00FF00;
                    return rb | g;
                };
                out[dx] = mix(mix(a, b, fx), mix(c, d, fx), fy);
            }
        }
    }
};
