#pragma once

#include <string>

#include "module.h"

// Commands typed into the chat, "/car speedster": cars, weapons, health, the police, to another player. Only on a walk;
// in the story only the chat's and the host's own are on. The answers are in the game's own lines and only the player who asked sees them.
// "/help en" and "/help ru" choose the language. A word typed in the wrong keyboard layout is understood (".рудз"),
// and most commands have a Russian name too ("/машина").
namespace coop::commands
{
    // `text` as typed into the chat, in the game's code page. False: not a command, an ordinary line
    bool Run(const std::string& text);

    extern const Module kModule;
}
