#pragma once

#include "../module.h"

// Grenades and Molotovs. The thrower's game owns the projectile: it flies, goes off and hurts there (its
// explosion hits the others' puppets, which sends the hits to their players). Every other game shows a copy
// thrown with the same arguments that never goes off by itself, and draws the explosion without damage when the
// thrower's goes off. A Molotov's fire burns in every game, as the world's fire does. The puppets' own throws
// make nothing; their hands follow the thrower's (remote_players).
namespace coop::throwables
{
    extern const Module kModule;

    // A hit (by this attacker, maybe none) that our grenade's explosion makes: it counts as our player's hit.
    // NewExplosion hits humans and cars with no attacker at all, and a few other actors with the grenade.
    bool IsOurHit(const void* attacker);

    // While one lives, explosions neither show, sound nor hurt
    struct SilenceScope
    {
        SilenceScope();
        ~SilenceScope();
    };
}
