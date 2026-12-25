#pragma once
#include <windows.h>
#include <string>
#include "main.h"
#include "vise.h"

struct FakeState {
    std::string log;
    int rows = 0, viseRegisterCalls = 0;  // rows: ViceHook's own, which the mod must not use
    int initStatus = -1;
    uint16_t major = 1;       // of the VISE table it gives
    // The game: which of its functions can't be hooked, and what is wrong with its image
    bool refuseReader = false, refuseEvents = false, noImage = false, otherBuild = false, otherCode = false;
    bool jumped = false;      // another mod's hook is on both functions already
    int hooks = 0;            // live now
    // A game thread that stops halfway: in the mod (as it logs the row), or in the game's own reader
    HANDLE stopInMod = nullptr, stopInGame = nullptr, stopped = nullptr;
    std::string layout;       // the bytes the game's own reader got last
    int reads = 0, posts = 0; // calls that reached the game's own functions
    bool faulted = false;
};
