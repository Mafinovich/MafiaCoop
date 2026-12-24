#pragma once

#include "../game/engine.h"

// Is there room for a car: the ground, the level's walls, the cars and players standing there
namespace coop::vehicles
{
    S_vector Along(const S_vector& from, const S_vector& direction, float distance);

    // Walls, posts and trees; cars are not of the level
    bool WallBetween(const S_vector& from, const S_vector& direction, float distance);

    // From 1 m above to 2 m below
    bool Ground(const S_vector& at, float& height);

    // Another player, or a car other than `ours`
    bool Occupied(const S_vector& place, const MafiaSDK::C_Car* ours);
}
