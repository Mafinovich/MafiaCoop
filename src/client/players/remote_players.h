#pragma once

#include <cstdint>

#include "../game/engine.h"
#include "../module.h"
#include "../net/protocol.h"

// Other players, shown as puppet humans driven by network state; our own player's state, shots and
// aim pose go out to the others
namespace coop::players
{
    extern const Module kModule;

    constexpr uint8_t kNoPlayer = 0xFF;

    // Which remote player this actor is the puppet of, or kNoPlayer
    uint8_t PuppetOwner(const void* actor);

    // The puppet (C_Human*) of a remote player, or nullptr while it is not spawned
    void* PuppetOf(uint8_t id);

    const char* NickOf(uint8_t id);  // "" for nobody

    // The puppet just started a hit reaction (combat::PlayHitReaction): its anim state is left to the
    // engine until the reaction is over
    void OnHitReaction(uint8_t id);

    // A fatal hit killed the puppet (combat::PlayHitReaction): no second death when the owner's state says so
    void OnPuppetKilled(uint8_t id);

    // Empty the puppet's hands; a passenger holding a gun is stuck in the drive-by pose.
    // Weapon sync gives the weapon back once the player is on foot again.
    void HolsterPuppet(uint8_t id);

    // Our player dropped a weapon (weapon_drops): the count goes out with our state (PlayerStateMsg.drops), so the
    // others know the empty hands come from a drop. Returns the new count.
    uint8_t CountLocalDrop();

    // A drop of this remote player arrived, `drops` their count with it: the puppet follows their weapon in hand
    // again once their state counts the same
    void OnRemoteDrop(uint8_t id, uint8_t drops);

    // The puppet throws its weapon away the way its owner did (C_Human::Do_WeaponDrop: the item, then the throw
    // animation), holding that weapon first if it does not yet. False when it cannot (no puppet, dead, in a car).
    bool PuppetThrowWeapon(uint8_t id, uint8_t weapon);

    // The puppet plays a scene (an arrest): its owner's states do not touch it for this long, or until the owner starts
    // the mission again. 0 ends it.
    void HoldPuppet(uint8_t id, uint32_t ms);

    // Another number for every life of theirs: after a mission's load (PlayerStateMsg.missionLoads) and a respawn
    uint8_t LifeOf(uint8_t id);

    // Does this remote player sit in a car right now (as their last state says)?
    bool IsInCar(uint8_t id);

    // Where a remote player is, as their last state says; false unless they are in the world, in our mission
    bool RemotePosition(uint8_t id, S_vector& position);
    bool RemotePose(uint8_t id, S_vector& position, S_vector& facing);  // facing: level, unit length
}
