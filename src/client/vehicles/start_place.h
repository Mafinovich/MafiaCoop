#pragma once

#include "../module.h"

// Every player starts the mission in "their" car at the same place: two there throw each other away. A client's car
// is moved to a place beside it as soon as the mission is loaded, the host's only when somebody stands there. Until that
// is settled we are not in the world for the others, who would make a copy of our car inside of theirs.
namespace coop::start_place
{
    extern const Module kModule;

    bool Settled();
}
