// The interface: an expression list on the left and the graph on the right.
#pragma once
#include <imgui.h>

#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "curve_renderer.h"
#include "document.h"
#include "expression.h"
#include "history.h"
#include "plotter.h"

struct SDL_Window;

namespace desmic {

struct Row : RowData {
    int id = 0;
    Analysis analysis{};
    // What was last sent to the plotter.
    std::shared_ptr<const Curve> plotted{};
    View plottedView{};
};

class App {
public:
    // `wake` makes the main loop run a frame, and may be called from any thread.
    App(Plotter& plotter, CurveRenderer& renderer, SDL_Window* window, std::function<void()> wake);

    // How to begin: where the last session left off, with a file, or with expressions.
    void startSession();
    void startWithFile(const std::string& path);
    void startWithExpressions(const std::vector<std::string>& expressions);

    // These first ask what to do about unsaved changes, if there are any.
    void requestOpen(const std::string& path) { request(Action::OpenPath, path); }
    void requestQuit() { request(Action::Quit); }
    bool quitting() const { return quit_; }

    // Fingers on a touchscreen, in window coordinates. ImGui only knows about the first.
    void fingerDown(std::uint64_t id, ImVec2 at);
    void fingerMoved(std::uint64_t id, ImVec2 at);
    void fingerUp(std::uint64_t id);

    void frame();
    // True while something moves by itself, so frames are needed without any input.
    bool animating() const;
    // True while keyboard focus is moving to another row, which takes a few frames.
    bool movingFocus() const { return focus_ >= 0 || caretToEnd_ >= 0; }
    // True if there's something to save once things settle down, within a second or so.
    bool wantsLaterFrame() const { return session_ && seenSession_ != writtenSession_; }

private:
    // Files (files.cpp)
    enum class Action { None, New, OpenDialog, OpenPath, Quit };
    void request(Action action, const std::string& path = {});
    void perform(Action action);
    Document document(bool complete) const;
    void load(const Document& document);
    bool isModified() const;
    void markSaved() { savedContent_ = writeDocument(document(false)); }
    void openFile(const std::string& path);
    void save(bool chooseName);
    void saveTo(const std::string& path);
    void showFileDialog(bool saving);
    void handleFileDialogs();
    void updateFiles();
    bool fileWindowOpen() const;
    void writeSession();
    void drawFileMenu();
    void drawFileWindows();

    // Expression list (panel.cpp)
    void addRow(std::size_t at, std::string text = {});
    void analyzeRows();
    void removeRow(std::size_t index);
    void handleUndoKeys();
    void drawUndoButton(bool redo);
    void restore(const History::State& state);
    void recordHistory();
    void drawPanel();
    void scrollByTouch();
    struct RowChanges {
        int insertAt = -1, removeAt = -1, moveFrom = -1, moveTo = -1;
        std::string insertText;
    };
    void drawRow(int index, bool takeFocus, RowChanges& changes);
    void drawRowHandle(int index, RowChanges& changes);
    void acceptDroppedRow(int index, RowChanges& changes);
    void drawRowDetails(int index, RowChanges& changes);
    void drawParameterRange(Row& row);
    void drawSlider(Row& row);
    void drawSliderSettings(Row& row, int focusField);
    void drawStyleMenu(Row& row);
    void playSliders(double seconds);
    // `freeStep` is the rounding used if the slider has no step of its own.
    void setSlider(Row& row, double value, double freeStep);

    // Graph (graph.cpp)
    void drawGraph();
    void handleMouse(bool hovered);
    void handleWheel(bool hovered);
    void pinchWithFingers();
    enum class Axis { None, X, Y };
    Axis axisNear(ImVec2 a, ImVec2 b, float distance) const;
    void drawButtons();
    void drawSettings();
    void drawGrid(ImDrawList* dl) const;
    void updateCurves();
    void renderCurves();
    void drawPoints(ImDrawList* dl, bool hovered) const;
    void resetView();
    void setView(const Document::View& view);
    void equalizeScales();
    void zoom(double factorX, double factorY, ImVec2 about);
    ImVec2 toScreen(double x, double y) const;
    std::pair<double, double> toWorld(ImVec2 p) const;
    std::string coordinates(double x, double y) const;

    struct PointRef {
        int row; // index
        std::size_t point;
    };
    std::optional<PointRef> pointNear(ImVec2 p, bool movableOnly);
    Row* sliderNamed(const std::string& name);
    bool isMovable(const Coordinate& c) const {
        return c.isLiteral() || const_cast<App*>(this)->sliderNamed(c.variable);
    }
    void movePoint(PointRef ref, double x, double y);

    Plotter& plotter_;
    CurveRenderer& renderer_;
    std::vector<Row> rows_;
    int nextId_ = 0;
    std::size_t nextColor_ = 0;
    int focus_ = -1;      // row that takes keyboard focus in the next frame
    int caretToEnd_ = -1; // id of the row whose caret should move once it's active
    bool changed_ = true, reset_ = true;
    float panelWidth_ = 340;
    History history_;
    bool newHistory_ = true;       // start over from the current rows
    std::uint64_t gesture_ = 1;    // counts what should become separate steps to undo
    double lastEdit_ = 0;
    ImGuiID lastField_ = 0;
    bool rowFieldActive_ = false;  // typing in a field whose undo is handled here

    ImVec2 graphPos_;
    View view_;
    std::vector<CurveRenderer::Item> items_;
    bool showGrid_ = true, showMinorGrid_ = true, showNumbers_ = true;
    std::string rangeText_[4]; // x min, x max, y min, y max
    int editedRange_ = -1;     // the one being typed in

    enum class Drag { None, Pan, Stretch, StretchX, StretchY, Point, Fingers };
    Drag drag_ = Drag::None;
    ImVec2 dragStart_;
    PointRef dragPoint_{};
    ImVec2 dragOffset_; // from the mouse to the point's center
    float dragGrowth_ = 0; // 0 to 1: how far dragPoint_ has expanded

    struct Finger {
        std::uint64_t id;
        ImVec2 at, before; // now, and in the last frame
    };
    std::vector<Finger> fingers_; // those that came down on the graph
    Axis fingerAxis_ = Axis::None; // the only one they stretch, if any
    // Once scrolling stretches one axis, it stays with it, even if zooming moves the
    // other axis under the mouse.
    Axis scrollAxis_ = Axis::None;
    ImVec2 scrollAt_;
    Axis highlight_ = Axis::None;
    bool usingMouse_ = false;  // rather than typing
    bool touchScroll_ = false; // a finger is scrolling the expression list
    bool holding_ = false;     // a finger is held on something that waits for it

    SDL_Window* window_;
    std::string path_;         // of the open file; empty if it has none yet
    std::string savedContent_; // the document as of the last save, without its view
    std::string title_;
    bool quit_ = false;
    Action pending_ = Action::None; // waiting for the answer about unsaved changes
    std::string pendingPath_;
    std::string message_; // shown in a window until dismissed
    enum class PathPrompt { None, Open, Save };
    PathPrompt pathPrompt_ = PathPrompt::None; // used if there's no system file dialog
    std::string typedPath_;
    bool dialogOpen_ = false;
    // The session is saved by itself, so closing the app never loses anything.
    bool session_ = false;
    std::string sessionPath_, seenSession_, writtenSession_;
    double seenAt_ = 0;
};

// ImGui::BeginPopup, for popups that Escape should close.
bool beginMenu(const char* id);
// Rounds to a multiple of `step`, without leftovers like 0.30000000000000004.
double roundTo(double value, double step);
ImU32 toImColor(const Style& style);

} // namespace desmic
