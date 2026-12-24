#pragma once

#include <string>

#include "../game/engine.h"
#include "../module.h"

// The city's two drawbridges (C_bridge) and the steamers they open for. The host's run by themselves; a client's
// go through the same states at the same time, whenever it joined.
namespace coop::bridges
{
    extern const Module kModule;
    extern const Module kDevModule;  // bridges_dev.cpp: [Log] Bridges and the commands below

    void* At(int side);     // 0 left, 1 right; nullptr: this mission has none
    void* Steamer(int index);  // its record; only with a right bridge

    // Metres from the start of its route
    float Travelled(int route, int segment, float fraction);
    float RouteLength(int route);

    // Dev: "bridge0", "bridge1" our player to the road before the left (right) bridge, each player on a side of its own,
    // "span0", "span1" onto it with our car, "foot0", "foot1" without; on the host "ship0", "ship1" the steamer to where it soon calls that bridge
    bool DevCommand(const std::string& command);
}
