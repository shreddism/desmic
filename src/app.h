// The interface: an expression list on the left and the graph on the right.
#pragma once
#include <imgui.h>

#include <chrono>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include "curve_renderer.h"
#include "document.h"
#include "expression.h"
#include "formula_edit.h"
#include "history.h"
#include "plotter.h"
#include "trace.h"

struct SDL_Window;

namespace desmic {

// Size of the text outside the expression list, which has a setting of its own.
constexpr float kInterfaceSize = 17;

struct Row : RowData {
    int id = 0;
    Analysis analysis{};
    // What was last sent to the plotter.
    std::shared_ptr<const Curve> plotted{};
    View plottedView{};
    int plottedDetail = 1;

    bool isBlank() const { return input.text.empty() && input.columns.empty(); }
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
    bool movingFocus() const { return focus_ >= 0 || caretToEnd_ >= 0 || cellFocus_.row >= 0; }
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
    // The list always ends with a blank line to write in. It isn't saved or part of undo.
    std::size_t writtenRows() const { return rows_.size() - (!rows_.empty() && rows_.back().isBlank()); }
    void keepBlankLine();
    void dropBlankLine();
    std::vector<Input> inputs() const; // of all rows
    void analyzeRows();
    void removeRow(std::size_t index);
    void handleUndoKeys();
    void drawUndoButton(bool redo);
    void restore(const History::State& state);
    void restoreView(const View& view);
    View inCurrentAxes(const View& view);
    History::State currentState() const;
    void recordHistory();
    void drawPanel();
    enum class Item { None, Expression, Note, Table };
    Item drawAddMenu();
    void addItem(Item item);
    void scrollByTouch();
    struct RowChanges {
        int insertAt = -1, removeAt = -1, moveFrom = -1, moveTo = -1;
        int cleared = -1; // everything in it was just deleted
        std::string insertText;
    };
    void drawRow(int index, bool takeFocus, RowChanges& changes);
    void drawRowField(int index, bool takeFocus, RowChanges& changes);
    void drawRowHandle(int index, RowChanges& changes);
    void acceptDroppedRow(int index, RowChanges& changes);
    void drawRowDetails(int index, RowChanges& changes);
    void drawParameterRange(Row& row);
    void drawSlider(Row& row);
    void drawSliderSettings(Row& row, int focusField);
    void drawStyleMenu(const Row& row, Style& style);
    void drawValues(const Analysis& analysis);
    void drawDerivativeButton(int index, RowChanges& changes);
    void playSliders(double seconds);
    // `freeStep` is the rounding used if the slider has no step of its own.
    void setSlider(Row& row, double value, double freeStep);
    std::string sliderText(const Row& row, double value, double freeStep) const;
    double sliderValue(const Row& row, double value, double freeStep) const; // rounded

    // Like ImGui::InputText, but shows the text as a formula. (formula_input.cpp)
    bool formulaInput(const char* label, std::string* text, ImGuiInputTextFlags flags,
                      ImGuiInputTextCallback callback = nullptr, void* data = nullptr);
    void formulaText(const std::string& text); // like ImGui::TextDisabled

    // Tables (table.cpp)
    void makeTable(Row& row);
    void addColumn(Row& row);
    std::string unusedName(char letter) const;
    void drawTable(int index, bool takeFocus);
    void drawHeader(Row& row, int column);
    void drawCell(Row& row, int column, int line);
    void pasteCells(Row& row, int column, int line, const std::string& text);

    // Settings (settings.cpp)
    void loadPreferences();
    void applyTheme();
    ImU32 color(const Style& style) const; // with its opacity
    Color baseColor(const Style& style) const;
    ImU32 blend(float amount, float alpha = 1) const; // from the background to the text's color
    void drawSettings();
    void drawAxisSettings(bool isX);
    void drawTheme();
    void drawAdvanced();

    // Graph (graph.cpp)
    void drawGraph();
    void handleMouse(bool hovered);
    void handleWheel(bool hovered);
    void pinchWithFingers();
    enum class Axis { None, X, Y };
    Axis axisNear(ImVec2 a, ImVec2 b, float distance) const;
    void drawButtons();
    struct Tick {
        double at; // in units of the axis
        bool major;
        std::string label{};
    };
    std::vector<Tick> ticks(bool isX) const;
    void drawPolarGrid(ImDrawList* dl) const;
    void drawGrid(ImDrawList* dl) const;
    bool requestCurves(); // whether there's anything new to plot
    void collectCurves(); // what there is to draw by now
    std::chrono::duration<double> frameTime() const; // on the display that the window is on
    // Have plots ready for what's likely to come next.
    void prepareAhead();
    PlottedLines plottedLines() const;
    bool prepareSlider();
    void prepareSteps();
    void renderCurves();
    void connectPoints(ImDrawList* dl, const Row& row) const;
    void drawPoints(ImDrawList* dl, bool hovered) const;
    void drawIntersections(ImDrawList* dl, bool hovered) const;
    void drawReadout(ImDrawList* dl, ImVec2 at, const std::string& text, bool below) const;
    void resetView();
    void setView(const Document::View& view);
    void equalizeScales();
    void limitView();
    void setLog(bool isX, bool isLog);
    void convertAxis(bool isX, bool isLog);
    void zoom(double factorX, double factorY, ImVec2 about);
    void scroll(float wheel);
    ImVec2 toScreen(double x, double y) const;
    std::pair<double, double> toWorld(ImVec2 p) const;
    // `error` is how far off they may be, in pixels.
    std::string coordinates(double x, double y, double error = 0) const;

    struct PointRef {
        int row; // index
        std::size_t point;
    };
    std::optional<PointRef> pointNear(ImVec2 p, bool movableOnly);
    struct CurvePlace {
        int row; // index
        Trace trace;
    };
    std::optional<CurvePlace> curveNear(ImVec2 p) const;
    std::optional<Intersection> intersectionNear(ImVec2 p) const;
    bool isClick() const; // or will be, if the mouse is released now
    void clickGraph(ImVec2 p);
    void updateIntersections();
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
    // id of the row that was typed in last, or whose curve was clicked. New items go below
    // it, and the graph shows where its curve meets others.
    int selected_ = -1;
    int sliderInUse_ = -1; // id of the row whose slider the mouse is on
    // What the plotter was last told to prepare for: a slider and all other lines, or a
    // place in the history.
    struct Prepared {
        int slider = -1; // id
        std::uint64_t revision = 0;
        std::shared_ptr<const PlottedLines> lines{};
        Slider bounds{};
        View view{};
        std::vector<std::string> texts{}; // for each position of the slider
    };
    Prepared prepared_;
    struct Cell {
        int row = -1; // id
        int column = 0, line = 0;
    };
    Cell cellFocus_;      // takes keyboard focus next
    bool changed_ = true, reset_ = true;
    float panelWidth_ = 340;
    History history_;
    bool newHistory_ = true;       // start over from the current rows
    std::uint64_t gesture_ = 1;    // counts what should become separate steps to undo
    bool held_ = false;            // a mouse button or finger was down in the last frame
    double lastEdit_ = 0;
    ImGuiID lastField_ = 0;
    bool rowFieldActive_ = false;  // typing in a field whose undo is handled here

    struct CachedFormula {
        std::string text;
        float size = 0;
        Formula formula;
        float scroll = 0;
        Caret caret{};
        Ghosts ghosts{};
    };
    std::unordered_map<ImGuiID, CachedFormula> formulas_;
    bool formulaDrag_ = false;    // selecting with the mouse
    bool formulaUsedKey_ = false; // Up or Down moved the caret, rather than to another row

    ImVec2 graphPos_;
    View view_;
    std::vector<CurveRenderer::Item> items_;
    std::shared_ptr<const std::vector<Intersection>> intersections_; // of selected_
    std::vector<Intersection> labeled_; // those that were clicked, which keep their coordinates
    GraphSettings settings_;
    Preferences preferences_;
    std::string preferencesPath_, writtenPreferences_;
    std::string rangeText_[4]; // x min, x max, y min, y max
    int editedRange_ = -1;     // the one being typed in

    enum class Drag { None, Pan, Stretch, StretchX, StretchY, Point, Fingers };
    Drag drag_ = Drag::None;
    bool clicking_ = false; // unless the mouse moves or another finger comes down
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
    float scrolled_ = 0; // last, which led to this view:
    View scrolledView_;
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

// The interface's own text size, for as long as this exists. For what belongs to the
// expression list but isn't part of it, such as menus.
struct InterfaceFont {
    InterfaceFont() { ImGui::PushFont(nullptr, kInterfaceSize); }
    ~InterfaceFont() { ImGui::PopFont(); }
    InterfaceFont(const InterfaceFont&) = delete;
};
// ImGui::SetItemTooltip in that size.
void tooltip(const char* text);
// ImGui::BeginPopup, for popups that Escape should close.
bool beginMenu(const char* id);
// With at most that many digits, like "%.*g".
std::string shortNumber(double value, int digits);
ImU32 toColor(const Color& color, float opacity);
// The step of a slider that has none of its own.
double automaticStep(const Slider& slider);
// Rounds to a multiple of `step`, without leftovers like 0.30000000000000004.
double roundTo(double value, double step);
// Keeps the scale where doubles can still tell neighboring pixels apart.
double clampUnits(double units, double center);

} // namespace desmic
