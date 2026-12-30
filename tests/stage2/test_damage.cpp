#include "damage.hpp"
#include <cassert>
#include <climits>
#include <cstdio>
#include <random>
#include <vector>

using plx_disp::Damage;

int main() {
    // Unequal strides, deliberately unaligned source and sentinel padding.
    constexpr int width = 197, height = 87, srcPitch = 808, dstPitch = 792;
    std::vector<uint8_t> src(srcPitch * height + 1), fb(dstPitch * height, 0x5a);
    auto expected = fb, android = fb;
    std::mt19937 rand(142);
    for (int step = 0; step < 300; ++step) {
        for (auto& pixel : src) pixel = rand();
        Damage changes;
        int n = (step % 4 == 0) ? 80 : 6;
        for (int i = 0; i < n; ++i) {
            int x = int(rand() % 230) - 16, y = int(rand() % 125) - 16;
            int w = int(rand() % (n == 80 ? 6 : 190)), h = int(rand() % (n == 80 ? 4 : 50));
            if (i == 0 && step % 11 == 0) w = INT_MAX;
            if (i == 1 && step % 12 == 0) y = INT_MIN;
            changes.copy(fb.data(), dstPitch, src.data()+1, srcPitch, width, height, x,y,w,h, false);
            for (int row = 0; row < height; ++row) {
                if (row < y || row >= int64_t(y) + h) continue;
                for (int col = 0; col < width; ++col) {
                    if (col >= x && col < int64_t(x) + w)
                        memcpy(expected.data()+row*dstPitch+4*col, src.data()+1+row*srcPitch+4*col, 4);
                }
            }
        }
        assert(fb == expected);
        assert(changes.size() <= Damage::limit);
        for (auto r : changes) {
            assert(r.left >= 0 && r.top >= 0 && r.right <= width && r.bottom <= height);
            for (int row = r.top; row < r.bottom; ++row) {
                size_t offset = row*dstPitch + 4*r.left;
                memcpy(android.data()+offset, fb.data()+offset, 4*(r.right-r.left));
            }
        }
        assert(android == expected);
    }
    Damage same;
    same.copy(fb.data(), dstPitch, fb.data(), dstPitch, width, height, 0,0,width,height,false);
    assert(same.size() == 0);
    Damage strips;
    for (int i = 0; i < height; ++i) strips.add({0, i, width, i+1});
    assert(strips.size() == 1 && strips.begin()->bottom == height);
    puts("DAMAGE_PIXELS_PASS");
}
