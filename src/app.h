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
#include "catalog.h"
#include "document.h"
#include "expression.h"
#include "formula_edit.h"
#include "history.h"
#include "plotter.h"
#include "scene_renderer.h"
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
    // What the folder makes of it: whether it's in the graph and in the list
    bool shown = true, listed = true;
    // An action that repeats, and when it's next
    bool repeating = false;
    double nextRun = 0;

    bool isBlank() const {
        return input.text.empty() && input.columns.empty() && !input.isFolder;
    }
};

class App {
public:
    // `wake` makes the main loop run a frame, and may be called from any thread.
    App(Plotter& plotter, CurveRenderer& renderer, SceneRenderer& scene, SDL_Window* window,
        std::function<void()> wake);

    // How to begin: where the last session left off, with a file, or with expressions.
    // `space` is for 3D mode. Without it, the session or the file decides.
    void startSession(bool space);
    void startWithFile(const std::string& path, bool space);
    void startWithExpressions(const std::vector<std::string>& expressions, bool space);

    // These first ask what to do about unsaved changes, if there are any.
    void requestOpen(const std::string& path);
    void requestQuit() { request(Action::Quit); }
    bool quitting() const { return quit_; }

    // Fingers on a touchscreen, in window coordinates. ImGui only knows about the first.
    void fingerDown(std::uint64_t id, ImVec2 at);
    void fingerMoved(std::uint64_t id, ImVec2 at);
    void fingerUp(std::uint64_t id);

    void frame();
    // True while something moves by itself, so frames are needed without any input.
    bool animating() const;
    // Seconds until an action repeats, or less than 0 if none does.
    double nextActionIn() const;
    // True while keyboard focus is moving to another row, which takes a few frames.
    bool movingFocus() const { return focus_ >= 0 || caretToEnd_ >= 0 || cellFocus_.row >= 0; }
    // True if there's something to save once things settle down, within a second or so.
    bool wantsLaterFrame() const { return session_ && seenSession_ != writtenSession_; }

private:
    // Files (files.cpp)
    enum class Action { None, New, OpenPath, Quit };
    void request(Action action, const std::string& path = {});
    void ask(Action action);
    void perform(Action action);
    Document document(bool complete) const;
    void load(const Document& document);
    void startBlank(bool space);
    void switchMode();
    void bringLine();
    void loadSession();
    std::string sessionPath() const { return sessionFolder_ + "session" + extensionFor(settings_.space); }
    bool isModified() const;
    bool isViewModified() const;
    void markSaved();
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
    bool endsBlank() const { return !rows_.empty() && rows_.back().isBlank() && !rows_.back().inFolder; }
    std::size_t writtenRows() const { return rows_.size() - endsBlank(); }
    void keepBlankLine();
    void dropBlankLine();
    std::vector<Input> inputs() const; // of all rows
    void analyzeRows();
    Analyzer analyzer_;
    Analysis alsoAnalyzed(const std::string& text) const; // one more line
    void removeRow(std::size_t index);
    void handleUndoKeys();
    void drawUndoButton(bool redo);
    void undo(bool redo);
    void restore(const History::State& state);
    void restoreView(const View& view);
    View inCurrentAxes(const View& view);
    History::State currentState() const;
    void recordHistory();
    void drawPanel();
    enum class Item { None, Expression, Note, Table, Folder };
    Item drawAddMenu();
    void addItem(Item item);
    void scrollByTouch();
    struct RowChanges {
        int insertAt = -1, removeAt = -1, moveFrom = -1, moveTo = -1;
        int cleared = -1; // everything in it was just deleted
        std::string insertText;
        int duplicate = -1, ungroup = -1;
    };
    void applyChanges(const RowChanges& changes);
    void refreshFolders(); // after anything about them changed
    void duplicateRow(std::size_t index);
    void drawFolder(int index, bool takeFocus, RowChanges& changes);
    void openMenuOnItem(const char* id, const char* tip);
    void dragRow(int index, const char* text, RowChanges& changes);
    void moveFocus(int index); // with the arrow keys
    void drawRow(int index, bool takeFocus, RowChanges& changes);
    void drawRowField(int index, bool takeFocus, RowChanges& changes);
    void drawRowHandle(int index, RowChanges& changes);
    void acceptDroppedRow(int index, RowChanges& changes);
    void drawRowDetails(int index, RowChanges& changes);
    void drawParameterRange(Row& row, bool second = false);
    void drawSlider(Row& row);
    void drawSliderSettings(Row& row, int focusField);
    void drawStyleMenu(Row& row, Style& style, RowChanges* changes = nullptr);
    void drawDragSettings(const Row& row, Style& style) const;
    void drawValues(const Analysis& analysis);
    void drawAction(Row& row);
    void drawBinSettings(Row& row);
    void drawDerivativeButton(int index, RowChanges& changes);
    void playSliders(double seconds);
    // Actions change the text of other rows. If they repeat, that isn't a step to undo.
    void run(const Analysis& action, bool repeats);
    void repeatActions();

    // The list of everything that can be typed (function_menu.cpp)
    void drawFunctionMenu();
    void typeFromMenu(const CatalogEntry& entry);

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
    // `item` is for lists of colors
    Color baseColor(const Style& style, std::size_t item = 0) const;
    const std::vector<Color>* namedColor(const std::string& name) const;
    Color blendColor(float amount) const;
    ImU32 blend(float amount, float alpha = 1) const; // from the background to the text's color
    void drawSettings();
    void drawAxisSettings(bool isX);
    void drawRangeFields(int firstField, const double (&shown)[2],
                         const std::function<void(double, double)>& apply);
    void drawTheme();
    void drawAdvanced();

    // Graph (graph.cpp)
    void drawGraph();
    void handleMouse(bool hovered);
    void handleWheel(bool hovered);
    void pinchWithFingers();
    struct Pinch {
        ImVec2 before, now; // the middle of the fingers
        float factor;       // for zooming
    };
    Pinch measurePinch(bool x, bool y) const; // along those axes
    enum class Axis { None, X, Y, Z };
    Axis axisNear(ImVec2 a, ImVec2 b, float distance) const;
    void drawButtons();
    struct Tick {
        double at; // in units of the axis
        bool major;
        std::string label{};
    };
    std::vector<Tick> ticks(bool isX) const;
    // Those with even steps, where `typed` is the setting for them.
    static std::vector<Tick> evenTicks(double low, double high, double unitsPerPixel, const std::string& typed);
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
    void addCurves(ImDrawList* dl); // has them drawn there
    void renderCurves();
    void connectPoints(ImDrawList* dl, const Row& row) const;
    void drawPoints(ImDrawList* dl, bool hovered) const;
    void drawIntersections(ImDrawList* dl, bool hovered) const;
    void drawReadout(ImDrawList* dl, ImVec2 at, const std::string& text, bool below) const;
    View defaultView() const;
    void resetView() { view_ = defaultView(); }
    void setView(const Document::View& view);
    void equalizeScales();
    void limitView();
    void amendView(const View& before);
    void setLog(bool isX, bool isLog);
    void convertAxis(bool isX, bool isLog);
    void zoom(double factorX, double factorY, ImVec2 about);
    void scroll(float wheel);
    // How far the mouse was from the origin when a drag began, and how far it has moved away from it since
    // then, before this frame and now
    struct Pull {
        double from, before, now;
        Pull operator+(const Pull& o) const { return {from + o.from, before + o.before, now + o.now}; }
        double factor(double pixel = 1) const; // to zoom by, if the origin is to stay in place
    };
    static Pull pullFrom(double origin, double start, double before, double now);
    void stretch();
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
    // Index of the row with an action for clicking there, or -1
    int clickableAt(ImVec2 p);
    const std::string& labelText(const std::string& label) const; // with the values of ${...}
    bool isClick() const; // or will be, if the mouse is released now
    bool mayBecomeClick() const; // so what has moved until now may not count
    void clickGraph(ImVec2 p);
    void updateIntersections();
    Row* sliderNamed(const std::string& name);
    bool isMovable(const Coordinate& c) const {
        return c.isLiteral() || const_cast<App*>(this)->sliderNamed(c.variable);
    }
    // Whether dragging this point can change its x and y. Never in 3D.
    std::array<bool, 2> dragsAlong(const Row& row, const Point& point) const;
    void movePoint(PointRef ref, double x, double y); // as far as it can be dragged

    // The same in 3D (space.cpp)
    const View& shownView() const; // of the present mode
    void projectSpace();
    void zoomSpace(double factor);
    void scrollSpace(float wheel);
    void stretchSpace();
    void stretchSpaceAxis(Axis axis);
    void panSpace(double dx, double dy);
    void zoomSpaceAxis(double factor, Axis axis, ImVec2 about);
    void panSpaceAxis(Axis axis, ImVec2 from, ImVec2 to);
    void equalizeSpace();
    void handleSpaceMouse(bool hovered);
    void pinchSpace();
    void pinchSpaceAxis(Axis axis);
    std::array<double, 3> inCube(const Point& point) const;
    ImVec2 onScreen(const Point& point) const; // in either mode
    struct SpacePlace {
        int row; // index
        SpaceTrace trace;
    };
    std::optional<SpacePlace> spaceCurveNear(ImVec2 p) const;
    bool isHidden(const Point& point) const; // behind a surface
    std::string coordinates(const Point& point) const;
    void drawSpace(ImDrawList* dl, bool hovered);
    std::vector<Tick> spaceTicks(int axis) const; // in pixels of the cube
    const GraphSettings::Axis& spaceAxis(int axis) const;
    void addSpaceGrid();
    std::array<double, 3> axisLine(int axis) const; // its middle
    void addSpacePoints(const std::optional<PointRef>& marked);
    void drawSpaceNumbers(ImDrawList* dl) const;
    // Where an axis has its numbers: an edge of the cube, or the axis itself if there's no box.
    struct NumberedEdge {
        std::array<double, 3> middle; // in the cube
        ImVec2 low, high;             // its ends on the screen
        double lowDistance, highDistance; // of those from the viewer, in any unit
        ImVec2 out;  // the direction in which the numbers are, with a length of 1
        bool isAxis; // rather than an edge
        // How far along it a place on the screen is, from 0 to 1 and on beyond its ends
        double along(ImVec2 p) const;
    };
    std::optional<NumberedEdge> numberedEdge(int axis) const;
    Axis spaceAxisNear(ImVec2 a, ImVec2 b, float reach) const;
    void drawSpaceAxisSettings(int axis);

    Plotter& plotter_;
    CurveRenderer& renderer_;
    SceneRenderer& scene_;
    std::vector<Row> rows_;
    int nextId_ = 0;
    std::size_t nextColor_ = 0;
    int focus_ = -1;      // row that takes keyboard focus in the next frame
    int caretToEnd_ = -1; // id of the row whose caret should move once it's active
    int caretAt_ = -1;    // where to instead of the end, unless it's -1
    struct {
        int row = -1; // id
        ImGuiID field = 0;
    } typed_; // where the last typing was, for the menu of functions
    std::string search_; // in that menu
    std::vector<std::pair<std::string, std::vector<Color>>> namedColors_;
    mutable std::unordered_map<std::string, std::string> labels_; // see labelText
    struct {
        std::string text, error;
    } clickAction_; // the one that was last checked in the style menu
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
    View view_; // its size is also that of the graph in 3D
    SpaceView space_;
    Projection projection_; // of that
    std::vector<SceneRenderer::Mark> marks_;
    std::vector<CurveRenderer::Item> items_;
    std::shared_ptr<const std::vector<Intersection>> intersections_; // of selected_
    std::vector<Intersection> labeled_; // those that were clicked, which keep their coordinates
    GraphSettings settings_;
    Preferences preferences_;
    std::string preferencesPath_, writtenPreferences_;
    std::string rangeText_[6]; // x min, x max, y min, y max, z min, z max
    int editedRange_ = -1;     // the one being typed in

    // AlongAxis and StretchAxis go by dragAxis_, and the latter is only for 3D. Stretch keeps the proportions,
    // and StretchBoth doesn't.
    enum class Drag {
        None, Pan, Rotate, AlongAxis, Stretch, StretchBoth, StretchX, StretchY, StretchAxis, Point, Fingers
    };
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
    Axis dragAxis_ = Axis::None; // for AlongAxis and StretchAxis
    // Once scrolling stretches one axis, it stays with it, even if zooming moves the
    // other axis under the mouse.
    Axis scrollAxis_ = Axis::None;
    ImVec2 scrollAt_;
    bool scrollStays_ = false; // the same in 3D, also if it's all axes
    float scrolled_ = 0; // last, which led to this view:
    View scrolledView_;
    Axis highlight_ = Axis::None;
    bool usingMouse_ = false;  // rather than typing
    bool touchScroll_ = false; // a finger is scrolling the expression list
    bool holding_ = false;     // a finger is held on something that waits for it

    // The 2D and the 3D graph are separate, each with its own list, settings, file and steps to
    // undo. This is the one that isn't shown, and the members of the same names are the other.
    struct OtherGraph {
        std::vector<Row> rows{};
        std::size_t nextColor = 0;
        GraphSettings settings{};
        View view{};
        SpaceView space{};
        bool reset = true;
        History history{};
        bool newHistory = true;
        std::string path{}, savedContent{};
        std::optional<View> savedView{};
        SpaceView savedSpace{};
        bool modified = false;
    };
    OtherGraph other_;
    bool switching_ = false; // to the other mode in the next frame
    std::optional<RowData> brought_; // a line to take along then

    SDL_Window* window_;
    std::string path_;         // of the open file; empty if it has none yet
    std::string savedContent_; // the document as of the last save, without its view
    std::optional<View> savedView_; // and that; empty until the next frame if it's the default one
    SpaceView savedSpace_;          // the same in 3D
    std::string title_;
    bool quit_ = false;
    Action pending_ = Action::None; // waiting for the answer about unsaved changes
    std::string pendingPath_;
    bool askedOther_ = false; // also about the graph of the other mode, when quitting
    std::string message_; // shown in a window until dismissed
    enum class PathPrompt { None, Open, Save };
    PathPrompt pathPrompt_ = PathPrompt::None; // used if there's no system file dialog
    std::string typedPath_;
    bool dialogOpen_ = false;
    // The session is saved by itself, so closing the app never loses anything. Each mode has a
    // file for it, and the one of the graph that isn't shown is always up to date.
    bool session_ = false;
    std::string sessionFolder_, seenSession_, writtenSession_;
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
// The same, but `at` a place instead of the mouse: its top left corner, or the right one if `isLeft`.
// Where there isn't enough room, it's moved just as far as necessary.
bool beginMenu(const char* id, ImVec2 at, bool isLeft = false);
// For a menu below the last item.
ImVec2 belowItem();
// With at most that many digits, like "%.*g", but never "-0".
std::string shortNumber(double value, int digits);
// One of the values, or "undefined". Complex numbers look like 1 + 2i.
std::string valueText(const Analysis& analysis, std::size_t i, int digits);
ImU32 toColor(const Color& color, float opacity);
// Readable on top of lines.
void outlinedText(ImDrawList* dl, ImVec2 p, ImU32 color, ImU32 outline, const std::string& text);
// The step of a slider that has none of its own.
double automaticStep(const Slider& slider);
// Rounds to a multiple of `step`, without leftovers like 0.30000000000000004.
double roundTo(double value, double step);
// Keeps the scale where doubles can still tell neighboring pixels apart.
double clampUnits(double units, double center);

} // namespace desmic
