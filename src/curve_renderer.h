// Draws curve geometry with OpenGL 3.3: antialiased lines and filled regions.
#pragma once
#include <array>
#include <chrono>
#include <memory>
#include <vector>

#include "plot.h"
#include "sender.h"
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
        bool operator==(const Item&) const = default;
    };

    CurveRenderer();
    bool init(); // after Gl::load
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
    void resize(int width, int height, std::size_t passes);
    void releaseTargets();

    unsigned lineProgram_ = 0, fillProgram_ = 0, blendProgram_ = 0, emptyVao_ = 0;
    // Four layers are drawn into each of these. If there are enough of them for everything, they
    // don't have to be drawn again as long as the scene stays the same.
    static constexpr std::size_t kMostTargets = 2;
    struct Target {
        unsigned texture = 0, buffer = 0;
    };
    std::vector<Target> targets_;
    int width_ = 0, height_ = 0;
    int uTransform_ = -1, uViewport_ = -1, uRadius_ = -1, uChannel_ = -1, uDash_ = -1;
    int uFillTransform_ = -1, uFillViewport_ = -1, uFillChannel_ = -1;
    int uColors_ = -1, uOrigin_ = -1;
    struct Scene {
        std::vector<Item> items;
        View view;
        int width = 0, height = 0;
        float pixelScale = 1;
        bool operator==(const Scene&) const = default;
    };
    Scene scene_;
    bool isDrawn_ = false; // and the targets have all of it
    bool unfinished_ = false;
    Sender sender_;
};

} // namespace desmic
