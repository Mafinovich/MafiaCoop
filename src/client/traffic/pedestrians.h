#pragma once

#include <cstdint>

#include "../game/engine.h"
#include "../module.h"

// The host's pedestrians on every client: a network entity kind. The host takes them from the stock
// population, a client shows each as a human of the same model walking where the host's walks.
// Hits: the host's pedestrian (a C_traffic_element) is the one that takes them, a client's replica never does;
// the reaction or death is the host's pedestrian's animation, which every replica plays. A pedestrian the engine
// turns into an AI human (hit, or scared by a shot) goes on as an AI human entity with the same replica.
namespace coop::traffic
{
    extern const Module kPedestriansModule;

    // Client, combat's C_Human::Hit hook: true when `human` is a pedestrian replica (the hit is not applied, Hit
    // returns `result`); `ours` (our player, our grenade) and run-overs by the car we drive go to the host
    bool PedestrianReplicaHit(void* human, void* attacker, bool ours, int hitType, const S_vector* direction,
        const S_vector* position, const S_vector* normal, float damage, unsigned long bodyPart, int& result);

    // Host: the pedestrian entity on its way into this parked traffic car, 0: none
    uint16_t PedestrianGettingInto(const void* car);

    // Client: the human of a pedestrian replica, taken out of the entity (it goes on as another entity), or null
    MafiaSDK::C_Human* TakePedestrianHuman(uint16_t entity);
}
