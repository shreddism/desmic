#include "document.h"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <utility>

namespace desmic {
namespace {

// The format is one setting per line: a name, a space, and the value. Lines after a
// "row" describe that row. Only values that differ from the defaults are written.
constexpr int kVersion = 1;
constexpr const char* kLineStyles[] = {"solid", "dashed", "dotted"};
constexpr const char* kPointStyles[] = {"filled", "open", "cross"};
constexpr const char* kSliderKeys[] = {"slider-min", "slider-max", "slider-step"};
constexpr const char* kBoundKeys[] = {"from", "to"};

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
        if (ec != std::errc{} || !std::isfinite(v)) return false;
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

void readRowSetting(RowData& row, std::string_view key, std::string_view value) {
    Style& s = row.style;
    if (key == "hidden") {
        row.visible = false;
    } else if (key == "color") {
        if (readNumbers(value, s.color.data(), 3))
            for (float& c : s.color) c = std::clamp(c, 0.f, 1.f);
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
    }
    for (int i = 0; i < 3; ++i) {
        if (key != kSliderKeys[i]) continue;
        row.slider.text[i] = unescape(value);
        row.slider.custom = true;
    }
    for (int i = 0; i < 2; ++i)
        if (key == kBoundKeys[i]) row.input.bounds[i] = unescape(value);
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

std::string writeDocument(const Document& d) {
    std::string out = "desmic " + std::to_string(kVersion) + "\n";
    auto put = [&](const char* indent, std::string_view key, const std::string& value) {
        out.append(indent).append(key);
        if (!value.empty()) out.append(" ").append(value);
        out += '\n';
    };
    if (!d.file.empty()) put("", "file", escape(d.file));
    if (d.view)
        put("", "view", number(d.view->cx) + " " + number(d.view->cy) + " " +
                            number(d.view->unitsX) + " " + number(d.view->unitsY));
    if (!d.showGrid) put("", "hide-grid", "");
    if (!d.showMinorGrid) put("", "hide-minor-grid", "");
    if (!d.showNumbers) put("", "hide-numbers", "");

    const Style normal;
    for (const RowData& r : d.rows) {
        const Style& s = r.style;
        put("", "row", escape(r.input.text));
        put("  ", "color", number(s.color[0]) + " " + number(s.color[1]) + " " + number(s.color[2]));
        if (!r.visible) put("  ", "hidden", "");
        if (s.opacity != normal.opacity) put("  ", "opacity", number(s.opacity));
        if (s.lineWidth != normal.lineWidth) put("  ", "width", number(s.lineWidth));
        if (s.line != normal.line) put("  ", "line", kLineStyles[int(s.line)]);
        if (s.fillOpacity != normal.fillOpacity) put("  ", "fill", number(s.fillOpacity));
        if (s.pointSize != normal.pointSize) put("  ", "size", number(s.pointSize));
        if (s.point != normal.point) put("  ", "point", kPointStyles[int(s.point)]);
        if (s.label) put("  ", "label", escape(s.labelText));
        for (int i = 0; i < 3; ++i)
            if (r.slider.custom) put("  ", kSliderKeys[i], escape(r.slider.text[i]));
        for (int i = 0; i < 2; ++i)
            if (!r.input.bounds[i].empty()) put("  ", kBoundKeys[i], escape(r.input.bounds[i]));
    }
    return out;
}

std::optional<Document> readDocument(std::string_view text, std::string& error) {
    Document d;
    bool first = true;
    while (!text.empty()) {
        const std::size_t end = std::min(text.find('\n'), text.size());
        std::string_view line = text.substr(0, end);
        text.remove_prefix(std::min(end + 1, text.size()));
        if (line.ends_with('\r')) line.remove_suffix(1);
        while (line.starts_with(' ')) line.remove_prefix(1);
        const std::size_t space = std::min(line.find(' '), line.size());
        const std::string_view key = line.substr(0, space);
        const std::string_view value = line.substr(std::min(space + 1, line.size()));

        if (std::exchange(first, false)) {
            double version = 0;
            if (key != "desmic" || !readNumbers(value, &version, 1)) break;
            if (version > kVersion) {
                error = "This file was made by a newer version of desmic.";
                return std::nullopt;
            }
        } else if (key == "row") {
            d.rows.emplace_back().input.text = unescape(value);
        } else if (!d.rows.empty()) {
            readRowSetting(d.rows.back(), key, value);
        } else if (key == "file") {
            d.file = unescape(value);
        } else if (key == "view") {
            double v[4];
            if (readNumbers(value, v, 4) && v[2] > 0 && v[3] > 0)
                d.view = Document::View{v[0], v[1], v[2], v[3]};
        } else if (key == "hide-grid") {
            d.showGrid = false;
        } else if (key == "hide-minor-grid") {
            d.showMinorGrid = false;
        } else if (key == "hide-numbers") {
            d.showNumbers = false;
        }
        if (text.empty()) {
            for (RowData& r : d.rows)
                if (r.slider.custom && r.slider.applyText()) r.slider = {};
            return d;
        }
    }
    error = "This isn't a desmic file.";
    return std::nullopt;
}

} // namespace desmic
