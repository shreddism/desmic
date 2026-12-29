// Undo and redo for the expression list.
#pragma once
#include <cstdint>
#include <string>
#include <vector>

#include "document.h"

namespace desmic {

class History {
public:
    struct Entry {
        int id; // stays with a row when it moves
        RowData data;
    };
    using State = std::vector<Entry>;

    void reset(State now);
    // Adds a step if anything changed. Changes with the same `gesture` become a single
    // step, such as everything that happens during one drag, except that
    // adding or removing rows is separate. Returns whether there was a change.
    bool record(State now, std::uint64_t gesture);
    // Applies a change of text that isn't a step of its own, so that undoing something
    // else leaves it alone.
    void amend(int id, const std::string& before, const std::string& after);

    bool canUndo() const { return at_ > 0; }
    bool canRedo() const { return at_ + 1 < states_.size(); }
    // The state to go to. Only valid if there is one.
    const State& undo();
    const State& redo();

private:
    std::vector<State> states_{State{}};
    std::size_t at_ = 0; // the present
    std::uint64_t gesture_ = 0; // of the last step; 0 if nothing may be added to it
};

} // namespace desmic
