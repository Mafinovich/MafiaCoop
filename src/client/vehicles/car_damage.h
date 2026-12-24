#pragma once

#include <string>

#include "../module.h"
#include "../game/engine.h"

// Car damage with one authority per car: its driver, or the host for a car nobody drives.
// Only the authority applies hits (others send theirs to it); the damage the engine then decides on
// (deformation, broken glass, lost lamps and doors, body damage, explosion, wheels) is replayed on every other copy with the
// same arguments. Copies that are not the authority never damage themselves, crashes included.
namespace coop::car_damage
{
    extern const Module kModule;

    // Dev: health of every part (index/kind:health, ! gone), then of every light, to compare two games
    std::string DescribeParts(MafiaSDK::C_Car* car);

    // While one lives, no car takes damage of any kind (a hit replayed on a human for another game, with the car
    // that ran it over as the attacker: the engine would crack that car's glass here, where it is not that game's)
    struct MuteScope
    {
        MuteScope();
        ~MuteScope();
    };

    // While one lives, damage is put on a car as it came from its authority: whole, and told to nobody
    struct ReplayScope
    {
        ReplayScope();
        ~ReplayScope();
    };
}
