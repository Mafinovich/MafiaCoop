#pragma once

#include <cstdint>

#include "module.h"

// On a walk nobody's game ends: a few seconds after a death or an arrest our player stands in the city again, some way from
// that place, and the world has gone on meanwhile. In the original (and in the story here) the game shows its failure menu
// and loads the whole mission again. The police and whoever else was after them have forgotten them; what they carried is
// still theirs but for the weapon they died with, which lies there, and after an arrest all of it is gone.
namespace coop::respawn
{
    extern const Module kModule;

    // How many times our player came back: the others make a fresh puppet for every one (PlayerStateMsg.respawns)
    uint8_t Count();

    // Our player is under arrest, and this would be the way to the failure menu. True: it is not, they will be let go once the
    // scene is over (`sceneMs`; 0: when our own police say so)
    bool OnArrest(int sceneMs);
}
