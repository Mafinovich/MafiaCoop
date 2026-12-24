#pragma once

#include <cstdint>
#include <string>

#include "module.h"

// A text chat in the game's own lines (bottom left, its font): the key opens it, Enter sends, Esc closes. While a line
// is typed the player does not hear the keys, only looks around with the mouse, and the world goes on.
namespace coop::chat
{
    void SetKey(const std::string& name);  // MafiaCoop.ini [Chat] Key: Enter, a letter or a digit

    void Say(const std::string& text, bool action);        // ours, to everybody; an action: "/me"
    void SayTo(uint8_t player, const std::string& text);   // "/pm"

    extern const Module kModule;
}
