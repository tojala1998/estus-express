#pragma once

#include <array>
#include <cstdint>
#include <optional>

namespace estus_express {

enum class SlotKind { Item, Spell };

// An adapter supplies an authenticated snapshot of the *equipped* list. The
// selector never changes equipment, item counts, spell uses, or character data.
struct SlotSnapshot {
    std::uint64_t player_generation=0;
    bool playable=false;
    SlotKind kind=SlotKind::Item;
    int active=-1;
    std::array<bool,16> occupied{};
    unsigned size=0;
};

struct SelectionRequest {
    std::uint64_t player_generation=0;
    SlotKind kind=SlotKind::Item;
    int previous=-1;
    unsigned destination=0;
};

inline std::optional<SelectionRequest> choose_first(const SlotSnapshot& snapshot) noexcept {
    if (!snapshot.playable || !snapshot.player_generation || snapshot.size==0 ||
        snapshot.size>snapshot.occupied.size() || snapshot.active<0 ||
        static_cast<unsigned>(snapshot.active)>=snapshot.size || !snapshot.occupied[snapshot.active]) return {};
    for (unsigned slot=0;slot<snapshot.size;++slot) if (snapshot.occupied[slot]) {
        if (slot==static_cast<unsigned>(snapshot.active)) return {};
        return SelectionRequest{snapshot.player_generation,snapshot.kind,snapshot.active,slot};
    }
    return {};
}

// The real implementation must offer a supported game-thread selection action.
// Keep this narrow contract independent of input detection and file loading.
class SelectionPort {
public:
    virtual ~SelectionPort()=default;
    virtual SlotSnapshot snapshot(SlotKind kind) noexcept=0;
    virtual bool select(const SelectionRequest& request) noexcept=0;
};

inline bool perform_reset(SelectionPort& port,SlotKind kind) noexcept {
    auto request=choose_first(port.snapshot(kind));
    if (!request || request->kind!=kind) return false;
    // Revalidate the destination and active slot just before dispatch. A
    // changed character, load, menu, or updated belt revokes a stale request.
    auto current=choose_first(port.snapshot(kind));
    if (!current || current->player_generation!=request->player_generation ||
        current->kind!=request->kind || current->previous!=request->previous ||
        current->destination!=request->destination) return false;
    return port.select(*request);
}

} // namespace estus_express
