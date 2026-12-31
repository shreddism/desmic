// Draws curve geometry with OpenGL 3.3: antialiased lines and filled regions.
#pragma once
#include <array>
#include <chrono>
#include <map>
#include <memory>
#include <vector>

#include "plot.h"
#include "style.h"

namespace desmic {

class CurveRenderer {
public:
    struct Item {
        int id;
        std::shared_ptr<const Geometry> geometry;
        std::array<float, 4> color; // the last component is opacity
        float width;                // in view pixels
        LineStyle style;
        float fillOpacity;
    };

    bool init(); // needs a current OpenGL context
    void shutdown();

    // Draws into the rectangle (x, y, width, height) of the bound framebuffer, in
    // framebuffer pixels from the top left. `pixelScale` is framebuffer pixels per
    // view pixel. Changes GL state freely.
    // Sending large geometry to the graphics card can take longer than a frame. So this only sends
    // what fits into `frameTime`, and until it has the rest, an item looks like before.
    void draw(const std::vector<Item>& items, const View& view, int x, int y, int width, int height,
              int framebufferHeight, float pixelScale, std::chrono::duration<double> frameTime);
    bool unfinished() const { return unfinished_; } // call draw again for the rest

private:
    using Clock = std::chrono::steady_clock;
    struct Buffer {
        unsigned lineVao = 0, lineVbo = 0, fillVao = 0, fillVbo = 0;
        std::size_t lineBytes = 0, fillBytes = 0; // allocated
        std::shared_ptr<const Geometry> geometry;
        std::size_t sent = 0; // bytes of it
    };
    struct Buffers {
        Buffer shown, next;
    };
    bool send(Buffer& buffer); // whether that's all
    void upload(const Item& item);
    static void release(Buffer& buffer);
    void resize(int width, int height);

    unsigned lineProgram_ = 0, fillProgram_ = 0, blendProgram_ = 0, emptyVao_ = 0;
    unsigned coverageTexture_ = 0, coverageBuffer_ = 0;
    int width_ = 0, height_ = 0;
    int uTransform_ = -1, uViewport_ = -1, uRadius_ = -1, uChannel_ = -1, uDash_ = -1;
    int uFillTransform_ = -1, uFillViewport_ = -1, uFillChannel_ = -1;
    int uColors_ = -1, uOrigin_ = -1;
    std::map<int, Buffers> buffers_;
    bool unfinished_ = false;
    Clock::time_point sendUntil_;
    std::size_t sendBytes_ = 0; // that can still be sent for this frame
};

} // namespace desmic
