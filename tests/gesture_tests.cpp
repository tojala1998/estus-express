#include "gesture.h"
#include "confirmed_hold.h"
#include <cstdlib>
#include <iostream>

using namespace estus_express;
using namespace std::chrono_literals;

void check(bool success, const char* description) {
    if (!success) {
        std::cerr << "FAIL: " << description << '\n';
        std::exit(1);
    }
}

int main() {
    GestureController controller;
    auto step = [&](int ms, bool down, bool up = false, bool playable = true,
                    std::uint64_t player = 1) {
        return controller.sample({std::chrono::milliseconds{ms}, player, playable, down, up});
    };

    check(!step(0, false).select_first_item, "initial release");
    check(!step(10, true).select_first_item, "vanilla tap starts unchanged");
    check(!step(110, false).select_first_item, "short tap does not reset");
    check(!step(200, true).select_first_item, "hold begins");
    check(!step(699, true).select_first_item, "499 ms is too early");
    check(step(700, true).select_first_item, "500 ms fires once");
    check(!step(1200, true).select_first_item, "holding cannot repeat");
    check(!step(1300, false).select_first_item, "release never fires");
    check(!step(1400, true).select_first_item, "new hold starts");
    check(step(1900, true).select_first_item, "rearmed hold fires");
    step(2000, false);

    step(2100, true);
    check(!step(2200, true, false, false).select_first_item, "menu cancels hold");
    check(!step(3200, true).select_first_item, "menu exit requires release");
    step(3300, false);
    step(3400, true);
    check(step(3900, true).select_first_item, "new hold after menu exit");
    step(4000, false);

    step(4100, false, true);
    auto spell = step(4600, false, true);
    check(spell.select_first_spell && !spell.select_first_item, "up resets spell only");
    step(4700, false);

    step(4800, true);
    check(!step(5300, true, false, true, 2).select_first_item, "character replacement cancels hold");
    check(!step(6000, true, false, true, 2).select_first_item, "new character requires release");
    step(6100, false, false, true, 2);
    step(6200, true, false, true, 2);
    check(!step(6700, true, true, true, 2).select_first_item, "opposite directions invalidate hold");

    GestureController no_spells(500ms, false);
    no_spells.sample({0ms, 1, true, false, false});
    no_spells.sample({100ms, 1, true, false, true});
    check(!no_spells.sample({700ms, 1, true, false, true}).select_first_spell,
          "spell reset can be disabled");

    ConfirmedItemHold confirmed(500ms);
    check(!confirmed.sample({0ms, 1, true, false, false}, 1), "cycle confirmation initializes");
    check(!confirmed.sample({50ms, 1, true, true, false}, 2), "native cycle at press does not reset immediately");
    check(confirmed.sample({550ms, 1, true, true, false}, 2), "confirmed hold emits one request");
    check(!confirmed.sample({900ms, 1, true, true, false}, 2), "confirmed hold does not repeat");
    confirmed.sample({950ms, 1, true, false, false}, 2);
    confirmed.sample({1000ms, 1, true, true, false}, 2);
    check(!confirmed.sample({1600ms, 1, true, true, false}, 2), "unchanged item slot never requests reset");
    confirmed.sample({1700ms, 1, true, false, false}, 2);
    confirmed.sample({1800ms, 1, true, true, false}, 3);
    check(!confirmed.sample({1900ms, 1, false, true, false}, 3), "context loss cancels confirmation");
    check(!confirmed.sample({2500ms, 1, true, true, false}, 3), "context restoration while held does not reset");
    confirmed.sample({2600ms, 1, true, false, false}, 3);
    confirmed.sample({2700ms, 1, true, true, false}, 4);
    check(!confirmed.sample({3200ms, 2, true, true, false}, 4), "new character cancels pending reset");
    confirmed.sample({3300ms, 2, true, false, false}, 4);
    confirmed.sample({3400ms, 2, true, true, false}, 5);
    check(confirmed.sample({3900ms, 2, true, true, false}, 5), "confirmed hold rearms after character change");
    std::cout << "All gesture checks passed.\n";
}
