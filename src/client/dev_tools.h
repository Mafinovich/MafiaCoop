#pragma once

#include <cstdint>

#include "module.h"

// Development tools, off unless MafiaCoop.ini has [Dev] Tools=1: players have the game's own controls on these keys (the
// speed limiter is F5) and no free weapons. Hotkeys, only in the focused game window:
//   F5 - give the local player a bat, Colt 1911, Thompson and a shotgun
//   F6 - dump the traffic cars and pedestrians into the log (traffic/population_diag)
//   F7 - host: the police are after us, again: they leave us (with no police car near they come in a civilian one)
//   F8 - host: the nearest gangsters' traffic car turns on us
// Without a hand on the keyboard: the host does the word written into MafiaCoop.dev next to Game.exe (police,
// gangsters, kit, restart, the railways' ones) and deletes the file; a client the one in MafiaCoop.2.dev (kit, restart).
// Likewise MafiaCoop.key and MafiaCoop.2.key: esc, enter, up or down for the menus.
namespace coop::dev
{
    extern const Module kModule;

    void Enable(bool on);  // before the modules start
    bool Enabled();
    uint32_t TakeMenuKey();  // the DIK_* code of the word in MafiaCoop.key, once; 0 without one
}
