#pragma once

#include <string>

#include "module.h"

// The game's menus stop the world. In a network game the pause menu and the inventory do not: the others see us stand there, the
// host goes on running everybody's traffic and police, and what they send does not pile up until the menu closes.
// The other menus (the gun shop, failure) run inside the world's own tick, so there it does stop.
namespace coop::menus
{
    extern const Module kModule;

    // The pause menu or the inventory is open and the world goes on behind it. The HUD's flags are the menu's meanwhile, the game puts
    // its own back when it closes.
    bool OverLiveWorld();

    void DevCommand(const std::string& word);  // `inventory`: presses its key
}
