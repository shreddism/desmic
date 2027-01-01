#include "document.h"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <utility>

#include "folders.h"
#include "plot.h"

namespace desmic {
namespace {

// The format is one setting per line: a name, a space, and the value. Lines after a
// "row" describe that row. Only values that differ from the defaults are written.
constexpr int kVersion = 1;
constexpr double kPlaySeconds = 4; // time to go from one end of a slider to the other
constexpr const char* kLineStyles[] = {"solid", "dashed", "dotted"};
constexpr const char* kPointStyles[] = {"filled", "open", "cross"};
constexpr const char* kPointDrags[] = {"both", "x", "y", "none"};
constexpr const char* kSliderKeys[] = {"slider-min", "slider-max", "slider-step"};
constexpr const char* kPlaybackNames[] = {"back-and-forth", "repeat", "once", "endless"};
constexpr const char* kBarHeights[] = {"count", "relative", "density"};
constexpr const char *kBoundKeys[] = {"from", "to"}, *kBound2Keys[] = {"from-2", "to-2"};

std::string escape(const std::string& s) {
    std::string out;
    for (char c : s) {
        if (c == '\\') out += "\\\\";
        else if (c == '\n') out += "\\n";
        else if (c == '\r') out += "\\r";
        else out += c;
    }
    return out;
}
std::string unescape(std::string_view s) {
    std::string out;
    for (std::size_t i = 0; i < s.size(); ++i) {
        if (s[i] != '\\' || i + 1 == s.size()) {
            out += s[i];
            continue;
        }
        const char c = s[++i];
        out += c == 'n' ? '\n' : c == 'r' ? '\r' : c;
    }
    return out;
}

template <class T> std::string number(T v) {
    char buffer[64]; // shortest text that reads back as exactly v
    return {buffer, std::to_chars(buffer, buffer + sizeof buffer, v).ptr};
}

// Reads up to `count` finite numbers. Returns whether they were all there.
template <class T> bool readNumbers(std::string_view s, T* out, int count) {
    const char *at = s.data(), *end = at + s.size();
    std::vector<T> values(static_cast<std::size_t>(count));
    for (T& v : values) {
        while (at < end && *at == ' ') ++at;
        const auto [next, ec] = std::from_chars(at, end, v);
        if (ec != std::errc{} || !std::isfinite(double(v))) return false;
        at = next;
    }
    std::copy(values.begin(), values.end(), out);
    return true;
}
void readClamped(std::string_view s, float& out, float low, float high) {
    if (readNumbers(s, &out, 1)) out = std::clamp(out, low, high);
}
template <class E, std::size_t N>
void readName(std::string_view s, E& out, const char* const (&names)[N]) {
    for (std::size_t i = 0; i < N; ++i)
        if (s == names[i]) out = E(i);
}

void readColor(std::string_view s, Color& out) {
    if (readNumbers(s, out.data(), 3))
        for (float& c : out) c = std::clamp(c, 0.f, 1.f);
}
std::string color(const Color& c) {
    return number(c[0]) + " " + number(c[1]) + " " + number(c[2]);
}

void readStyle(Style& s, std::string_view key, std::string_view value) {
    if (key == "swatch") {
        float i;
        if (readNumbers(value, &i, 1)) s.swatch = int(std::clamp(i, 0.f, 5.f));
    } else if (key == "color") {
        readColor(value, s.color);
        s.swatch = -1;
        // Before there were themes, these stood for themselves.
        for (std::size_t i = 0; i < kLightTheme.colors.size(); ++i)
            if (s.color == kLightTheme.colors[i]) s.swatch = int(i), s.color = {};
    } else if (key == "color-name") {
        s.colorName = unescape(value);
    } else if (key == "opacity") {
        readClamped(value, s.opacity, 0.1f, 1);
    } else if (key == "width") {
        readClamped(value, s.lineWidth, 1, 12);
    } else if (key == "line") {
        readName(value, s.line, kLineStyles);
    } else if (key == "fill") {
        readClamped(value, s.fillOpacity, 0, 1);
    } else if (key == "size") {
        readClamped(value, s.pointSize, 4, 30);
    } else if (key == "point") {
        readName(value, s.point, kPointStyles);
    } else if (key == "label") {
        s.label = true;
        s.labelText = unescape(value);
    } else if (key == "connect") {
        s.connect = true;
    } else if (key == "drag") {
        readName(value, s.drag, kPointDrags);
    }
}

void readRowSetting(RowData& row, std::string_view key, std::string_view value) {
    auto& columns = row.input.columns;
    if (key == "column") {
        columns.push_back({unescape(value)});
        if (columns.size() > 2) row.moreStyles.emplace_back();
        return;
    }
    if (key == "cell") {
        if (!columns.empty()) columns.back().cells.push_back(unescape(value));
        return;
    }
    readStyle(columns.size() > 2 ? row.moreStyles.back() : row.style, key, value);
    if (key == "hidden") row.visible = false;
    if (key == "folder") row.input.isFolder = true;
    if (key == "in-folder") row.inFolder = true;
    if (key == "collapsed") row.collapsed = true;
    if (key == "on-click") row.onClick = unescape(value);
    if (key == "interval" && readNumbers(value, &row.interval, 1))
        row.interval = std::clamp(row.interval, 0.0, kLongestInterval);
    if (key == "bins-left") row.input.binsLeft = true;
    if (key == "bars") readName(value, row.input.barHeight, kBarHeights);
    for (int i = 0; i < 3; ++i) {
        if (key != kSliderKeys[i]) continue;
        row.slider.text[i] = unescape(value);
        row.slider.custom = true;
    }
    if (key == "slider-playback") readName(value, row.slider.playback, kPlaybackNames);
    if (key == "slider-speed") readClamped(value, row.slider.speed, kMinPlaySpeed, kMaxPlaySpeed);
    for (int i = 0; i < 2; ++i)
        if (key == kBoundKeys[i]) row.input.bounds[i] = unescape(value);
    for (int i = 0; i < 2; ++i)
        if (key == kBound2Keys[i]) row.input.bounds2[std::size_t(i)] = unescape(value);
    if (key == "extended") row.input.extended = true;
}

void readAxis(GraphSettings::Axis& axis, std::string_view key, std::string_view value) {
    if (key == "hide") axis.show = false;
    if (key == "log") axis.isLog = true;
    if (key == "label") axis.label = unescape(value);
    if (key == "step") axis.step = unescape(value);
}

class Writer {
public:
    void put(const char* indent, std::string_view key, const std::string& value = {}) {
        text.append(indent).append(key);
        if (!value.empty()) text.append(" ").append(value);
        text += '\n';
    }
    void style(const char* indent, const Style& s) {
        const Style normal;
        if (s.swatch >= 0) put(indent, "swatch", number(s.swatch));
        else put(indent, "color", color(s.color));
        if (!s.colorName.empty()) put(indent, "color-name", escape(s.colorName));
        if (s.opacity != normal.opacity) put(indent, "opacity", number(s.opacity));
        if (s.lineWidth != normal.lineWidth) put(indent, "width", number(s.lineWidth));
        if (s.line != normal.line) put(indent, "line", kLineStyles[int(s.line)]);
        if (s.fillOpacity != normal.fillOpacity) put(indent, "fill", number(s.fillOpacity));
        if (s.pointSize != normal.pointSize) put(indent, "size", number(s.pointSize));
        if (s.point != normal.point) put(indent, "point", kPointStyles[int(s.point)]);
        if (s.label) put(indent, "label", escape(s.labelText));
        if (s.connect) put(indent, "connect");
        if (s.drag != normal.drag) put(indent, "drag", kPointDrags[int(s.drag)]);
    }
    void axis(const std::string& name, const GraphSettings::Axis& a) {
        if (!a.show) put("", name + "-hide");
        if (a.isLog) put("", name + "-log");
        if (!a.label.empty()) put("", name + "-label", escape(a.label));
        if (!a.step.empty()) put("", name + "-step", escape(a.step));
    }
    std::string text;
};

// Calls f(key, value) for each line, until it returns false.
template <class F> void eachSetting(std::string_view text, F f) {
    while (!text.empty()) {
        const std::size_t end = std::min(text.find('\n'), text.size());
        std::string_view line = text.substr(0, end);
        text.remove_prefix(std::min(end + 1, text.size()));
        if (line.ends_with('\r')) line.remove_suffix(1);
        while (line.starts_with(' ')) line.remove_prefix(1);
        const std::size_t space = std::min(line.find(' '), line.size());
        if (!f(line.substr(0, space), line.substr(std::min(space + 1, line.size())))) return;
    }
}

} // namespace

const char* Slider::applyText() {
    const auto low = parseConstant(text[0]), high = parseConstant(text[1]);
    const bool automatic = text[2].find_first_not_of(' ') == std::string::npos;
    const auto size = automatic ? std::optional(0.0) : parseConstant(text[2]);
    if (!low || !high || !size) return "Enter numbers";
    if (*low >= *high) return "Min must be less than max";
    if (*size < 0) return "Step can't be negative";
    min = *low;
    max = *high;
    step = *size;
    custom = true;
    return nullptr;
}

void Slider::play(double value, bool atEnd) {
    playing = true;
    if (playback == Playback::Endless) position = std::max(value, min);
    else position = playback == Playback::Once && atEnd ? min : std::clamp(value, min, max);
}

void Slider::advance(double seconds) {
    if (playback != Playback::BackAndForth) direction = 1;
    position += direction * (max - min) / kPlaySeconds * speed * seconds;
    if (position >= max) {
        if (playback == Playback::BackAndForth) direction = -1;
        if (playback == Playback::Repeat) position = min + std::fmod(position - max, max - min);
        if (playback == Playback::Once) playing = false;
    }
    if (position <= min) direction = 1;
    position = passesMax() ? std::max(position, min) : std::clamp(position, min, max);
}

std::string writeDocument(const Document& d) {
    Writer w;
    w.put("", "desmic", std::to_string(kVersion));
    if (!d.file.empty()) {
        w.put("", "file", escape(d.file));
        if (d.isFileView) w.put("", "file-view");
    }
    if (d.view)
        w.put("", "view", number(d.view->cx) + " " + number(d.view->cy) + " " +
                              number(d.view->unitsX) + " " + number(d.view->unitsY));
    if (d.spaceView) {
        const View& v = d.spaceView->view;
        std::string all;
        for (const double value : {v.cx, v.cy, v.cz, v.unitsX, v.unitsY, v.unitsZ, d.spaceView->turn,
                                   d.spaceView->tilt})
            all += (all.empty() ? "" : " ") + number(value);
        w.put("", "view-3d", all);
    }
    if (d.settings.space) w.put("", "3d");
    if (!d.settings.showBox) w.put("", "hide-box");
    if (d.settings.perspective != kUsualPerspective)
        w.put("", "perspective", std::to_string(d.settings.perspective));
    if (!d.settings.showGrid) w.put("", "hide-grid");
    if (!d.settings.showMinorGrid) w.put("", "hide-minor-grid");
    if (d.settings.polarGrid) w.put("", "polar-grid");
    if (!d.settings.showNumbers) w.put("", "hide-numbers");
    if (d.settings.degrees) w.put("", "degrees");
    if (d.settings.complex) w.put("", "complex");
    if (d.settings.seed != 0) w.put("", "seed", std::to_string(d.settings.seed));
    w.axis("x", d.settings.x);
    w.axis("y", d.settings.y);
    w.axis("z", d.settings.z);

    for (const RowData& r : d.rows) {
        w.put("", "row", escape(r.input.text));
        w.style("  ", r.style);
        if (!r.visible) w.put("  ", "hidden");
        if (r.input.isFolder) w.put("  ", "folder");
        if (r.inFolder) w.put("  ", "in-folder");
        if (r.collapsed) w.put("  ", "collapsed");
        if (!r.onClick.empty()) w.put("  ", "on-click", escape(r.onClick));
        if (r.interval > 0) w.put("  ", "interval", number(r.interval));
        if (r.input.binsLeft) w.put("  ", "bins-left");
        if (r.input.barHeight != BarHeight::Count)
            w.put("  ", "bars", kBarHeights[int(r.input.barHeight)]);
        for (int i = 0; i < 3; ++i)
            if (r.slider.custom) w.put("  ", kSliderKeys[i], escape(r.slider.text[i]));
        if (r.slider.playback != Slider{}.playback)
            w.put("  ", "slider-playback", kPlaybackNames[int(r.slider.playback)]);
        if (r.slider.speed != Slider{}.speed) w.put("  ", "slider-speed", number(r.slider.speed));
        for (int i = 0; i < 2; ++i)
            if (!r.input.bounds[i].empty()) w.put("  ", kBoundKeys[i], escape(r.input.bounds[i]));
        for (int i = 0; i < 2; ++i)
            if (!r.input.bounds2[std::size_t(i)].empty()) w.put("  ", kBound2Keys[i], escape(r.input.bounds2[i]));
        if (r.input.extended) w.put("  ", "extended");
        for (std::size_t i = 0; i < r.input.columns.size(); ++i) {
            w.put("  ", "column", escape(r.input.columns[i].header));
            if (i >= 2) w.style("    ", r.columnStyle(int(i)));
            for (const std::string& cell : r.input.columns[i].cells)
                w.put("    ", "cell", escape(cell));
        }
    }
    return w.text;
}

std::optional<Document> readDocument(std::string_view text, std::string& error) {
    Document d;
    bool first = true, valid = false, newer = false;
    eachSetting(text, [&](std::string_view key, std::string_view value) {
        if (std::exchange(first, false)) {
            double version = 0;
            valid = key == "desmic" && readNumbers(value, &version, 1);
            newer = version > kVersion;
            return valid && !newer;
        }
        if (key == "row") {
            d.rows.emplace_back().input.text = unescape(value);
        } else if (!d.rows.empty()) {
            readRowSetting(d.rows.back(), key, value);
        } else if (key == "file") {
            d.file = unescape(value);
        } else if (key == "file-view") {
            d.isFileView = true;
        } else if (key == "view") {
            double v[4];
            if (readNumbers(value, v, 4) && v[2] > 0 && v[3] > 0)
                d.view = Document::View{v[0], v[1], v[2], v[3]};
        } else if (key == "view-3d") {
            double v[8];
            if (!readNumbers(value, v, 8) || !(v[3] > 0 && v[4] > 0 && v[5] > 0)) return true;
            SpaceView& s = d.spaceView.emplace();
            s.view.cx = v[0], s.view.cy = v[1], s.view.cz = v[2];
            s.view.unitsX = v[3], s.view.unitsY = v[4], s.view.unitsZ = v[5];
            s.turn = std::remainder(v[6], 360), s.tilt = std::clamp(v[7], -90.0, 90.0);
        } else if (key == "3d") {
            d.settings.space = true;
        } else if (key == "hide-box") {
            d.settings.showBox = false;
        } else if (key == "perspective") {
            double percent = 0;
            if (readNumbers(value, &percent, 1))
                d.settings.perspective = int(std::lround(std::clamp(percent, 0.0, 100.0)));
        } else if (key == "no-perspective") { // from when it was on or off
            d.settings.perspective = 0;
        } else if (key == "hide-grid") {
            d.settings.showGrid = false;
        } else if (key == "hide-minor-grid") {
            d.settings.showMinorGrid = false;
        } else if (key == "polar-grid") {
            d.settings.polarGrid = true;
        } else if (key == "hide-numbers") {
            d.settings.showNumbers = false;
        } else if (key == "degrees") {
            d.settings.degrees = true;
        } else if (key == "complex") {
            d.settings.complex = true;
        } else if (key == "seed") {
            readNumbers(value, &d.settings.seed, 1);
        } else if (key.starts_with("x-")) {
            readAxis(d.settings.x, key.substr(2), value);
        } else if (key.starts_with("y-")) {
            readAxis(d.settings.y, key.substr(2), value);
        } else if (key.starts_with("z-")) {
            readAxis(d.settings.z, key.substr(2), value);
        }
        return true;
    });
    if (!valid || newer) {
        error = newer ? "This file was made by a newer version of desmic."
                      : "This isn't a desmic file.";
        return std::nullopt;
    }
    tidyFolders(d.rows);
    for (RowData& r : d.rows) {
        if (!r.slider.custom || !r.slider.applyText()) continue;
        Slider normal;
        normal.playback = r.slider.playback;
        normal.speed = r.slider.speed;
        r.slider = normal;
    }
    return d;
}

// ---------------------------------------------------------------- preferences

std::string writePreferences(const Preferences& p) {
    Writer w;
    w.put("", "background", color(p.theme.background));
    w.put("", "grid", color(p.theme.grid));
    w.put("", "text", color(p.theme.text));
    for (std::size_t i = 0; i < p.theme.colors.size(); ++i)
        w.put("", "color-" + std::to_string(i + 1), color(p.theme.colors[i]));
    if (p.plainInput) w.put("", "plain-input");
    if (p.expressionSize != Preferences{}.expressionSize)
        w.put("", "expression-size", number(p.expressionSize));
    if (!p.simplify) w.put("", "no-simplification");
    if (!p.rememberPlots) w.put("", "no-remembered-plots");
    if (p.numbersOnBox) w.put("", "numbers-on-box");
    if (p.space) w.put("", "3d");
    if (p.plotDetail != Preferences{}.plotDetail) w.put("", "plot-detail", number(p.plotDetail));
    return w.text;
}

Preferences readPreferences(std::string_view text) {
    Preferences p;
    eachSetting(text, [&](std::string_view key, std::string_view value) {
        if (key == "background") readColor(value, p.theme.background);
        if (key == "grid") readColor(value, p.theme.grid);
        if (key == "text") readColor(value, p.theme.text);
        for (std::size_t i = 0; i < p.theme.colors.size(); ++i)
            if (key == "color-" + std::to_string(i + 1)) readColor(value, p.theme.colors[i]);
        if (key == "plain-input") p.plainInput = true;
        if (key == "expression-size")
            readClamped(value, p.expressionSize, kMinExpressionSize, kMaxExpressionSize);
        if (key == "no-simplification") p.simplify = false;
        if (key == "no-remembered-plots") p.rememberPlots = false;
        if (key == "numbers-on-box") p.numbersOnBox = true;
        if (key == "3d") p.space = true;
        if (int detail; key == "plot-detail" && readNumbers(value, &detail, 1))
            p.plotDetail = std::clamp(detail, 1, kMaxDetail);
        return true;
    });
    return p;
}

} // namespace desmic
