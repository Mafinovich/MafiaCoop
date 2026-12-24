#pragma once

#include <cstdint>

#include "../game/engine.h"
#include "../module.h"

// Shared traffic: the host's game runs the traffic cars and pedestrians, the clients show the host's.
// A client's own traffic setup and pedestrian generators never run (docs/TRAFFIC_SPEC.md).
namespace coop::traffic
{
    extern const Module kModule;

    // How many times the stock population the host's missions get (1 = stock); before a mission loads
    void SetDensity(float cars, float pedestrians);

    // Dev, host: the nearest gangsters' traffic car turns on this player (ours or a puppet), as if they had rammed it
    void ProvokeGangsters(void* target);
    // Host: with no police car of traffic near this place (none: our camera), the nearest civilian one counts as such
    // (its model stays)
    void MakePoliceCar(const S_vector* place = nullptr);

    // Client: the human of ours thrown out of a traffic car replica's seat (it leaves the replica for good),
    // or null when there is none out or falling out
    MafiaSDK::C_Human* TakeThrownHuman(uint16_t car, int seat);

    // Host: one of the police or gangsters sitting in a car they took from traffic
    bool IsCarCrew(const void* human);

    // The traffic car entity and seat this human sits in: the host's crew above, or a client's human standing for one
    bool SeatOf(const void* human, uint16_t& car, int& seat);
    // Client: our human sitting there, or null
    MafiaSDK::C_Human* SeatedReplica(uint16_t car, int seat);

    // Client: a hit on our driver / passenger of a traffic car replica. True when it is one: it takes no hit of
    // its own game, our player's go to the host, whose driver dies and ours with it.
    bool SeatedReplicaHit(void* human, bool ours, int hitType, const S_vector* direction, const S_vector* position,
        const S_vector* normal, float damage, unsigned long bodyPart);
}
