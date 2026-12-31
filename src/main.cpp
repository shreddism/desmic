// desmic: an offline graphing calculator.
#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>
#include <SDL3/SDL_opengl.h>
#include <imgui.h>
#include <imgui_impl_opengl3.h>
#include <imgui_impl_sdl3.h>
#include <imgui_internal.h> // for InputEventsQueue

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>
#include <utility>
#include <vector>

#include "app.h"
#include "gl.h"
#include "scene_renderer.h"
#include "roboto_font.h"

using namespace desmic;

namespace {

// ImGui takes either movement or scrolling per frame, so that nothing gets lost between them.
// But a mouse can report both many times per frame, and then the graph would keep falling
// further behind. Taking all of it at once is fine if there's nothing else.
void catchUpWithMouse() {
    const auto& queue = ImGui::GetCurrentContext()->InputEventsQueue;
    ImGui::GetIO().ConfigInputTrickleEventQueue =
        !std::all_of(queue.begin(), queue.end(), [](const ImGuiInputEvent& e) {
            return e.Type == ImGuiInputEventType_MousePos ||
                   e.Type == ImGuiInputEventType_MouseWheel;
        });
}

// What a frame shows is as old as the input it's based on. Beginning right after the last frame
// would leave it waiting for the screen, with input that's getting older. So this begins as late as
// still seems safe, judging by how long frames took before and whether any came too late. All of
// that is in proportion to the time between frames, so it's the same for any refresh rate.
class Pacer {
public:
    explicit Pacer(SDL_Window* window) : window_(window) {}
    // Before taking input for a frame that directly follows another one.
    void wait() {
        const SDL_DisplayMode* mode = SDL_GetCurrentDisplayMode(SDL_GetDisplayForWindow(window_));
        period_ = mode && mode->refresh_rate > 0 ? 1e9 / mode->refresh_rate : 0;
        const double due = shown_ + period_ - work_ - margin_ * period_;
        waited_ = due > now();
        if (waited_) SDL_DelayPrecise(Uint64(due - now()));
    }
    void begin() { begun_ = now(); }
    void finished() { work_ = std::max(0.95 * work_, now() - begun_); }
    void shown() {
        const double before = std::exchange(shown_, now());
        // The graphics card needs time too, but only being late tells how much.
        if (waited_ && shown_ - before > 1.4 * period_) margin_ = std::min(margin_ + 0.15, 1.0);
        else margin_ = std::max(margin_ - 2e-5, kLeast);
        waited_ = false;
    }

private:
    static double now() { return double(SDL_GetTicksNS()); }
    static constexpr double kLeast = 0.2;
    SDL_Window* window_;
    double period_ = 0, shown_ = 0, begun_ = 0, work_ = 0; // nanoseconds
    double margin_ = 0.4;                                  // of the period
    bool waited_ = false;
};

// Colors come from the theme.
void setStyle() {
    ImGuiStyle& s = ImGui::GetStyle();
    s.WindowRounding = 0;
    s.FrameRounding = 4;
    s.GrabRounding = 4;
    s.FramePadding = {8, 6};
    s.ItemSpacing = {8, 6};
    s.FrameBorderSize = 1;
    s.FontSizeBase = kInterfaceSize;
    ImGui::GetIO().Fonts->AddFontFromMemoryCompressedTTF(roboto_compressed_data,
                                                         roboto_compressed_size);
}

int fatal(const char* what) {
    SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "desmic",
                             (std::string(what) + "\n" + SDL_GetError()).c_str(), nullptr);
    return 1;
}

bool saveScreenshot(const std::string& path, int width, int height) {
    using ReadPixels = void(APIENTRY*)(GLint, GLint, GLsizei, GLsizei, GLenum, GLenum, void*);
    const auto readPixels = reinterpret_cast<ReadPixels>(SDL_GL_GetProcAddress("glReadPixels"));
    SDL_Surface* s = SDL_CreateSurface(width, height, SDL_PIXELFORMAT_RGBA32);
    if (!readPixels || !s) return false;
    readPixels(0, 0, width, height, GL_RGBA, GL_UNSIGNED_BYTE, s->pixels);
    SDL_FlipSurface(s, SDL_FLIP_VERTICAL);
    const bool ok = SDL_SaveBMP(s, path.c_str());
    SDL_DestroySurface(s);
    return ok;
}

// ImGui learns the position only from movement, so after a touch it would take a click or
// scroll of a mouse that hasn't moved since to be where the finger was.
void updateMousePosition(const SDL_Event& e) {
    ImGuiIO& io = ImGui::GetIO();
    const auto update = [&](SDL_MouseID which, float x, float y) {
        if (which == SDL_TOUCH_MOUSEID || io.MouseSource != ImGuiMouseSource_TouchScreen) return;
        io.AddMouseSourceEvent(ImGuiMouseSource_Mouse);
        io.AddMousePosEvent(x, y);
    };
    if (e.type == SDL_EVENT_MOUSE_BUTTON_DOWN) update(e.button.which, e.button.x, e.button.y);
    if (e.type == SDL_EVENT_MOUSE_WHEEL) update(e.wheel.which, e.wheel.mouse_x, e.wheel.mouse_y);
}

void handleTouch(App& app, SDL_Window* window, const SDL_Event& e) {
    switch (e.type) {
    case SDL_EVENT_FINGER_DOWN:
    case SDL_EVENT_FINGER_MOTION: {
        // Some systems also report fingers on a touchpad, unrelated to the window.
        const SDL_TouchDeviceType type = SDL_GetTouchDeviceType(e.tfinger.touchID);
        if (type == SDL_TOUCH_DEVICE_INDIRECT_ABSOLUTE || type == SDL_TOUCH_DEVICE_INDIRECT_RELATIVE)
            break;
        int width, height;
        SDL_GetWindowSize(window, &width, &height);
        const ImVec2 at{e.tfinger.x * float(width), e.tfinger.y * float(height)};
        if (e.type == SDL_EVENT_FINGER_DOWN) app.fingerDown(e.tfinger.fingerID, at);
        else app.fingerMoved(e.tfinger.fingerID, at);
        break;
    }
    case SDL_EVENT_FINGER_UP:
    case SDL_EVENT_FINGER_CANCELED: app.fingerUp(e.tfinger.fingerID); break;
    default: break;
    }
}

int run(int argc, char** argv) {
    std::string screenshot;
    bool space = false;
    std::vector<std::string> expressions;
    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        if (arg == "--help" || arg == "-h") {
            const char* usage = "Usage: desmic [--3d] [--screenshot IMAGE.bmp] [FILE | EXPRESSION...]\n"
                                "Opens a file that ends in .desmic, or in .desmic3d for a graph in 3D.\n"
                                "Without a file or expressions, continues where the last session left off.\n"
                                "--3d starts in 3D mode.";
#ifdef _WIN32 // where programs with windows have no terminal to write to
            SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_INFORMATION, "desmic", usage, nullptr);
#else
            std::puts(usage);
#endif
            return 0;
        }
        if (arg == "--3d") space = true;
        else if (arg == "--screenshot" && i + 1 < argc) screenshot = argv[++i];
        else expressions.push_back(arg);
    }

    SDL_SetAppMetadata("desmic", "0.1.0", "desmic");
    // On Wayland, SDL would otherwise hold back each frame until the one before is on the screen.
    SDL_SetHint(SDL_HINT_VIDEO_DOUBLE_BUFFER, "1");
    if (!SDL_Init(SDL_INIT_VIDEO)) return fatal("Couldn't start SDL.");
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_FLAGS, SDL_GL_CONTEXT_FORWARD_COMPATIBLE_FLAG);
    SDL_WindowFlags flags =
        SDL_WINDOW_OPENGL | SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY;
    if (!screenshot.empty()) flags |= SDL_WINDOW_HIDDEN;
    SDL_Window* window = SDL_CreateWindow("desmic", 1280, 800, flags);
    if (!window) return fatal("Couldn't open a window.");
    SDL_GLContext context = SDL_GL_CreateContext(window);
    if (!context) return fatal("OpenGL 3.3 is required.");
    SDL_GL_SetSwapInterval(screenshot.empty() ? 1 : 0);

    ImGui::CreateContext();
    ImGui::GetIO().IniFilename = nullptr;
    setStyle();
    ImGui_ImplSDL3_InitForOpenGL(window, context);
    ImGui_ImplOpenGL3_Init("#version 330 core");
    CurveRenderer renderer;
    SceneRenderer scene;
    if (!gl.load() || !renderer.init() || !scene.init()) return fatal("Couldn't set up the curve renderer.");

    {
        const Uint32 wakeEvent = SDL_RegisterEvents(1);
        const auto wake = [wakeEvent] {
            SDL_Event e{};
            e.type = wakeEvent;
            SDL_PushEvent(&e);
        };
        Plotter plotter(wake);
        App app(plotter, renderer, scene, window, wake);
        if (expressions.size() == 1 && (isFileFor(false, expressions[0]) || isFileFor(true, expressions[0])))
            app.startWithFile(expressions[0], space);
        else if (!expressions.empty() || !screenshot.empty()) app.startWithExpressions(expressions, space);
        else app.startSession(space);

        // Frames are drawn only in response to events. ImGui can need a couple of
        // extra ones to settle, e.g. after a click opens or moves something.
        int framesLeft = 3;
        // Keys that move the focus take a few frames to do so, and ImGui would drop
        // anything typed meanwhile. Leave it in SDL's queue until the focus arrives.
        int holdInput = 0, focusFrames = 0;
        bool draining = false; // ImGui may spread the events it got over several frames
        const auto movesFocus = [](const SDL_Event& e) {
            if (e.type != SDL_EVENT_KEY_DOWN) return false;
            const SDL_Keycode k = e.key.key;
            return k == SDLK_RETURN || k == SDLK_KP_ENTER || k == SDLK_TAB || k == SDLK_UP ||
                   k == SDLK_DOWN || k == SDLK_BACKSPACE ||
                   ((e.key.mod & SDL_KMOD_CTRL) && (k == SDLK_Z || k == SDLK_Y)); // undo, redo
        };
        Pacer pacer(window);
        for (bool running = true; running;) {
            SDL_Event e;
            bool have;
            if (framesLeft > 0 && screenshot.empty()) pacer.wait();
            if (holdInput > 0) have = false;
            else if (framesLeft > 0) have = SDL_PollEvent(&e);
            else {
                int wait = ImGui::GetIO().WantTextInput ? 400 // caret
                           : app.wantsLaterFrame()      ? 500
                                                        : -1;
                if (const double action = app.nextActionIn(); action >= 0) {
                    const int until = int(std::ceil(action * 1000));
                    wait = wait < 0 ? until : std::min(wait, until);
                }
                have = wait < 0 ? SDL_WaitEvent(&e) : SDL_WaitEventTimeout(&e, wait);
            }
            for (; have; have = SDL_PollEvent(&e)) {
                updateMousePosition(e);
                ImGui_ImplSDL3_ProcessEvent(&e);
                handleTouch(app, window, e);
                if (e.type == SDL_EVENT_QUIT) app.requestQuit();
                if (e.type == SDL_EVENT_DROP_FILE && e.drop.data) app.requestOpen(e.drop.data);
                framesLeft = e.type == wakeEvent ? std::max(framesLeft, 1) : 3;
                if (movesFocus(e)) {
                    holdInput = e.key.key == SDLK_TAB ? 3 : 1;
                    draining = true;
                    break;
                }
            }
            if (app.quitting()) break;
            if (framesLeft > 0) --framesLeft;
            if (SDL_GetWindowFlags(window) & SDL_WINDOW_MINIMIZED) continue;

            pacer.begin();
            ImGui_ImplOpenGL3_NewFrame();
            ImGui_ImplSDL3_NewFrame();
            catchUpWithMouse();
            ImGui::NewFrame();
            app.frame();
            if (holdInput > 0) --holdInput;
            const bool inputLeft = !ImGui::GetCurrentContext()->InputEventsQueue.empty();
            draining = draining && inputLeft;
            if (draining) holdInput = std::max(holdInput, 1);
            if (app.movingFocus()) {
                // Bounded, in case the row can't take the focus after all.
                if (++focusFrames <= 5) holdInput = std::max(holdInput, 1);
            } else if (std::exchange(focusFrames, 0) > 0) {
                holdInput = std::max(holdInput, 1); // a field gets Enter only a frame later
            }
            if (app.animating() || inputLeft) framesLeft = std::max(framesLeft, 1);
            ImGui::Render();
            ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());
            if (renderer.unfinished() || scene.unfinished()) framesLeft = std::max(framesLeft, 1);
            if (!screenshot.empty() && framesLeft == 0 && plotter.idle()) {
                // Results may have arrived after this frame was built; draw once more.
                static bool settled = false;
                if (std::exchange(settled, true)) {
                    int w, h;
                    SDL_GetWindowSizeInPixels(window, &w, &h);
                    if (!saveScreenshot(screenshot, w, h)) return fatal("Couldn't save the image.");
                    running = false;
                }
                framesLeft = 1;
            }
            pacer.finished();
            SDL_GL_SwapWindow(window);
            pacer.shown();
        }
    }

    renderer.shutdown();
    scene.shutdown();
    ImGui_ImplOpenGL3_Shutdown();
    ImGui_ImplSDL3_Shutdown();
    ImGui::DestroyContext();
    SDL_GL_DestroyContext(context);
    SDL_DestroyWindow(window);
    SDL_Quit();
    return 0;
}

} // namespace

int main(int argc, char** argv) {
    // Builds for newer processors would otherwise just crash on others.
#ifdef __AVX512F__
    const bool supported = SDL_HasAVX512F();
#elif defined(__AVX2__)
    const bool supported = SDL_HasAVX2();
#else
    const bool supported = true;
#endif
    if (supported) return run(argc, argv);
    SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "desmic",
                             "This version of desmic is for newer processors.\n"
                             "Use the one for x86-64, which works on all of them.", nullptr);
    return 1;
}
