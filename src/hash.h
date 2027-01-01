// For finding again what was calculated from the same numbers and programs.
#pragma once
#include <bit>
#include <cstddef>
#include <cstdint>

#include "program.h"

namespace desmic {

class Hash {
public:
    void add(std::uint64_t v) {
        v = (v ^ value_) * 0x9e3779b97f4a7c15u;
        value_ = v ^ v >> 32;
    }
    // What's equal needs equal hashes: 0 and -0, and anything undefined.
    void add(double v) { add(std::bit_cast<std::uint64_t>(v == 0 ? 0.0 : v != v ? kNaN : v)); }
    void add(const Program& p) {
        add(std::uint64_t(p.result));
        for (const Program::Constant& c : p.constants) add(std::uint64_t(c.reg)), add(c.value);
        for (const Instr& i : p.code) {
            add(std::uint64_t(i.op) << 48 | std::uint64_t(i.a) << 32 | std::uint64_t(i.b) << 16 |
                i.c);
            add(i.imm);
        }
        for (const Program::Loop& l : p.loops) add(l.body);
    }
    std::size_t value() const { return std::size_t(value_); }

private:
    std::uint64_t value_ = 1;
};

} // namespace desmic
