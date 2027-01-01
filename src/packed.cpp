#include "packed.h"

#include <algorithm>
#include <bit>
#include <cmath>

#include "surface.h"

namespace desmic {
namespace {

// General compression can't do much with floats, but plots have a lot of structure:
// - Most segments start where the last one ended and go on in about the same direction, so
//   only the difference to a straight line is stored. How far along the curve they are
//   follows from the rest.
// - Fills are rectangles, and fans of triangles that share corners. Their coordinates
//   keep coming back, because they're from a grid.
// Each point has a byte with two codes of 3 bits, which tell how x and y are stored, and
// two bits for what it belongs to. Whatever the codes call for follows.

constexpr std::size_t kSpare = 16; // so that whole words can be read and written at the end

// Neighboring floats become neighboring integers, also across zero.
std::uint32_t ordered(float v) {
    const auto bits = std::bit_cast<std::uint32_t>(v);
    return bits >> 31 ? ~bits : bits | 0x80000000u;
}
float fromOrdered(std::uint32_t v) {
    return std::bit_cast<float>(v >> 31 ? v & 0x7fffffffu : ~v);
}
std::uint64_t ordered(double v) {
    const auto bits = std::bit_cast<std::uint64_t>(v);
    return bits >> 63 ? ~bits : bits | (std::uint64_t(1) << 63);
}
double fromOrdered(std::uint64_t v) {
    return std::bit_cast<double>(v >> 63 ? v & ~(std::uint64_t(1) << 63) : ~v);
}

// Small differences in either direction become small numbers.
template <class T>
T folded(T difference) {
    return T(difference << 1) ^ T(-(difference >> (sizeof(T) * 8 - 1)));
}
template <class T>
T unfolded(T v) {
    return T(v >> 1) ^ T(-(v & 1));
}

template <class T>
unsigned length(T v) {
    return unsigned(std::bit_width(v) + 7) / 8;
}

class Writer {
public:
    // Room for that many more bytes.
    void reserve(std::size_t n) { data_.resize(at_ + n + kSpare); }
    void byte(unsigned v) { data_[at_++] = std::uint8_t(v); }
    template <class T>
    void number(T v, unsigned bytes) {
        for (unsigned i = 0; i < sizeof(T); ++i) data_[at_ + i] = std::uint8_t(v >> (8 * i));
        at_ += bytes;
    }
    std::vector<std::uint8_t> take() {
        data_.resize(at_ + kSpare);
        data_.shrink_to_fit();
        return std::move(data_);
    }

private:
    std::vector<std::uint8_t> data_;
    std::size_t at_ = 0;
};

class Reader {
public:
    explicit Reader(const std::uint8_t* data) : at_(data) {}
    unsigned byte() { return *at_++; }
    template <class T>
    T number(unsigned bytes) {
        T v = 0;
        for (unsigned i = 0; i < sizeof(T); ++i) v |= T(at_[i]) << (8 * i);
        at_ += bytes;
        return bytes == sizeof(T) ? v : v & ((T(1) << (8 * bytes)) - 1);
    }

private:
    const std::uint8_t* at_;
};

// The codes 0 to 4 are the number of bytes for the difference to what's expected.
unsigned difference(float v, float expected, std::uint32_t& out) {
    out = folded(ordered(v) - ordered(expected));
    return length(out);
}
float addDifference(float expected, unsigned code, Reader& in) {
    return fromOrdered(ordered(expected) + unfolded(in.number<std::uint32_t>(code)));
}

void writePoint(Writer& out, unsigned kind, Vertex v, Vertex expected) {
    std::uint32_t x, y;
    const unsigned codeX = difference(v.x, expected.x, x), codeY = difference(v.y, expected.y, y);
    out.byte(kind << 6 | codeX << 3 | codeY);
    out.number(x, codeX);
    out.number(y, codeY);
}
Vertex readPoint(Reader& in, unsigned head, Vertex expected) {
    const float x = addDifference(expected.x, head >> 3 & 7, in);
    return {x, addDifference(expected.y, head & 7, in)};
}

bool same(float a, float b) {
    return std::bit_cast<std::uint32_t>(a) == std::bit_cast<std::uint32_t>(b);
}
bool same(Vertex a, Vertex b) { return same(a.x, b.x) && same(a.y, b.y); }

// The last four different values of a coordinate, latest first. The codes 0 to 3 stand for
// them, and 4 to 7 for 1 to 4 bytes with the difference to the latest.
class Recent {
public:
    unsigned find(float v, std::uint32_t& out) {
        const std::uint32_t value = ordered(v);
        for (unsigned i = 0; i < 4; ++i)
            if (values_[i] == value) return moveToFront(i), i;
        out = folded(value - values_[0]);
        add(value);
        return 3 + length(out);
    }
    float get(unsigned code, Reader& in) {
        if (code < 4) moveToFront(code);
        else add(values_[0] + unfolded(in.number<std::uint32_t>(code - 3)));
        return fromOrdered(values_[0]);
    }

private:
    void moveToFront(unsigned i) {
        const std::uint32_t value = values_[i];
        for (; i > 0; --i) values_[i] = values_[i - 1];
        values_[0] = value;
    }
    void add(std::uint32_t value) {
        values_[3] = value;
        moveToFront(3);
    }
    std::uint32_t values_[4] = {0x80000000u, 0x80000001u, 0x80000002u, 0x80000003u};
};

struct RecentPoint {
    Recent x, y;
    void write(Writer& out, unsigned kind, Vertex v) {
        std::uint32_t dx = 0, dy = 0;
        const unsigned codeX = x.find(v.x, dx), codeY = y.find(v.y, dy);
        out.byte(kind << 6 | codeX << 3 | codeY);
        out.number(dx, codeX < 4 ? 0 : codeX - 3);
        out.number(dy, codeY < 4 ? 0 : codeY - 3);
    }
    Vertex read(Reader& in, unsigned head) {
        const float first = x.get(head >> 3 & 7, in);
        return {first, y.get(head & 7, in)};
    }
};

// What a point of a fill starts, or continues.
enum Fill : unsigned { Triangle, Fan, Rectangle };

void writeSegments(Writer& out, const std::vector<Segment>& segments) {
    Vertex before{0, 0}, last{0, 0}; // the two points that came before
    for (const Segment& s : segments) {
        const Vertex a{s.ax, s.ay}, b{s.bx, s.by};
        if (!same(a, last)) {
            writePoint(out, 1, a, last);
            before = last = a;
        }
        writePoint(out, 0, b, {last.x + (last.x - before.x), last.y + (last.y - before.y)});
        before = last;
        last = b;
    }
}

void readSegments(Reader& in, std::vector<Segment>& segments) {
    Vertex before{0, 0}, last{0, 0};
    for (Segment& s : segments) {
        unsigned head = in.byte();
        if (head >> 6) {
            before = last = readPoint(in, head, last);
            head = in.byte();
        }
        const Vertex b =
            readPoint(in, head, {last.x + (last.x - before.x), last.y + (last.y - before.y)});
        s.ax = last.x, s.ay = last.y, s.bx = b.x, s.by = b.y;
        before = last;
        last = b;
    }
}

void writeTriangles(Writer& out, const std::vector<Vertex>& v) {
    RecentPoint recent;
    for (std::size_t i = 0; i < v.size();) {
        const Vertex* t = &v[i];
        if (v.size() - i >= 6 && same(t[0].y, t[1].y) && same(t[1].x, t[2].x) &&
            same(t[3], t[0]) && same(t[4], t[2]) && same(t[5], {t[0].x, t[2].y})) {
            recent.write(out, Rectangle, t[0]);
            recent.write(out, 0, t[2]);
            i += 6;
            continue;
        }
        if (i > 0 && same(t[0], t[-3]) && same(t[1], t[-1])) {
            recent.write(out, Fan, t[2]);
        } else {
            recent.write(out, Triangle, t[0]);
            recent.write(out, 0, t[1]);
            recent.write(out, 0, t[2]);
        }
        i += 3;
    }
}

void readTriangles(Reader& in, std::vector<Vertex>& v) {
    RecentPoint recent;
    for (std::size_t i = 0; i < v.size();) {
        Vertex* t = &v[i];
        const unsigned head = in.byte();
        const Vertex p = recent.read(in, head);
        if (head >> 6 == Rectangle) {
            const Vertex q = recent.read(in, in.byte());
            t[0] = t[3] = p;
            t[1] = {q.x, p.y};
            t[2] = t[4] = q;
            t[5] = {p.x, q.y};
            i += 6;
            continue;
        }
        if (head >> 6 == Fan) {
            t[0] = t[-3], t[1] = t[-1], t[2] = p;
        } else {
            t[0] = p;
            t[1] = recent.read(in, in.byte());
            t[2] = recent.read(in, in.byte());
        }
        i += 3;
    }
}

// They mostly continue from each other too, in steps of similar size.
void writeParameters(Writer& out, const std::vector<std::pair<double, double>>& parameters) {
    double last = 0, step = 0;
    for (const auto& [from, to] : parameters) {
        const std::uint64_t a = folded(ordered(from) - ordered(last));
        const std::uint64_t b = folded(ordered(to) - ordered(from + step));
        out.byte(length(a) << 4 | length(b));
        out.number(a, length(a));
        out.number(b, length(b));
        last = to;
        step = to - from;
    }
}

void readParameters(Reader& in, std::vector<std::pair<double, double>>& parameters) {
    double last = 0, step = 0;
    for (auto& [from, to] : parameters) {
        const unsigned head = in.byte();
        from = fromOrdered(ordered(last) + unfolded(in.number<std::uint64_t>(head >> 4)));
        to = fromOrdered(ordered(from + step) + unfolded(in.number<std::uint64_t>(head & 15)));
        last = to;
        step = to - from;
    }
}

// Triangles mostly use vertices close to those of the one before. In a grid, the two of each cell use
// the next vertices after those of the cell before, which only takes the number of ids that this goes
// on for. There, the first byte is one that isn't possible otherwise.
constexpr std::size_t kCell = 6, kLeastRun = 8;
constexpr unsigned kRun = 0xff;

void writeIds(Writer& out, const std::vector<std::uint32_t>& ids) {
    std::uint32_t last = 0;
    for (std::size_t i = 0; i < ids.size();) {
        std::size_t end = i;
        while (i >= kCell && end < ids.size() && ids[end] == ids[end - kCell] + 1) ++end;
        if (end - i >= kLeastRun) {
            out.byte(kRun);
            out.number(std::uint64_t(end - i), 8);
            last = ids[end - 1];
            i = end;
            continue;
        }
        const std::uint32_t a = folded(ids[i] - last);
        last = ids[i];
        const std::uint32_t b = i + 1 < ids.size() ? folded(ids[i + 1] - last) : 0;
        last += unfolded(b);
        out.byte(length(a) << 4 | length(b));
        out.number(a, length(a));
        out.number(b, length(b));
        i += 2;
    }
}

void readIds(Reader& in, std::vector<std::uint32_t>& ids) {
    std::uint32_t last = 0;
    for (std::size_t i = 0; i < ids.size();) {
        const unsigned head = in.byte();
        if (head == kRun) {
            const std::size_t end = i + std::size_t(in.number<std::uint64_t>(8));
            // From the same cell each time, as waiting for the one before is several times slower
            std::uint32_t before[kCell];
            std::copy_n(&ids[i - kCell], kCell, before);
            std::uint32_t cell = 1;
            for (; i + kCell <= end; i += kCell, ++cell)
                for (std::size_t k = 0; k < kCell; ++k) ids[i + k] = before[k] + cell;
            for (std::size_t k = 0; i < end; ++i, ++k) ids[i] = before[k] + cell;
            last = ids[end - 1];
            continue;
        }
        ids[i] = last += unfolded(in.number<std::uint32_t>(head >> 4));
        last += unfolded(in.number<std::uint32_t>(head & 15));
        if (i + 1 < ids.size()) ids[i + 1] = last;
        i += 2;
    }
}

} // namespace

PackedGeometry::PackedGeometry(const Geometry& g)
    : segments_(g.segments.size()), parameters_(g.parameters.size()),
      vertices_(g.triangles.size()), meshIds_(g.mesh.triangles.size()) {
    frame_.originX = g.originX, frame_.originY = g.originY;
    frame_.unitsX = g.unitsX, frame_.unitsY = g.unitsY;
    frame_.logX = g.logX, frame_.logY = g.logY;
    frame_.ends = g.ends;
    frame_.space = g.space, frame_.originZ = g.originZ, frame_.unitsZ = g.unitsZ;
    frame_.mesh.vertices = g.mesh.vertices;
    frame_.mesh.lines = g.mesh.lines;
    for (std::size_t i = 0; i < segments_; ++i) {
        if (kinds_.empty() || kinds_.back().second != g.segments[i].kind)
            kinds_.emplace_back(0, g.segments[i].kind);
        kinds_.back().first = i + 1;
    }
    Writer out;
    // The most that they can take.
    out.reserve(segments_ * 18 + parameters_ * 17 + vertices_ * 9 + (meshIds_ + 1) / 2 * 9);
    writeSegments(out, g.segments);
    writeParameters(out, g.parameters);
    writeTriangles(out, g.triangles);
    writeIds(out, g.mesh.triangles);
    data_ = out.take();
}

Geometry PackedGeometry::unpack() const {
    Geometry g = frame_;
    g.segments.resize(segments_);
    g.parameters.resize(parameters_);
    g.triangles.resize(vertices_);
    Reader in(data_.data());
    readSegments(in, g.segments);
    readParameters(in, g.parameters);
    readTriangles(in, g.triangles);
    g.mesh.triangles.resize(meshIds_);
    readIds(in, g.mesh.triangles);
    measureExtents(g.mesh);
    std::size_t i = 0;
    for (const auto& [end, kind] : kinds_)
        for (; i < end; ++i) g.segments[i].kind = kind;
    measureRuns(g);
    measureExtents(g);
    return g;
}

std::size_t PackedGeometry::bytes() const {
    return sizeof *this + data_.capacity() + frame_.ends.capacity() * sizeof(std::size_t) +
           kinds_.capacity() * sizeof kinds_[0] +
           frame_.mesh.vertices.capacity() * sizeof(Mesh::Vertex) +
           frame_.mesh.lines.capacity() * sizeof(Mesh::Line);
}

} // namespace desmic
