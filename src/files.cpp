#include "app.h"

#include <SDL3/SDL.h>
#include <imgui_stdlib.h>

#include <algorithm>
#include <random>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <mutex>
#include <utility>

namespace desmic {
namespace {

namespace fs = std::filesystem;

// Paths are UTF-8 everywhere else in the program.
fs::path toPath(const std::string& s) { return fs::path(std::u8string(s.begin(), s.end())); }
std::string fromPath(const fs::path& p) {
    const std::u8string s = p.u8string();
    return {s.begin(), s.end()};
}

std::optional<std::string> readFile(const std::string& path) {
    std::error_code ec;
    if (!fs::is_regular_file(toPath(path), ec)) return std::nullopt;
    std::ifstream in(toPath(path), std::ios::binary);
    std::string text{std::istreambuf_iterator<char>(in), {}};
    if (!in) return std::nullopt;
    return text;
}

// Writes a new file and then swaps it in, so a failure can't damage the old one.
bool writeFile(const std::string& path, const std::string& text) {
    std::error_code ec;
    fs::path target = toPath(path);
    if (fs::is_symlink(target, ec)) target = fs::canonical(target, ec);
    if (ec && ec != std::errc::no_such_file_or_directory) return false;
    fs::path temporary = target;
    temporary += ".tmp";
    {
        std::ofstream out(temporary, std::ios::binary | std::ios::trunc);
        out << text;
        out.close();
        if (!out) {
            fs::remove(temporary, ec);
            return false;
        }
    }
    fs::rename(temporary, target, ec);
    if (!ec) return true;
    std::error_code ignored;
    fs::remove(temporary, ignored);
    return false;
}

// Answers from system file dialogs. They can arrive on another thread, and even
// after the app has moved on, so they're kept apart from it.
struct DialogAnswer {
    bool saving;
    std::optional<std::string> path; // nothing if there's no dialog available
};
std::mutex dialogMutex;
std::vector<DialogAnswer> dialogAnswers;
std::function<void()> dialogWake;

void SDLCALL onDialog(void* saving, const char* const* files, int) {
    std::lock_guard lock(dialogMutex);
    DialogAnswer answer{saving != nullptr, std::nullopt};
    if (files) answer.path = files[0] ? files[0] : "";
    dialogAnswers.push_back(std::move(answer));
    if (dialogWake) dialogWake();
}

constexpr SDL_DialogFileFilter kOpenFilters[] = {{"desmic graphs", "desmic;desmic3d"}, {"All files", "*"}};
constexpr SDL_DialogFileFilter kSaveFilters[] = {{"desmic graphs", "desmic"}, {"All files", "*"}};
constexpr SDL_DialogFileFilter kSaveSpaceFilters[] = {{"desmic 3D graphs", "desmic3d"}, {"All files", "*"}};

// Adds the one for the mode if there's none, and replaces the one for the other mode.
std::string withExtension(const std::string& path, bool space) {
    if (isFileFor(!space, path))
        return path.substr(0, path.size() - std::string_view(extensionFor(!space)).size()) + extensionFor(space);
    return toPath(path).has_extension() ? path : path + extensionFor(space);
}

std::optional<Document> readGraph(const std::string& path, std::string& error) {
    const auto text = readFile(path);
    if (!text) error = "The file can't be read.";
    auto d = text ? readDocument(*text, error) : std::nullopt;
    if (d && isFileFor(true, path)) d->settings.space = true;
    return d;
}

} // namespace

App::App(Plotter& plotter, CurveRenderer& renderer, SceneRenderer& scene, SDL_Window* window,
         std::function<void()> wake)
    : plotter_(plotter), renderer_(renderer), scene_(scene), window_(window) {
    std::lock_guard lock(dialogMutex);
    dialogWake = std::move(wake);
    loadPreferences();
}

// ---------------------------------------------------------------- documents

// `complete` includes the view, and where the document is saved.
Document App::document(bool complete) const {
    Document d;
    d.rows.assign(rows_.begin(), rows_.begin() + std::ptrdiff_t(writtenRows()));
    d.settings = settings_;
    // Without anything random, it doesn't matter.
    if (std::none_of(rows_.begin(), rows_.end(), [](const Row& r) { return r.analysis.isRandom; }))
        d.settings.seed = 0;
    if (complete) {
        d.file = path_;
        d.isFileView = !isViewModified();
        if (settings_.space) d.spaceView = space_;
        else if (!reset_) d.view = Document::View{view_.cx, view_.cy, view_.unitsX, view_.unitsY};
    }
    return d;
}

// Replaces the graph that's shown. The document must be for the present mode.
void App::load(const Document& d) {
    plotter_.clear();
    prepared_ = {};
    rows_.clear();
    for (const RowData& data : d.rows) {
        Row row;
        static_cast<RowData&>(row) = data;
        row.id = nextId_++;
        rows_.push_back(std::move(row));
    }
    nextColor_ = rows_.size();
    addRow(rows_.size()); // the blank line isn't in files, so one at the end of them is another
    selected_ = -1;
    settings_ = d.settings;
    if (settings_.seed == 0 && std::none_of(d.rows.begin(), d.rows.end(), [](const RowData& r) {
            return r.input.text.find("random") != std::string::npos ||
                   r.input.text.find("shuffle") != std::string::npos;
        }))
        settings_.seed = std::random_device{}(); // not the same numbers in every new graph
    view_.logX = settings_.x.isLog;
    view_.logY = settings_.y.isLog;
    reset_ = !d.view;
    if (d.view) setView(*d.view);
    space_ = d.spaceView.value_or(SpaceView{});
    View& v = space_.view;
    v.unitsX = clampUnits(v.unitsX, v.cx), v.unitsY = clampUnits(v.unitsY, v.cy), v.unitsZ = clampUnits(v.unitsZ, v.cz);
    drag_ = Drag::None;
    focus_ = int(rows_.size()) - 1;
    changed_ = true;
    newHistory_ = true;
}

bool App::isModified() const {
    const bool blank = std::all_of(rows_.begin(), rows_.end(),
                                   [](const Row& r) { return r.input == Input{}; });
    if (blank && path_.empty()) return false;
    return isViewModified() || writeDocument(document(false)) != savedContent_;
}

// Goes by the same rules as undo, so that moving back makes it unmodified again.
bool App::isViewModified() const {
    const bool clicking = mayBecomeClick();
    if (settings_.space) return !sameView(clicking ? history_.present().space : space_, savedSpace_);
    return savedView_ && !sameView(clicking ? history_.present().view : view_, *savedView_);
}

void App::markSaved() {
    if (changed_) analyzeRows(); // only that tells whether the seed is part of the document
    savedContent_ = writeDocument(document(false));
    savedView_ = reset_ ? std::nullopt : std::optional(view_);
    savedSpace_ = space_;
}

// Begins with nothing in either mode.
void App::startBlank(bool space) {
    for (const bool mode : {!space, space}) {
        Document blank;
        blank.settings.space = mode;
        load(blank);
        markSaved();
        if (mode != space) switchMode();
    }
}

// Shows the graph of the other mode, as it was left, and keeps this one for later.
void App::switchMode() {
    if (session_) writeSession();
    const bool modified = isModified();
    for (Row& r : rows_) {
        plotter_.remove(r.id); // it still remembers the plot
        r.plotted = nullptr;
    }
    const double width = view_.width, height = view_.height;
    std::swap(rows_, other_.rows);
    std::swap(nextColor_, other_.nextColor);
    std::swap(settings_, other_.settings);
    std::swap(view_, other_.view);
    std::swap(space_, other_.space);
    std::swap(reset_, other_.reset);
    std::swap(history_, other_.history);
    std::swap(newHistory_, other_.newHistory);
    std::swap(path_, other_.path);
    std::swap(savedContent_, other_.savedContent);
    std::swap(savedView_, other_.savedView);
    std::swap(savedSpace_, other_.savedSpace);
    other_.modified = modified;
    view_.width = width, view_.height = height; // the window's
    if (session_) preferences_.space = settings_.space;

    drag_ = Drag::None;
    scrolled_ = 0;
    scrollAxis_ = Axis::None;
    scrollStays_ = false;
    selected_ = -1;
    labeled_.clear();
    prepared_ = {};
    focus_ = int(rows_.size()) - 1;
    changed_ = true;
}

// Adds the line that was meant for the other mode, unless it's there from the last time.
void App::bringLine() {
    const auto line = std::exchange(brought_, std::nullopt);
    if (!line) return;
    auto at = std::find_if(rows_.begin(), rows_.end(), [&](const Row& r) { return r.input == line->input; });
    if (at == rows_.end()) {
        const std::size_t end = writtenRows();
        addRow(end);
        at = rows_.begin() + std::ptrdiff_t(end);
        static_cast<RowData&>(*at) = *line;
        at->inFolder = false;
        at->visible = true;
        keepBlankLine();
        at = rows_.begin() + std::ptrdiff_t(end);
    }
    focus_ = int(at - rows_.begin());
}

void App::startSession(bool space) {
    char* folder = SDL_GetPrefPath("", "desmic");
    if (!folder) {
        SDL_Log("The session can't be saved: %s", SDL_GetError());
        return startBlank(space);
    }
    sessionFolder_ = folder;
    SDL_free(folder);

    // There used to be one session for both modes.
    const std::string plane = sessionFolder_ + "session" + extensionFor(false);
    const std::string solid = sessionFolder_ + "session" + extensionFor(true);
    std::string error;
    std::error_code ec;
    if (const auto old = readGraph(plane, error); old && old->settings.space && !fs::exists(toPath(solid), ec)) {
        fs::rename(toPath(plane), toPath(solid), ec);
        space = true;
    }

    startBlank(space || preferences_.space);
    for (int i = 0; i < 2; ++i) { // and back to this mode
        switchMode();
        loadSession();
    }
    session_ = true;
    preferences_.space = settings_.space;
}

// The one of the present mode
void App::loadSession() {
    const std::string path = sessionPath();
    const auto text = readFile(path);
    if (!text) return;
    std::string error;
    auto d = readDocument(*text, error);
    if (!d) {
        // Keep it, rather than let the new session overwrite it.
        std::error_code ec;
        fs::rename(toPath(path), toPath(path + ".unreadable"), ec);
        return;
    }
    d->settings.space = settings_.space;
    if (!d->file.empty()) {
        // Loading the file first gives the content to compare with for changes.
        const auto saved = readGraph(d->file, error);
        const bool same = saved && saved->settings.space == settings_.space;
        if (same) {
            load(*saved);
            markSaved();
            // Clicks may have moved it a little, which doesn't count.
            if (d->isFileView) d->view = saved->view, d->spaceView = saved->spaceView;
        } else {
            savedContent_.clear();
        }
        path_ = d->file;
    }
    load(*d);
}

void App::startWithFile(const std::string& path, bool space) {
    startBlank(space || isFileFor(true, path));
    openFile(path);
}

void App::startWithExpressions(const std::vector<std::string>& expressions, bool space) {
    startBlank(space);
    if (!expressions.empty()) {
        rows_.clear();
        nextColor_ = 0;
    }
    for (const std::string& e : expressions) addRow(rows_.size(), e);
    keepBlankLine();
    focus_ = int(rows_.size()) - 1;
    markSaved();
}

void App::loadPreferences() {
    if (char* folder = SDL_GetPrefPath("", "desmic")) {
        preferencesPath_ = std::string(folder) + "preferences";
        SDL_free(folder);
        if (const auto text = readFile(preferencesPath_)) preferences_ = readPreferences(*text);
    }
    writtenPreferences_ = writePreferences(preferences_);
    applyTheme();
}

// ---------------------------------------------------------------- actions

void App::requestOpen(const std::string& path) {
    if (pending_ != Action::None) return;
    std::string error;
    const auto d = readGraph(path, error);
    if (!d) return openFile(path); // which says what's wrong
    // It replaces the graph of its own mode, so that's the one to ask about.
    if (d->settings.space != settings_.space) switchMode();
    request(Action::OpenPath, path);
}

void App::request(Action action, const std::string& path) {
    if (pending_ != Action::None) return; // already asking
    pendingPath_ = path;
    askedOther_ = false;
    // Quitting a session keeps everything, so there's nothing to ask.
    const bool keepsChanges = action == Action::Quit && session_;
    if (keepsChanges || !isModified()) return perform(action);
    ask(action);
}

void App::ask(Action action) {
    pending_ = action;
    focus_ = -1; // typing would go to the list behind the question
    if (SDL_GetWindowFlags(window_) & SDL_WINDOW_MINIMIZED) SDL_RestoreWindow(window_);
}

void App::perform(Action action) {
    switch (action) {
    case Action::None: break;
    case Action::New: {
        Document blank;
        blank.settings.space = settings_.space;
        load(blank);
        path_.clear();
        markSaved();
        break;
    }
    case Action::OpenPath: openFile(pendingPath_); break;
    case Action::Quit:
        if (session_) {
            writeSession();
        } else if (other_.modified && !std::exchange(askedOther_, true)) {
            switchMode();
            ask(Action::Quit);
            break;
        }
        quit_ = true;
        break;
    }
}

void App::openFile(const std::string& path) {
    std::string error;
    const auto d = readGraph(path, error);
    if (!d) {
        message_ = "Couldn't open " + path + "\n" + error;
        return;
    }
    if (d->settings.space != settings_.space) switchMode();
    load(*d);
    std::error_code ec;
    const fs::path absolute = fs::absolute(toPath(path), ec);
    path_ = ec ? path : fromPath(absolute);
    markSaved();
}

void App::save(bool chooseName) {
    // Files from when both modes used the same kind get a new name in 3D.
    if (path_.empty() || chooseName || isFileFor(!settings_.space, path_)) showFileDialog(true);
    else saveTo(path_);
}

void App::saveTo(const std::string& path) {
    const Action next = std::exchange(pending_, Action::None);
    Document d = document(true);
    d.file.clear();
    if (!writeFile(path, writeDocument(d))) {
        message_ = "Couldn't save " + path;
        return;
    }
    std::error_code ec;
    const fs::path absolute = fs::absolute(toPath(path), ec);
    path_ = ec ? path : fromPath(absolute);
    markSaved();
    perform(next);
}

void App::showFileDialog(bool saving) {
    if (std::exchange(dialogOpen_, true)) return;
    typedPath_ = saving && !path_.empty() ? withExtension(path_, settings_.space) : path_;
    const char* location = typedPath_.empty() ? nullptr : typedPath_.c_str();
    static char savingTag;
    if (saving)
        SDL_ShowSaveFileDialog(onDialog, &savingTag, window_, settings_.space ? kSaveSpaceFilters : kSaveFilters,
                               int(std::size(kSaveFilters)), location);
    else
        SDL_ShowOpenFileDialog(onDialog, nullptr, window_, kOpenFilters, int(std::size(kOpenFilters)),
                               location, false);
}

void App::handleFileDialogs() {
    std::vector<DialogAnswer> answers;
    {
        std::lock_guard lock(dialogMutex);
        answers.swap(dialogAnswers);
    }
    for (const DialogAnswer& a : answers) {
        dialogOpen_ = false;
        if (!a.path) {
            pathPrompt_ = a.saving ? PathPrompt::Save : PathPrompt::Open;
        } else if (a.path->empty()) {
            pending_ = Action::None; // canceled
        } else if (!a.saving) {
            requestOpen(*a.path);
        } else {
            const std::string path = withExtension(*a.path, settings_.space);
            std::error_code ec;
            if (path != *a.path && fs::exists(toPath(path), ec)) {
                // The dialog only asked about replacing the name without the extension.
                pathPrompt_ = PathPrompt::Save;
                typedPath_ = path;
            } else {
                saveTo(path);
            }
        }
    }
}

// ---------------------------------------------------------------- every frame

bool App::fileWindowOpen() const {
    return pending_ != Action::None || !message_.empty() || dialogOpen_ ||
           pathPrompt_ != PathPrompt::None;
}

void App::updateFiles() {
    handleFileDialogs();

    if (!fileWindowOpen()) {
        if (ImGui::IsKeyChordPressed(ImGuiMod_Ctrl | ImGuiKey_N)) request(Action::New);
        if (ImGui::IsKeyChordPressed(ImGuiMod_Ctrl | ImGuiKey_O)) showFileDialog(false);
        if (ImGui::IsKeyChordPressed(ImGuiMod_Ctrl | ImGuiKey_S)) save(false);
        if (ImGui::IsKeyChordPressed(ImGuiMod_Ctrl | ImGuiMod_Shift | ImGuiKey_S)) save(true);
    }

    const std::string name = path_.empty() ? "Untitled" : fromPath(toPath(path_).filename());
    std::string title = name + (isModified() ? "*" : "") + " - desmic";
    if (title != title_) {
        title_ = std::move(title);
        SDL_SetWindowTitle(window_, title_.c_str());
    }

    // Not while a color is being dragged.
    if (!ImGui::IsAnyMouseDown() && !preferencesPath_.empty())
        if (std::string now = writePreferences(preferences_); now != writtenPreferences_)
            writeFile(preferencesPath_, writtenPreferences_ = std::move(now));

    if (!session_) return;
    // Save once nothing has changed for a moment.
    std::string content = writeDocument(document(true));
    if (content != seenSession_) {
        seenSession_ = std::move(content);
        seenAt_ = ImGui::GetTime();
    } else if (seenSession_ != writtenSession_ && ImGui::GetTime() - seenAt_ > 0.8) {
        writeSession();
    }
}

void App::writeSession() {
    seenSession_ = writtenSession_ = writeDocument(document(true));
    if (!writeFile(sessionPath(), writtenSession_))
        SDL_Log("Couldn't save the session to %s", sessionPath().c_str());
}

void App::drawFileMenu() {
    if (ImGui::Button("File")) ImGui::OpenPopup("file");
    ImGui::SameLine();
    drawUndoButton(false);
    ImGui::SameLine();
    drawUndoButton(true);
    ImGui::SameLine();
    drawFunctionMenu();
    ImGui::SameLine();
    ImGui::AlignTextToFramePadding();
    ImGui::TextDisabled("%s", title_.substr(0, title_.rfind(" - ")).c_str());
    if (!path_.empty()) ImGui::SetItemTooltip("%s", path_.c_str());
    if (!beginMenu("file")) return;
    if (ImGui::MenuItem("New", "Ctrl+N")) request(Action::New);
    if (ImGui::MenuItem("Open...", "Ctrl+O")) showFileDialog(false);
    ImGui::Separator();
    if (ImGui::MenuItem("Save", "Ctrl+S")) save(false);
    if (ImGui::MenuItem("Save as...", "Ctrl+Shift+S")) save(true);
    ImGui::EndPopup();
}

void App::drawFileWindows() {
    auto begin = [](const char* name, bool wanted) {
        if (wanted && !ImGui::IsPopupOpen(name)) ImGui::OpenPopup(name);
        ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Appearing,
                                {0.5f, 0.5f});
        if (!ImGui::BeginPopupModal(name, nullptr,
                                    ImGuiWindowFlags_AlwaysAutoResize |
                                        ImGuiWindowFlags_NoSavedSettings))
            return false;
        if (wanted) return true;
        ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
        return false;
    };
    const bool escape = ImGui::IsKeyPressed(ImGuiKey_Escape);
    const ImVec2 buttonSize{110, 0};

    if (begin("Couldn't finish", !message_.empty())) {
        ImGui::TextUnformatted(message_.c_str());
        if (ImGui::Button("OK", buttonSize) || escape) message_.clear();
        ImGui::EndPopup();
        return;
    }

    if (begin("File name", pathPrompt_ != PathPrompt::None)) {
        const bool saving = pathPrompt_ == PathPrompt::Save;
        ImGui::TextUnformatted(saving ? "Save the graph as:" : "Open the file:");
        if (ImGui::IsWindowAppearing()) ImGui::SetKeyboardFocusHere();
        ImGui::SetNextItemWidth(460);
        bool accept = ImGui::InputText("##path", &typedPath_, ImGuiInputTextFlags_EnterReturnsTrue);
        std::string path = typedPath_;
        if (path.starts_with("~/"))
            if (const char* home = SDL_GetUserFolder(SDL_FOLDER_HOME)) path = home + path.substr(2);
        if (saving && !path.empty()) path = withExtension(path, settings_.space);
        std::error_code ec;
        const bool replaces = saving && !path.empty() && fs::exists(toPath(path), ec);
        if (replaces) ImGui::Text("%s will be replaced.", fromPath(toPath(path).filename()).c_str());
        accept |= ImGui::Button(replaces ? "Replace" : saving ? "Save" : "Open", buttonSize);
        ImGui::SameLine();
        const bool cancel = ImGui::Button("Cancel", buttonSize) || escape;
        if (cancel) {
            pathPrompt_ = PathPrompt::None;
            pending_ = Action::None;
        } else if (accept && !path.empty()) {
            pathPrompt_ = PathPrompt::None;
            if (saving) saveTo(path);
            else requestOpen(path);
        }
        ImGui::EndPopup();
        return;
    }

    if (begin("Unsaved changes", pending_ != Action::None && !dialogOpen_)) {
        ImGui::Text("Save the changes to %s first?",
                    path_.empty() ? "this graph" : fromPath(toPath(path_).filename()).c_str());
        if (ImGui::Button("Save", buttonSize)) save(false);
        ImGui::SameLine();
        if (ImGui::Button("Don't save", buttonSize)) perform(std::exchange(pending_, Action::None));
        ImGui::SameLine();
        if (ImGui::Button("Cancel", buttonSize) || escape) pending_ = Action::None;
        ImGui::EndPopup();
    }
}

} // namespace desmic
