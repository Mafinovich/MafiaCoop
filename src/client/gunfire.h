#pragma once

#include "module.h"

// Bullets: C_game::NewShoot makes every one, whoever fires it. Those of our player, and of the host's AI humans, go out
// as they are made, after the engine spread them; the puppet or replica of the shooter fires the same one.
// It is only drawn there: what a bullet hits is decided in the shooter's game (combat, car_damage).
namespace coop::gunfire
{
    extern const Module kModule;

    // Diagnostics ([Log] Shots): a bullet, blow or explosion reached a human
    void LogHit(const void* attacker, const void* human, int hitType, float damage, unsigned long bodyPart);

    // Diagnostics: who a human is to every game ("me", "puppet 1", "npc 12", "car 7 seat 0")
    struct Name
    {
        char text[40];
    };
    Name NameOf(const void* actor);
}
