// What can be typed, for the menu that lists it.
#pragma once
#include <span>

namespace desmic {

struct CatalogEntry {
    const char* category;
    const char* name;
    const char* typed;   // what choosing it types. The caret ends up after it.
    const char* example; // complete lines, where f is a function, L and M lists, A and B points
    const char* description;
};

// Entries of a category are next to each other.
std::span<const CatalogEntry> catalog();

} // namespace desmic
