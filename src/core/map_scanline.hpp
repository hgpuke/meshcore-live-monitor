#pragma once

#include <algorithm>

namespace meshmon {

struct ScanClip { int x1, y1, x2, y2; };

template<class Pixel, class Span>
void scan_triangle(Pixel a, Pixel b, Pixel c, const ScanClip& clip, Span span) {
    constexpr int fraction_bits = 12, fractional = 1 << fraction_bits;
    struct Edge {
        int x, y, step;
        Edge(Pixel start, Pixel end) : x(start.x * fractional), y(start.y),
            step(start.y == end.y ? 0 : (end.x - start.x) * fractional / (end.y - start.y)) {}
        int at(int row) const { return x + (row - y) * step; }
    };
    if (std::min({a.x, b.x, c.x}) > clip.x2 || std::max({a.x, b.x, c.x}) < clip.x1) return;
    if (a.y > b.y) std::swap(a, b);
    if (b.y > c.y) std::swap(b, c);
    if (a.y > b.y) std::swap(a, b);
    const int top = std::max<int>(clip.y1, a.y), bottom = std::min<int>(clip.y2, c.y);
    if (top > bottom || a.y == c.y) return;
    const Edge across(a, c), upper(a, b), lower(b, c);
    for (int y = top; y <= bottom; ++y) {
        const int x1 = across.at(y), x2 = (y < b.y || b.y == c.y ? upper : lower).at(y);
        // Keep shared triangle edges on the same pixel grid.
        const int lo = std::max(clip.x1, (std::min(x1, x2) + fractional / 2) >> fraction_bits);
        const int hi = std::min(clip.x2, (std::max(x1, x2) + fractional / 2) >> fraction_bits);
        if (lo <= hi) span(y, lo, hi);
    }
}

} // namespace meshmon
