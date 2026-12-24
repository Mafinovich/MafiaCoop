#pragma once

#include "../module.h"

// Weapons on the ground. A dropped weapon is one item for everyone: every game has its own actor of it (the
// engine's C_drop_in_weapon), the dropper's game lets it fall and tells the others where it came to rest, and
// whoever takes it takes it away from every game. Puppets never drop anything of their own: their drops are
// replayed from their owner's (the throw animation too).
namespace coop::weapon_drops
{
    extern const Module kModule;

    void LogItems();  // dev: every item we know, for comparing two games
}
