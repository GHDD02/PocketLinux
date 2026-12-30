#pragma once

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>

namespace plx_disp {

// One wl_surface.commit may describe many disjoint rectangles. Update the
// shared image first, then wake Android once with the complete list.
class Damage {
public:
    struct Rect { int left, top, right, bottom; };
    static constexpr int limit = 32;  // also enforced by Link.java
    const Rect* begin() const { return rects_.data(); }
    const Rect* end() const { return begin() + count_; }
    int size() const { return count_; }

    void add(Rect r) {
        if (r.left >= r.right || r.top >= r.bottom) return;
        // Join adjacent strips only if the bounding rectangle costs no more
        // pixels than copying both. Never read unreported gaps from the guest.
        for (int i = count_ - 1; i >= 0; --i) {
            const Rect& a = rects_[i];
            Rect both = bounds(a, r);
            if (area(both) <= area(a) + area(r)) {
                rects_[i] = both;
                return;
            }
        }
        if (count_ < limit) rects_[count_++] = r;
        else rects_[0] = bounds(rects_[0], r);
    }

    // Strides are in bytes. Coordinates are clipped before pointer arithmetic.
    void copy(uint8_t* dst, int dst_stride, const uint8_t* src, int src_stride,
              int width, int height, int x, int y, int w, int h, bool first) {
        const int right = static_cast<int>(std::min<int64_t>(width, int64_t(x) + w));
        const int bottom = static_cast<int>(std::min<int64_t>(height, int64_t(y) + h));
        x = std::max(0, x);
        y = std::max(0, y);
        if (right <= x || bottom <= y) return;

        const size_t bytes = size_t(right - x) * 4;
        int top = bottom, end = y;
        for (int row = y; row < bottom; ++row) {
            const auto* from = src + size_t(row) * src_stride + x * 4;
            auto* to = dst + size_t(row) * dst_stride + x * 4;
            // Large invalidations often include static wallpaper, menu bars
            // and repeated terminal rows. The first frame always reaches Link.
            if (!first && bytes >= 256 && std::memcmp(from, to, bytes) == 0) continue;
            std::memcpy(to, from, bytes);
            top = std::min(top, row);
            end = row + 1;
        }
        add({x, top, right, end});
    }

private:
    static int64_t area(Rect r) {
        return int64_t(r.right - r.left) * (r.bottom - r.top);
    }
    static Rect bounds(Rect a, Rect b) {
        return {std::min(a.left, b.left), std::min(a.top, b.top),
                std::max(a.right, b.right), std::max(a.bottom, b.bottom)};
    }
    std::array<Rect, limit> rects_;
    int count_ = 0;
};

}  // namespace plx_disp
