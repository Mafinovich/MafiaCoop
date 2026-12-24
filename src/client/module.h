#pragma once

#include <cstdint>

namespace coop
{
    // A feature of the mod. main.cpp lists the modules; every step below runs over them in that order
    // (players before vehicles: a puppet must exist before it can be seated). Any step may be null.
    struct Module
    {
        const char* name;
        bool (*init)();                     // hooks and network handlers, at load, before the network starts
        void (*tick)(float dt);             // every game frame
        void (*onMissionLoaded)();          // a mission (re)load destroyed every actor
        void (*onPlayerLeft)(uint8_t id);   // a remote player left the game
    };
}
