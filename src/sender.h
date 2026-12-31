// Sends plots to the graphics card in small pieces, for both renderers.
#pragma once
#include <array>
#include <chrono>
#include <cstddef>

namespace desmic {

// Sending a lot of data to the graphics card can take longer than a frame, so this spreads it over
// several.
class Sender {
public:
    void begin(std::chrono::duration<double> frameTime);

    // What's sent together: data for up to three buffers.
    struct Part {
        const void* data;
        std::size_t bytes;
    };
    using Parts = std::array<Part, 3>;
    struct Buffers {
        std::array<unsigned, 3> ids{};
        std::array<std::size_t, 3> allocated{};
    };
    // Continues after the first `sent` bytes. Returns whether that's all.
    bool send(Buffers& buffers, const Parts& parts, std::size_t& sent);

private:
    using Clock = std::chrono::steady_clock;
    Clock::time_point until_;
    std::size_t bytes_ = 0; // that can still be sent for this frame
};

} // namespace desmic
