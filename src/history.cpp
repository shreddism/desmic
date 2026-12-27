#include "history.h"

#include <algorithm>
#include <utility>

namespace desmic {
namespace {

constexpr std::size_t kMaxSteps = 200;

bool sameRows(const History::State& a, const History::State& b) {
    return std::equal(a.begin(), a.end(), b.begin(), b.end(),
                      [](const auto& x, const auto& y) { return x.id == y.id; });
}

bool same(const History::State& a, const History::State& b) {
    return std::equal(a.begin(), a.end(), b.begin(), b.end(), [](const auto& x, const auto& y) {
        const Slider &s = x.data.slider, &t = y.data.slider;
        // Bounds that weren't chosen just follow the value.
        const bool sliders = s.custom == t.custom &&
                             (!s.custom || (s.min == t.min && s.max == t.max && s.step == t.step));
        return x.id == y.id && x.data.input == y.data.input && x.data.style == y.data.style &&
               x.data.moreStyles == y.data.moreStyles && x.data.visible == y.data.visible && sliders;
    });
}

} // namespace

void History::reset(State now) {
    states_.clear();
    states_.push_back(std::move(now));
    at_ = 0;
    gesture_ = 0;
}

bool History::record(State now, std::uint64_t gesture) {
    if (same(now, states_[at_])) return false;
    states_.resize(at_ + 1);
    const bool sameList = sameRows(now, states_[at_]);
    if (sameList && at_ > 0 && gesture == gesture_) {
        states_[at_] = std::move(now);
        // Back where it started: not a step after all.
        if (same(states_[at_], states_[at_ - 1])) {
            states_.pop_back();
            --at_;
            gesture_ = 0;
        }
        return true;
    }
    states_.push_back(std::move(now));
    if (states_.size() > kMaxSteps + 1) states_.erase(states_.begin());
    at_ = states_.size() - 1;
    gesture_ = sameList ? gesture : 0;
    return true;
}

void History::amend(int id, const std::string& before, const std::string& after) {
    for (State& state : states_)
        for (Entry& e : state)
            if (e.id == id && e.data.input.text == before) e.data.input.text = after;
}

const History::State& History::undo() {
    gesture_ = 0;
    return states_[--at_];
}

const History::State& History::redo() {
    gesture_ = 0;
    return states_[++at_];
}

} // namespace desmic
