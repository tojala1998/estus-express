#include "confirmed_hold.h"
#include "selection.h"
#include "settings.h"
#include <cstdlib>
#include <iostream>

using namespace estus_express;
using namespace std::chrono_literals;

void check(bool success,const char* message) {
    if (!success) {std::cerr<<"FAIL: "<<message<<'\n';std::exit(1);}
}

struct MockPort final:SelectionPort {
    SlotSnapshot current{};
    int reads=0,select_calls=0;
    bool change_generation=false,refuse=false;
    SlotSnapshot snapshot(SlotKind kind) noexcept override {
        auto result=current;
        if (++reads==2 && change_generation) ++result.player_generation;
        return result;
    }
    bool select(const SelectionRequest& request) noexcept override {
        ++select_calls;
        if (refuse) return false;
        current.active=static_cast<int>(request.destination);
        return true;
    }
};

int main() {
    const auto defaults=parse_settings("");
    check(defaults.enabled && defaults.hold_duration==500ms && defaults.menu_function_key==9,"default config: 500 ms, F9");
    const auto configured=parse_settings("[General]\r\nEnabled=0\r\nHoldDurationMs = 375 ; remark\r\n");
    check(!configured.enabled && configured.hold_duration==375ms,"config values");
    {
        ConfirmedItemHold hold(500ms);
        InputFrame f{0ms,1,true,false,false};
        (void)hold.sample(f,5);
        f.down=true;f.time=10ms;(void)hold.sample(f,9);
        f.time=520ms;
        check(hold.sample(f,9),"hold fires after a confirmed cycle");
    }
    check(parse_settings("HoldDurationMs=123oops\n").hold_duration==500ms,"bad duration");
    check(parse_settings("HoldDurationMs=100\n").hold_duration==500ms,"too short");
    check(parse_settings("HoldDurationMs=2001\n").hold_duration==500ms,"too long");
    check(defaults.menu_function_key==9 && parse_settings("MenuKey = F11\n").menu_function_key==11,"menu key");
    check(parse_settings("MenuKey=F13\n").menu_function_key==9 && parse_settings("MenuKey=X\n").menu_function_key==9,"bad menu key");
    check(parse_settings("MenuKey=\n").menu_function_key==0 && parse_settings("MenuKey = ; off\r\n").menu_function_key==0,"empty MenuKey disables the menu");
    check(set_ini_value("A=1\r\nHoldDurationMs=500 ; old\r\nB=2\r\n","HoldDurationMs","320")=="A=1\r\nHoldDurationMs=320\r\nB=2\r\n","ini rewrite");
    check(set_ini_value("; HoldDurationMs=9\nA=1\n","HoldDurationMs","320")=="; HoldDurationMs=9\nA=1\nHoldDurationMs=320\n","ini append keeps comments");

    SlotSnapshot belt{};
    belt.playable=true;belt.player_generation=1;belt.size=10;belt.active=9;
    belt.occupied[0]=belt.occupied[3]=belt.occupied[5]=belt.occupied[9]=true;
    check(choose_first(belt)->destination==0,"first literal item when equipped");
    belt.occupied[0]=false;
    check(choose_first(belt)->destination==3,"first populated item when initial slots are empty");
    belt.active=3;
    check(!choose_first(belt),"already on first item");
    belt.active=5;belt.playable=false;
    check(!choose_first(belt),"unavailable context");
    belt.playable=true;belt.active=2;
    check(!choose_first(belt),"unavailable current slot");
    belt.active=5;belt.size=17;
    check(!choose_first(belt),"invalid slot count");

    belt.size=10;belt.active=9;
    MockPort adapter;adapter.current=belt;
    check(perform_reset(adapter,SlotKind::Item) && adapter.current.active==3 && adapter.select_calls==1,
          "send one selection request without using an item");
    adapter.current.active=9;adapter.reads=0;adapter.select_calls=0;adapter.change_generation=true;
    check(!perform_reset(adapter,SlotKind::Item) && adapter.select_calls==0,"stale character prevents dispatch");
    adapter.reads=0;adapter.change_generation=false;adapter.refuse=true;
    check(!perform_reset(adapter,SlotKind::Item) && adapter.current.active==9,"declined request preserves selection");
    check(!perform_reset(adapter,SlotKind::Spell),"never dispatch a mismatched item/spell request");
    std::cout<<"All selection and configuration checks passed.\n";
}
