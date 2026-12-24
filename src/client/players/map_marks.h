#pragma once

#include <string>

#include "../module.h"

// The other players on the city's map and on the radar, on foot and in cars: an arrow each, in the player's colour, where
// they look; at the edge, pointing to them, when they are farther than it shows. Our own arrow on the map has our colour.
namespace coop::map_marks
{
    extern const Module kModule;

    void DevCommand(const std::string& word);  // dev: `map` opens and closes the city's map without the keyboard
}
