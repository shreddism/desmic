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

constexpr SDL_DialogFileFilter kFilters[] = {{"desmic graphs", "desmic"}, {"All files", "*"}};

std::string withExtension(const std::string& path) {
    return toPath(path).has_extension() ? path : path + ".desmic";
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
        if (!reset_) d.view = Document::View{view_.cx, view_.cy, view_.unitsX, view_.unitsY};
        if (settings_.space || !(space_ == SpaceView{})) d.spaceView = space_;
    }
    return d;
}

void App::load(const Document& d) {
    for (const Row& r : rows_) plotter_.remove(r.id);
    rows_.clear();
    for (const RowData& data : d.rows) {
        Row row;
        static_cast<RowData&>(row) = data;
        row.id = nextId_++;
        rows_.push_back(std::move(row));
    }
    nextColor_ = rows_.size();
    keepBlankLine();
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
    return writeDocument(document(false)) != savedContent_;
}

void App::startSession() {
    load({});
    markSaved();
    char* folder = SDL_GetPrefPath("", "desmic");
    if (!folder) {
        SDL_Log("The session can't be saved: %s", SDL_GetError());
        return;
    }
    sessionPath_ = std::string(folder) + "session.desmic";
    SDL_free(folder);
    session_ = true;

    const auto text = readFile(sessionPath_);
    if (!text) return;
    std::string error;
    const auto d = readDocument(*text, error);
    if (!d) {
        // Keep it, rather than let the new session overwrite it.
        std::error_code ec;
        fs::rename(toPath(sessionPath_), toPath(sessionPath_ + ".unreadable"), ec);
        return;
    }
    if (!d->file.empty()) {
        // Loading the file first gives the content to compare with for changes.
        const auto original = readFile(d->file);
        const auto saved = original ? readDocument(*original, error) : std::nullopt;
        if (saved) load(*saved);
        path_ = d->file;
        savedContent_ = saved ? writeDocument(document(false)) : "";
    }
    load(*d);
}

void App::startWithFile(const std::string& path) {
    load({});
    markSaved();
    openFile(path);
}

void App::startWithExpressions(const std::vector<std::string>& expressions) {
    load({});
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

void App::request(Action action, const std::string& path) {
    if (pending_ != Action::None) return; // already asking
    pendingPath_ = path;
    // Quitting a session keeps everything, so there's nothing to ask.
    const bool keepsChanges = action == Action::Quit && session_;
    if (keepsChanges || !isModified()) return perform(action);
    pending_ = action;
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
    case Action::OpenDialog: showFileDialog(false); break;
    case Action::OpenPath: openFile(pendingPath_); break;
    case Action::Quit:
        if (session_) writeSession();
        quit_ = true;
        break;
    }
}

void App::openFile(const std::string& path) {
    const auto text = readFile(path);
    std::string error = "The file can't be read.";
    const auto d = text ? readDocument(*text, error) : std::nullopt;
    if (!d) {
        message_ = "Couldn't open " + path + "\n" + error;
        return;
    }
    load(*d);
    std::error_code ec;
    const fs::path absolute = fs::absolute(toPath(path), ec);
    path_ = ec ? path : fromPath(absolute);
    markSaved();
}

void App::save(bool chooseName) {
    if (path_.empty() || chooseName) showFileDialog(true);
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
    const char* location = path_.empty() ? nullptr : path_.c_str();
    static char savingTag;
    if (saving)
        SDL_ShowSaveFileDialog(onDialog, &savingTag, window_, kFilters, int(std::size(kFilters)),
                               location);
    else
        SDL_ShowOpenFileDialog(onDialog, nullptr, window_, kFilters, int(std::size(kFilters)),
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
            typedPath_ = path_;
        } else if (a.path->empty()) {
            pending_ = Action::None; // canceled
        } else if (!a.saving) {
            openFile(*a.path);
        } else {
            const std::string path = withExtension(*a.path);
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
        if (ImGui::IsKeyChordPressed(ImGuiMod_Ctrl | ImGuiKey_O)) request(Action::OpenDialog);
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
    if (!writeFile(sessionPath_, writtenSession_))
        SDL_Log("Couldn't save the session to %s", sessionPath_.c_str());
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
    if (ImGui::MenuItem("Open...", "Ctrl+O")) request(Action::OpenDialog);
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
        if (saving && !path.empty()) path = withExtension(path);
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
            else openFile(path);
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
