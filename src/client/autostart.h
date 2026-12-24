#pragma once

#include <cstdint>

#include "config.h"
#include "module.h"

// Past the logos and the menus right into a mission (Config::autostart). The launcher starts every game this way:
// the host's where the host chose, a client's where its host is.
namespace coop::autostart
{
    extern const Module kModule;

    // startNetwork: called for a host once its game is about to load
    void Set(const Config& config, void (*startNetwork)());
    // Answers a menu that is about to open instead of the user; false: let it open
    bool AnswerMenu(const void* menu, uint32_t& choice);
    // The player chose in the main menu: whoever joins the host has to load the same
    void MainMenuOpens();
    void MainMenuAnswered(uint32_t choice);
}
