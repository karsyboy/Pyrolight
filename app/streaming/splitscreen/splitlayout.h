#pragma once

// Pure split-screen geometry, shared by the GUI, the compositor and tests.

#include <algorithm>
#include <cstdint>

namespace SplitScreen {

// Vertical: a vertical divider, sides left and right (side by side).
// Horizontal: a horizontal divider, sides top and bottom.
enum class Layout : uint8_t {
    Vertical = 0,
    Horizontal = 1,
};

// First is left (vertical) or top (horizontal); Second is right or bottom.
enum class Side : uint8_t {
    First = 0,
    Second = 1,
};

constexpr int kSideCount = 2;

// A single combined video budget belongs to both streams. Give the second
// side the odd remainder so the two requests always add up to that budget.
inline int sideBitrateKbps(int combinedKbps, Side side)
{
    return combinedKbps / kSideCount + (side == Side::Second ? combinedKbps % kSideCount : 0);
}

// Both children may receive traffic on the same NIC. Neither can advertise
// the full link to its host because their frame bursts can overlap.
inline int sideLinkMbps(int linkMbps)
{
    return linkMbps > 0 ? linkMbps / kSideCount : 0;
}

// Leave 30% of the wired share for FEC, packet headers, audio and other
// traffic. Unknown link speeds don't provide a usable ceiling.
inline int limitSideBitrateKbps(int requestedKbps, int linkMbps)
{
    if (linkMbps <= 0) {
        return requestedKbps;
    }
    const int64_t videoBudgetKbps = (int64_t)linkMbps * 700 / kSideCount;
    return (int)std::min<int64_t>(requestedKbps, videoBudgetKbps);
}

struct Rect {
    int x = 0;
    int y = 0;
    int w = 0;
    int h = 0;

    bool operator==(const Rect& other) const
    {
        return x == other.x && y == other.y && w == other.w && h == other.h;
    }
};

// The half of a `width` x `height` window that belongs to `side`. Halves are
// separated by a `gap` pixel divider; an odd remainder goes to the second side.
inline Rect sideRect(Layout layout, Side side, int width, int height, int gap = 0)
{
    width = std::max(width, 0);
    height = std::max(height, 0);
    const int total = layout == Layout::Vertical ? width : height;
    gap = std::min(std::max(gap, 0), total);
    const int first = (total - gap) / 2;
    const int second = total - gap - first;

    Rect rect;
    if (layout == Layout::Vertical) {
        rect.y = 0;
        rect.h = height;
        rect.x = side == Side::First ? 0 : first + gap;
        rect.w = side == Side::First ? first : second;
    }
    else {
        rect.x = 0;
        rect.w = width;
        rect.y = side == Side::First ? 0 : first + gap;
        rect.h = side == Side::First ? first : second;
    }
    return rect;
}

// The stream resolution of each side: the configured streaming resolution
// cut in half along the divider, rounded down to even dimensions because
// video encoders require them.
inline void sideStreamSize(Layout layout, int width, int height, int& sideWidth, int& sideHeight)
{
    sideWidth = layout == Layout::Vertical ? width / 2 : width;
    sideHeight = layout == Layout::Horizontal ? height / 2 : height;
    sideWidth = std::max(2, sideWidth & ~1);
    sideHeight = std::max(2, sideHeight & ~1);
}

// The largest rectangle with the aspect ratio of `srcWidth` x `srcHeight`
// centered inside `dst`.
inline Rect fitRect(int srcWidth, int srcHeight, const Rect& dst)
{
    if (srcWidth <= 0 || srcHeight <= 0 || dst.w <= 0 || dst.h <= 0) {
        return dst;
    }

    Rect rect = dst;
    // Compare srcWidth/srcHeight with dst.w/dst.h without rounding
    if ((int64_t)srcWidth * dst.h > (int64_t)dst.w * srcHeight) {
        rect.h = (int)((int64_t)dst.w * srcHeight / srcWidth);
        rect.y = dst.y + (dst.h - rect.h) / 2;
    }
    else {
        rect.w = (int)((int64_t)dst.h * srcWidth / srcHeight);
        rect.x = dst.x + (dst.w - rect.w) / 2;
    }
    return rect;
}

// Maps a window position inside `side` onto a stream of `streamWidth` x
// `streamHeight` drawn at `fitted`. Returns false outside the video.
inline bool mapToStream(const Rect& fitted, int streamWidth, int streamHeight,
                        int x, int y, int& streamX, int& streamY)
{
    if (fitted.w <= 0 || fitted.h <= 0 ||
            x < fitted.x || y < fitted.y || x >= fitted.x + fitted.w || y >= fitted.y + fitted.h) {
        return false;
    }
    streamX = (int)((int64_t)(x - fitted.x) * streamWidth / fitted.w);
    streamY = (int)((int64_t)(y - fitted.y) * streamHeight / fitted.h);
    return true;
}

// The side under a window position, or -1 for the divider.
inline int sideAt(Layout layout, int width, int height, int gap, int x, int y)
{
    for (int i = 0; i < kSideCount; i++) {
        Rect rect = sideRect(layout, (Side)i, width, height, gap);
        if (x >= rect.x && y >= rect.y && x < rect.x + rect.w && y < rect.y + rect.h) {
            return i;
        }
    }
    return -1;
}

}
