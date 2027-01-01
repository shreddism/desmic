// Draws 3D graphs with OpenGL 3.3: surfaces with light on them, lines and points.
#pragma once
#include <array>
#include <chrono>
#include <memory>
#include <optional>
#include <vector>

#include "camera.h"
#include "curve_renderer.h"
#include "sender.h"

namespace desmic {

class SceneRenderer {
public:
    using Item = CurveRenderer::Item;
    // A line or point that isn't part of a plot, such as an axis. In pixels of a Mesh.
    struct Mark {
        enum Kind { Line, Ball, Ring, Cross };
        float ax, ay, az, bx, by, bz; // the same place twice for a point
        std::array<float, 4> color;
        float radius; // on the screen, in view pixels
        float kind;
        float reach; // how far out from the center it may be, along any axis
        bool operator==(const Mark&) const = default;
    };

    SceneRenderer();
    bool init(); // after Gl::load
    void shutdown();

    // Like CurveRenderer::draw. What's in the cube replaces whatever is behind it.
    void draw(const std::vector<Item>& items, const std::vector<Mark>& marks, const View& view,
              const Projection& projection, int x, int y, int width, int height,
              int framebufferHeight, float pixelScale, std::chrono::duration<double> frameTime);
    void clear(); // frees everything until there's something to draw again
    bool unfinished() const { return unfinished_; }

private:
    struct Placement; // of an item in the view
    void releaseTargets();
    void resize(int width, int height, bool translucent);
    void drawScene(const PixelBox& part);
    void drawImage(int x, int y); // of the scene
    enum class Part { Surfaces, Lines };
    void drawItems(Part part, bool translucent, const PixelBox& area);
    bool hasFill(const Item& item) const;
    void drawMesh(const Item& item, const Sender::Buffer& buffer, const Placement& at, bool translucent, const PixelBox& area);
    void drawLines(const Item& item, const Sender::Buffer& buffer, const Placement& at, bool translucent);

    struct MeshUniforms {
        int matrix = -1, scale = -1, offset = -1, color = -1, fillOpacity = -1, light = -1, viewer = -1, translucent = -1,
            nearness = -1;
    } mesh_;
    struct LineUniforms {
        int matrix = -1, scale = -1, offset = -1, viewport = -1, dashes = -1, pixels = -1, translucent = -1,
            nearness = -1;
    } line_;
    struct BlendUniforms {
        int origin = -1, translucent = -1;
    } blend_;
    unsigned meshProgram_ = 0, lineProgram_ = 0, blendProgram_ = 0, emptyVao_ = 0;
    unsigned markVao_ = 0, markBuffer_ = 0;
    // Surfaces are drawn with several samples per pixel, and then into textures with one. The first
    // of three images is what's opaque, and the others add up what's translucent.
    unsigned manyBuffer_ = 0, oneBuffer_ = 0, depth_ = 0;
    std::array<unsigned, 3> samples_{}, textures_{};
    int width_ = 0, height_ = 0;
    bool hasTranslucent_ = false; // whether there are all of them
    bool hasSums_ = false;        // and whether the present scene uses them
    // What the images show. As long as that stays the same, they don't have to be drawn again.
    struct Scene {
        std::vector<Item> items;
        std::vector<Mark> marks;
        View view;
        Projection projection;
        int width = 0, height = 0;
        float pixelScale = 1;
        bool operator==(const Scene&) const = default;
        bool isTranslucent(const SceneRenderer& r) const; // any of it
        // Where these places are, with so many view pixels around them
        PixelBox around(const std::vector<std::array<double, 3>>& places, double radius) const;
        PixelBox aroundCube() const;
    };
    // Where the images have to be drawn again to show that one, if it's not all of them
    std::optional<PixelBox> changesFor(const Scene& next) const;
    Scene scene_;
    PixelBox box_; // the part of the images with something in it
    bool isDrawn_ = false;
    bool unfinished_ = false;
    Sender sender_;
};

} // namespace desmic
