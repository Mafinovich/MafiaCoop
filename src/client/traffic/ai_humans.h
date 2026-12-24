#pragma once

#include <cstddef>
#include <cstdint>

#include "../game/engine.h"
#include "../module.h"

// Humans with AI of their own in the host's game, on every client: a network entity kind. Now these are the
// drivers a jacker throws out of traffic cars: on the host the throw makes a new AI human (Do_ThrowCocotFromCar
// 0x587D70 after 0x4B8480) that falls and panics; a client shows it with the human of ours it threw out of
// the replica, then moves it where the host's goes, with the host's anim state and animations.
namespace coop::traffic
{
    extern const Module kAiHumansModule;

    // Host: around every Do_ThrowCocotFromCar; the humans the engine made for it become entities
    struct ThrowWatch
    {
        uint16_t car = 0;  // the traffic car entity, 0: not one
        int seat = -1;
        size_t actors = 0;  // temporary actors before the throw
    };
    ThrowWatch BeforeThrow(void* car, int seat);
    void AfterThrow(const ThrowWatch& watch);

    // Host: the pedestrian entity `pedestrian` just became an AI human (the engine's newest temporary human):
    // that human is an AI human entity now, whose spawn names the pedestrian. False when there is none.
    bool AdoptPedestrianHuman(uint16_t pedestrian);

    // Host: one of the police or gangsters in a car they took from traffic (entity `car`) got out: an AI human entity
    // from now on; and one of those got into a car again: no entity of its own any more
    void AdoptCrewHuman(void* human, uint16_t car, int seat);
    void ForgetAiHuman(void* human);
    // It is among the game's temporary actors (the pointer may dangle)
    bool IsTemporaryActor(const void* actor);
    // Client: the human of an AI human replica, taken out of the entity, or null
    MafiaSDK::C_Human* TakeAiHuman(uint16_t entity);

    // C_Human::Hit arguments for the wire (any vector may be null)
    net::AiHit ToAiHit(int hitType, const S_vector* direction, const S_vector* position, const S_vector* normal, float damage,
        unsigned long bodyPart);

    // How a human with AI is called on the wire, and back: the host's own, or a client's replica of it. On foot or sitting
    // in a car the police or gangsters took from traffic (on a client in any traffic car).
    bool RefOf(const void* human, net::HumanRef& ref);
    MafiaSDK::C_Human* HumanOf(const net::HumanRef& ref);

    // Hits (combat's C_Human::Hit hook). Real: the host's AI human; Replica: a client's human standing for one.
    enum class AiHumanRole { None, Real, Replica };
    AiHumanRole AiHumanOf(const void* human);
    // Host: its AI human took a hit (Hit returned `result`): every replica replays it
    void OnAiHumanHit(void* human, void* attacker, float healthBefore, int result, int hitType, const S_vector* direction,
        const S_vector* position, const S_vector* normal, float damage, unsigned long bodyPart);
    // Client: our player hit a replica; the host's human takes it
    void SendAiHumanHit(void* human, int hitType, const S_vector* direction, const S_vector* position, const S_vector* normal,
        float damage, unsigned long bodyPart);
}
