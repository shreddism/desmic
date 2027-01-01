// What both renderers need: keeps plots on the graphics card, and says where there's something to draw.
#pragma once
#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <map>
#include <memory>
#include <vector>

#include "plot.h"

namespace desmic {

// A rectangle of pixels
struct PixelBox {
    int x0 = 0, y0 = 0, x1 = 0, y1 = 0;
    bool isEmpty() const { return x0 >= x1 || y0 >= y1; }
    bool holds(const PixelBox& b) const { return b.isEmpty() || (x0 <= b.x0 && y0 <= b.y0 && x1 >= b.x1 && y1 >= b.y1); }
    // All that a rectangle touches, within an image of that size
    static PixelBox around(double x0, double y0, double x1, double y1, int width, int height);
    // Draws only there, in an image whose lower left corner is at (x, y)
    void scissor(int x, int y) const;
};

// Sending a lot of data to the graphics card can take longer than a frame, so this spreads it over
// several, in small pieces. Until all of a new geometry is there, the one before it is shown.
class Sender {
public:
    struct Part {
        const void* data = nullptr;
        std::size_t bytes = 0;
    };
    using Parts = std::array<Part, 3>; // for up to three buffers
    struct Buffer {
        std::array<unsigned, 2> arrays{}; // vertex arrays, for two kinds of things
        std::array<unsigned, 3> ids{};
        std::array<std::size_t, 3> allocated{};
        std::shared_ptr<const Geometry> geometry;
        std::size_t sent = 0; // bytes of it
    };

    // `setUp` says where the vertex arrays of a buffer find what they need, and `partsOf` what to send.
    Sender(void (*setUp)(const Buffer&), Parts (*partsOf)(const Geometry&)) : setUp_(setUp), partsOf_(partsOf) {}

    // Frees what belongs to other items.
    template <class Item> void keepOnly(const std::vector<Item>& items) {
        std::erase_if(buffers_, [&](auto& entry) {
            if (std::any_of(items.begin(), items.end(), [&](const Item& i) { return i.id == entry.first; }))
                return false;
            release(entry.second);
            return true;
        });
    }
    void clear();
    // Sends as much as fits into a frame. Returns whether that's all.
    template <class Item> bool send(const std::vector<Item>& items, std::chrono::duration<double> frameTime) {
        begin(frameTime);
        bool all = true;
        for (const Item& item : items) all &= sendOne(buffers_[item.id], item.geometry);
        return all;
    }
    // Without a geometry if nothing has arrived yet
    const Buffer& shown(int id) const {
        static const Buffer kNone;
        const auto found = buffers_.find(id);
        return found == buffers_.end() ? kNone : found->second.shown;
    }

private:
    using Clock = std::chrono::steady_clock;
    struct Buffers {
        Buffer shown, next;
    };
    void begin(std::chrono::duration<double> frameTime);
    bool sendOne(Buffers& b, const std::shared_ptr<const Geometry>& geometry);
    bool sendMore(Buffer& b);
    static void release(Buffers& b);

    void (*setUp_)(const Buffer&);
    Parts (*partsOf_)(const Geometry&);
    std::map<int, Buffers> buffers_;
    Clock::time_point until_;
    std::size_t bytes_ = 0; // that can still be sent for this frame
};

} // namespace desmic
