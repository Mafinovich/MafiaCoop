#pragma once

namespace coop::display
{
    struct Config
    {
        bool windowed = false;
        // Over the whole main monitor, without a frame: the picture is not lost on Alt+Tab as in the real full screen, where
        // a host would stand still. Width and height are then the picture's, stretched to the monitor.
        bool borderless = false;
        int width = 1280;
        int height = 720;
        bool background = false;  // the window opens behind the one in front, for tests
    };

    // Hooks the engine's InitSystem so the game never suspends while unfocused
    // (a co-op host must keep simulating) and optionally starts windowed.
    bool InstallHooks(const Config& config);
}
