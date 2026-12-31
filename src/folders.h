// Folders in the expression list. A folder is a row with the title, and the rows right below it with
// `inFolder` are what's in it. Works with any kind of row based on RowData.
#pragma once
#include <algorithm>
#include <cstddef>
#include <vector>

namespace desmic {

// Index of the folder that a row is in, or -1.
template <class Row> int folderOf(const std::vector<Row>& rows, std::size_t i) {
    if (!rows[i].inFolder) return -1;
    int k = int(i);
    while (k >= 0 && !rows[std::size_t(k)].input.isFolder) --k;
    return k;
}

// One past the last row that belongs to this one: what's in it, if it's a folder.
template <class Row> std::size_t endOf(const std::vector<Row>& rows, std::size_t i) {
    std::size_t end = i + 1;
    if (rows[i].input.isFolder)
        while (end < rows.size() && rows[end].inFolder) ++end;
    return end;
}

// A row can't be in a folder without one above it, and folders can't be in others.
template <class Row> void tidyFolders(std::vector<Row>& rows) {
    bool below = false; // a folder
    for (Row& r : rows) {
        if (r.input.isFolder) r.inFolder = false;
        r.inFolder &= below;
        below = r.input.isFolder || r.inFolder;
    }
}

// Moves a row, with everything in it, to where another one is, and into the same folder. Onto a
// folder, it goes inside, at the top. From `end` on is below everything, outside of folders.
template <class Row>
void moveRow(std::vector<Row>& rows, std::size_t from, std::size_t to, std::size_t end) {
    const std::size_t past = endOf(rows, from);
    if ((to >= from && to < past) || from >= end) return;
    const bool isFolder = rows[from].input.isFolder;
    std::size_t at; // in front of this one
    bool inFolder = false;
    if (to >= end) {
        at = end;
    } else if (isFolder) {
        const int folder = folderOf(rows, to);
        const std::size_t other = folder < 0 ? to : std::size_t(folder);
        at = to > from ? endOf(rows, other) : other;
    } else if (rows[to].input.isFolder) {
        at = to + 1;
        inFolder = true;
    } else {
        at = to > from ? to + 1 : to;
        inFolder = rows[to].inFolder;
    }
    if (!isFolder) rows[from].inFolder = inFolder;
    const auto begin = rows.begin();
    const auto a = begin + std::ptrdiff_t(from), b = begin + std::ptrdiff_t(past),
               c = begin + std::ptrdiff_t(at);
    if (at > from) std::rotate(a, b, c);
    else std::rotate(c, a, b);
    tidyFolders(rows);
}

} // namespace desmic
