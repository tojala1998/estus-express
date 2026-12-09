#pragma once
#include "gesture.h"

namespace estus_express {

// Confirm that the game processed a normal item cycle during this physical
// hold. This prevents a menu D-pad press, an unmapped controller button, or
// stale input from being treated as a quick-slot reset request.
class ConfirmedItemHold {
public:
    // slot_limit: number of selectable slots (10 quick items, 14 attunement slots).
    // For spells, call sample() with the up/down buttons swapped (frame.down = D-pad up).
    explicit ConfirmedItemHold(std::chrono::milliseconds threshold, int slot_limit = 10)
        : hold_(threshold), slot_limit_(slot_limit) {}

    bool sample(const InputFrame& frame, int selected_slot) noexcept {
        const bool context = frame.playable && frame.player_generation != 0 &&
                             selected_slot >= 0 && selected_slot < slot_limit_ && !frame.up;
        if (!context || frame.player_generation != generation_) {
            generation_ = frame.player_generation;
            released_slot_ = -1;
            cycle_seen_ = false;
        }
        if (!context) {
            hold_.sample(frame.down, false, frame.player_generation, frame.time);
            return false;
        }
        if (!frame.down) {
            released_slot_ = selected_slot;
            cycle_seen_ = false;
        } else if (released_slot_ >= 0 && selected_slot != released_slot_) {
            cycle_seen_ = true;
        }
        return hold_.sample(frame.down, true, frame.player_generation, frame.time) && cycle_seen_;
    }

private:
    HoldGesture hold_;
    int slot_limit_;
    std::uint64_t generation_ = 0;
    int released_slot_ = -1;
    bool cycle_seen_ = false;
};

} // namespace estus_express
