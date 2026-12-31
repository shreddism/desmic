#include "history.h"

#include <algorithm>
#include <cmath>
#include <iterator>
#include <utility>

namespace desmic {
namespace {

constexpr std::size_t kMaxSteps = 200;

using Rows = std::vector<History::Entry>;

bool sameIds(const Rows& a, const Rows& b) {
    return std::equal(a.begin(), a.end(), b.begin(), b.end(),
                      [](const auto& x, const auto& y) { return x.id == y.id; });
}

bool sameViews(const History::State& a, const History::State& b) {
    return sameView(a.view, b.view) && sameView(a.space, b.space);
}

} // namespace

// Moving away and back leaves rounding errors, much smaller than a pixel.
bool sameView(const View& a, const View& b) {
    auto same = [](double center, double units, double otherCenter, double otherUnits) {
        return std::fabs(units - otherUnits) <= 1e-9 * otherUnits &&
               std::fabs(center - otherCenter) <= 0.01 * otherUnits;
    };
    return a.logX == b.logX && a.logY == b.logY && same(a.cx, a.unitsX, b.cx, b.unitsX) &&
           same(a.cy, a.unitsY, b.cy, b.unitsY) && same(a.cz, a.unitsZ, b.cz, b.unitsZ);
}

bool sameView(const SpaceView& a, const SpaceView& b) {
    constexpr double kSmall = 0.01; // degrees
    return sameView(a.view, b.view) && std::fabs(std::remainder(a.turn - b.turn, 360)) <= kSmall &&
           std::fabs(a.tilt - b.tilt) <= kSmall;
}

bool sameRows(const Rows& a, const Rows& b) {
    return std::equal(a.begin(), a.end(), b.begin(), b.end(), [](const auto& x, const auto& y) {
        const Slider &s = x.data.slider, &t = y.data.slider;
        // Bounds that weren't chosen just follow the value.
        const bool sliders = s.custom == t.custom && s.playback == t.playback &&
                             s.speed == t.speed &&
                             (!s.custom || (s.min == t.min && s.max == t.max && s.step == t.step));
        return x.id == y.id && x.data.input == y.data.input && x.data.style == y.data.style &&
               x.data.moreStyles == y.data.moreStyles && x.data.visible == y.data.visible &&
               x.data.inFolder == y.data.inFolder && x.data.onClick == y.data.onClick &&
               x.data.interval == y.data.interval && sliders;
    });
}

void History::reset(State now) {
    ++revision_;
    states_.clear();
    states_.push_back(std::move(now));
    at_ = 0;
    gesture_ = 0;
}

bool History::record(State now, std::uint64_t gesture) {
    const bool moved = sameRows(now.rows, present().rows);
    if (moved && sameViews(now, present())) return false;
    ++revision_;
    const bool together = at_ > 0 && gesture == gesture_ && moved == moved_;
    const auto next = states_.begin() + std::ptrdiff_t(at_) + 1;
    if (moved) {
        // This replaces the moves that were undone. The changes of rows after them stay, and
        // happen in the new view.
        const auto change = std::find_if(next, states_.end(), [&](const State& s) {
            return !sameRows(s.rows, now.rows);
        });
        const State before{{}, std::prev(change)->view, std::prev(change)->space};
        for (auto s = change; s != states_.end() && sameViews(*s, before); ++s)
            s->view = now.view, s->space = now.space;
        states_.erase(next, change);
    } else {
        states_.erase(next, states_.end());
    }
    const Rows& rows = present().rows;
    const bool sameList = sameIds(now.rows, rows);
    // The first character in the blank line at the end adds a row, and the rest of what's
    // typed belongs to the same step.
    const bool startsLine =
        now.rows.size() == rows.size() + 1 && !now.rows.back().data.input.text.empty();
    if (together) {
        // Back where it started: not a step after all.
        const State& start = states_[at_ - 1];
        if (sameRows(now.rows, start.rows) && sameViews(now, start)) {
            states_.erase(states_.begin() + std::ptrdiff_t(at_));
            --at_;
            gesture_ = 0;
            return true;
        }
        if (sameList) {
            states_[at_] = std::move(now);
            return true;
        }
    }
    gesture_ = sameList || startsLine ? gesture : 0;
    moved_ = moved;
    ++at_;
    states_.insert(states_.begin() + std::ptrdiff_t(at_), std::move(now));
    if (states_.size() > kMaxSteps + 1) {
        states_.erase(states_.begin());
        --at_;
    }
    return true;
}

void History::amend(int id, const std::string& before, const std::string& after) {
    ++revision_;
    for (State& state : states_)
        for (Entry& e : state.rows)
            if (e.id == id && e.data.input.text == before) e.data.input.text = after;
}

void History::amendView(const View& after) {
    ++revision_;
    const View before = present().view;
    for (State& state : states_)
        if (sameView(state.view, before)) state.view = after;
}

void History::amendView(const SpaceView& after) {
    ++revision_;
    const SpaceView before = present().space;
    for (State& state : states_)
        if (sameView(state.space, before)) state.space = after;
}

const History::State* History::nearby(int steps) const {
    const std::ptrdiff_t i = std::ptrdiff_t(at_) + steps;
    return i >= 0 && i < std::ptrdiff_t(states_.size()) ? &states_[std::size_t(i)] : nullptr;
}

const History::State& History::undo() {
    ++revision_;
    gesture_ = 0;
    return states_[--at_];
}

const History::State& History::redo() {
    ++revision_;
    gesture_ = 0;
    return states_[++at_];
}

} // namespace desmic
