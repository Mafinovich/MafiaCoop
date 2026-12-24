#pragma once

#include "display.h"

namespace coop::window
{
    // Windowed mode only (does nothing fullscreen):
    // - the game window gets a normal frame: move, resize, maximize, minimize;
    // - "click to capture" mouse: after the window is activated the cursor stays free until the
    //   player clicks inside the picture, and it is released again when the window loses focus.
    bool InstallHooks(const display::Config& config);
}
