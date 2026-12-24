#pragma once

#include <string>

#include "../game/engine.h"
#include "../module.h"

// Trams and metro trains (C_railway). Every game has the same ones, placed by the mission. The host's drive for real
// (they stop and wait for any player), a client's follow them. Players ride in them in the wagon's own space.
namespace coop::railways
{
    extern const Module kModule;
    extern const Module kDevModule;  // railways_dev.cpp: [Log] Rails and the commands below

    // An index means the same railway in every game
    int Count();
    void* At(int index);  // nullptr: none
    int IndexOf(const void* rail);  // -1: none

    // --- riders ---

    // The wagon a human rides in (rail -1: none), and points and directions in that wagon's space and back. With no
    // such wagon they stay as they are.
    net::RideRef RideOf(const void* human);
    S_vector ToWagon(const net::RideRef& ride, const S_vector& point);
    S_vector ToWorld(const net::RideRef& ride, const S_vector& point);
    S_vector DirectionToWagon(const net::RideRef& ride, const S_vector& direction);
    S_vector DirectionToWorld(const net::RideRef& ride, const S_vector& direction);

    void CaptureRide(net::PlayerStateMsg& state);
    void OnLocalUse(void* actor);  // our player used a railway's door (Use_Actor just returned)

    enum class Ride
    {
        No,    // on foot as far as railways go
        Busy,  // in the doors, or about to be: hands off
        Yes,   // in the wagon its owner is in
    };
    Ride FollowRide(uint8_t player, MafiaSDK::C_Human* puppet, const net::PlayerStateMsg& state);

    void LetGo(void* human);  // before it is deleted: the wagon and the doors must not keep it

    // --- diagnostics: how far our copy is from where the host's is, how often it was put there at once ---
    float BehindHost(const void* rail);
    uint32_t JumpsOf(const void* rail);

    // Dev, on the host: "tram", "metro": both players to the stop one reaches first, and to its doors once they
    // are open; "ride", "leave": both use the doors; "fire": both shoot at the nearest player (with 1 or 2 at the end only the
    // host's or the client's player)
    bool DevCommand(const std::string& command);
}
