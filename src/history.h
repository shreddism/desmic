// Undo and redo for the expression list and for moving around the graph.
#pragma once
#include <cstdint>
#include <string>
#include <vector>

#include "document.h"
#include "plot.h"

namespace desmic {

class History {
public:
    struct Entry {
        int id; // stays with a row when it moves
        RowData data;
    };
    struct State {
        std::vector<Entry> rows{};
        View view{}; // its size in pixels doesn't matter
        SpaceView space{}; // in 3D, which has a view of its own
    };

    void reset(State now);
    // Adds a step if anything changed. Changes with the same `gesture` become a single
    // step, such as everything that happens during one drag, except that adding or removing
    // rows is separate, and so is moving the view. Returns whether there was a change.
    // Changing rows discards what was undone. Moving the view keeps undone changes of rows,
    // because looking around shouldn't lose any work.
    bool record(State now, std::uint64_t gesture);
    // Applies a change of text that isn't a step of its own, so that undoing something
    // else leaves it alone.
    void amend(int id, const std::string& before, const std::string& after);
    // The same for the view, which is now at `after`.
    void amendView(const View& after);
    void amendView(const SpaceView& after);

    const State& present() const { return states_[at_]; }
    // A state that many steps ahead or, if negative, back. Null if there's none.
    const State* nearby(int steps) const;
    // Changes whenever anything here does.
    std::uint64_t revision() const { return revision_; }
    bool canUndo() const { return at_ > 0; }
    bool canRedo() const { return at_ + 1 < states_.size(); }
    // The state to go to. Only valid if there is one.
    const State& undo();
    const State& redo();

private:
    std::vector<State> states_{State{}};
    std::size_t at_ = 0; // the present
    std::uint64_t gesture_ = 0; // of the last step; 0 if nothing may be added to it
    bool moved_ = false; // the last step only moved the view
    std::uint64_t revision_ = 0;
};

// Whether they're the same to the user.
bool sameRows(const std::vector<History::Entry>& a, const std::vector<History::Entry>& b);
bool sameView(const View& a, const View& b);
bool sameView(const SpaceView& a, const SpaceView& b);

} // namespace desmic
