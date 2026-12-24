#pragma once

#include <cstdint>

#include "game/engine.h"
#include "module.h"

// The weapon in the hands of the humans that stand for somebody of another game: the players' puppets, and a client's
// replicas of the host's AI humans (police, gangsters...). Whoever drives them says what their owner holds and does;
// here is how the engine is made to show it. Their bullets: gunfire.h.
namespace coop::arms
{
    extern const Module kModule;

    // A puppet or a replica: its shots, hits and drops are replays, only its owner's game decides what they do
    bool IsReplayed(const void* human);

    uint8_t HeldBy(const void* human);  // the weapon it was last told to hold, 0: empty hands

    // At once, no animation
    void Equip(MafiaSDK::C_Human* human, uint8_t weapon);
    // Whatever its owner holds right now: with the native animation, the first time at once
    void Follow(MafiaSDK::C_Human* human, uint8_t weapon);
    // The next Follow is the first one again: it starts a new life (out of a car seat) with the weapon already in hand
    void StartOver(const void* human);
    // It threw this weapon away or dropped it
    void OnDropped(const void* human, uint8_t weapon);

    // Any human: it reloads right now, the pump shotgun until its last shell
    bool Reloads(const void* human);
    void StartReload(MafiaSDK::C_Human* human);
    void EndReload(MafiaSDK::C_Human* human);
    bool IsReloading(const void* human);

    // A swing of fists or a melee weapon. What it hits counts for nobody.
    void Strike(MafiaSDK::C_Human* human);

    // It aims, or stops: then the fists or the bat raised in guard come down too
    void Aim(MafiaSDK::C_Human* human, bool aims);

    // Where the upper body and arms aim; the human's own AI cannot turn them
    void SetPose(MafiaSDK::C_Human* human, bool aimed, const S_vector& pose);
    // The last pose our own player took
    const S_vector& LocalPose();

    // It is being deleted
    void Forget(const void* human);
}
