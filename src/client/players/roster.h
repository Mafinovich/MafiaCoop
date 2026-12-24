#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "../module.h"

// Who plays, how far they are from the host, and what the host allows. The host tells it to everybody every two seconds
namespace coop::roster
{
    extern const Module kModule;

    struct Line
    {
        std::string text;  // in the game's code page
        uint32_t color;
    };
    std::vector<Line> Lines();  // a player each: number, nick, ping; next to the city's map and for /players

    bool PlayersHurtEachOther();  // the host's /pvp
    bool CommandsAllowed();       // the host's /commands; the host may always
    void AllowDamage(bool on);    // host
    void AllowCommands(bool on);  // host
}
