#pragma once

#include "game/engine.h"
#include "module.h"
#include "net/protocol.h"

// Damage between players, decided in the engine's C_Human::Hit:
// - the attacker's game decides a hit; a hit on a puppet is never applied locally but sent to the
//   puppet's owner, whose real player takes it (so partners can be wounded and killed, as NPC
//   partners can in the original game);
// - a puppet's replayed bullets never hurt anyone: only the shooter's own game counts its hits;
// - whatever hurts a player (players, NPCs, the world), the victim tells the others, whose copy of
//   their puppet replays the hit for its animation only: a reaction with health to spare, or, for
//   the fatal hit, the death that fits it.
namespace coop::combat
{
    extern const Module kModule;

    // The puppet's owner died and no fatal hit came: the puppet drops dead at once (game thread)
    // `lying`: the death animation its owner's human ended in (kHumanAction), whose last frame it lies in; -1: any
    void KillPuppet(void* puppet, int lying = -1);

    // Plays a hit on a human of ours that stands for someone else's (puppet, AI human replica) with the original
    // Hit: a reaction leaves every health value as it was, the fatal one plays the death that fits it.
    // Returns Hit's result.
    int ReplayHit(void* human, bool fatal, int hitType, const S_vector& direction, const S_vector& position,
        const S_vector& normal, float damage, unsigned long bodyPart, void* attacker = nullptr);

    // Host: a client's hit is being applied from its puppet (pedestrians, AI humans the engine makes on the way):
    // hits by that puppet count meanwhile, any other time they are its replayed bullets and the client sends them
    struct ClientHitScope
    {
        ClientHitScope();
        ~ClientHitScope();
    };
    bool ApplyingClientHit();

    // The last thing that hurt our player: when they die, it is to blame
    struct Harm
    {
        uint32_t at = 0;  // GetTickCount, 0: nothing yet
        net::DeathCause cause = net::DeathCause::Unknown;
        uint8_t player = 0xFF;
    };
    const Harm& LastHarm();

    // The HUD's health as our player's is now
    void ShowLocalHealth();

    // The original Hit, for a hit another game decided (attacker may be null)
    int ApplyHit(void* human, int hitType, const S_vector& direction, const S_vector& position, const S_vector& normal,
        float damage, void* attacker, unsigned long bodyPart);
}
