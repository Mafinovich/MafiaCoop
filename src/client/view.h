#pragma once

#include <string>

#include "module.h"

// How far the world is seen in full: from what distance the models give way to simpler ones (levels of detail) and
// within what distance the city's blocks are shown at all.
namespace coop::view
{
    struct Config
    {
        float detail = 100.0f;   // [View] Detail: times the stock distance of the levels of detail
        float distance = 2000.0f; // [View] Distance: metres the camera sees, the city's blocks are shown as far; 0: leave it
    };

    void Set(const Config& config);  // before the modules start
    extern const Module kModule;

    // Dev: `view` writes the frame rate and the memory, `detail<x>` and `blocks<m>` change the setting, `place<0..5>` takes
    // us to a waypoint of the city (0..5 spread over its list, one is under the ground with the whole city in view), `viewtest`
    // measures a row of settings in all six (a minute; what is drawn is counted with [Log] View=1 only)
    void DevCommand(const std::string& word);
}
