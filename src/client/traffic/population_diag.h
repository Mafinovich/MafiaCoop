#pragma once

#include "../module.h"

// Development diagnostics of the stock traffic and pedestrians (no sync, read only):
//   - with the Traffic log category on, every traffic car slot switching on/off and every pedestrian
//     appearing/vanishing is logged, and a population summary every 5 s
//   - F6 in the focused window dumps the whole current population
namespace coop::traffic
{
    extern const Module kDiagnosticsModule;
}
