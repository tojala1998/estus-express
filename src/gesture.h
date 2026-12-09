#pragma once

#include <chrono>
#include <cstdint>

namespace estus_express {

// All input and context values must be provided by the game adapter. Unknown
// context is treated as unsafe rather than as normal gameplay.
struct InputFrame {
    std::chrono::milliseconds time;
    std::uint64_t player_generation = 0;
    bool playable = false;
    bool down = false;
    bool up = false;
};

struct Actions {
    bool select_first_item = false;
    bool select_first_spell = false;
};

class HoldGesture {
public:
    explicit HoldGesture(std::chrono::milliseconds threshold) : threshold_(threshold) {}

    bool sample(bool pressed, bool available, std::uint64_t generation,
                std::chrono::milliseconds now) noexcept {
        if (!available || generation == 0 || generation != generation_ || now < last_) {
            // Require an observed release in the new context; a menu or load
            // transition must not accidentally carry a held input into play.
            state_ = State::AwaitRelease;
            generation_ = generation;
        }
        last_ = now;
        if (!available || generation == 0) return false;
        if (!pressed) {
            state_ = State::Ready;
            return false;
        }
        if (state_ == State::Ready) {
            began_ = now;
            state_ = State::Holding;
        }
        if (state_ == State::Holding && now - began_ >= threshold_) {
            state_ = State::Fired;
            return true;
        }
        return false;
    }

private:
    enum class State { AwaitRelease, Ready, Holding, Fired };
    State state_ = State::AwaitRelease;
    std::chrono::milliseconds threshold_;
    std::chrono::milliseconds last_{0};
    std::chrono::milliseconds began_{0};
    std::uint64_t generation_ = 0;
};

class GestureController {
public:
    explicit GestureController(std::chrono::milliseconds threshold = std::chrono::milliseconds{500},
                               bool spell_reset = true)
        : down_(threshold), up_(threshold), spell_reset_(spell_reset) {}

    Actions sample(const InputFrame& frame) noexcept {
        // Simultaneous opposite directions cannot register a valid hold.
        const bool playable = frame.playable && !(frame.down && frame.up);
        const bool item = down_.sample(frame.down, playable, frame.player_generation, frame.time);
        const bool spell = up_.sample(frame.up, playable && spell_reset_, frame.player_generation, frame.time);
        return {item, spell};
    }

private:
    HoldGesture down_;
    HoldGesture up_;
    bool spell_reset_;
};

} // namespace estus_express
