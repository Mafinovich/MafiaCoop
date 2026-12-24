#pragma once

#include <string>

#include "display.h"
#include "net/session.h"
#include "view.h"

namespace coop
{
    struct Config
    {
        display::Config display;
        net::Config net;
        float trafficCars = 2.5f;   // [Traffic] Cars: how many times the stock number of traffic cars (host)
        float pedestrians = 2.5f;   // [Traffic] Pedestrians: likewise for pedestrians
        view::Config view;
        bool fonts = true;          // [Text] Fonts: our Russian fonts instead of the game's (fonts.h)
        std::string chatKey = "Enter";  // [Chat] Key (chat.h)
        std::string language = "auto";  // [Text] Language: ru, en or auto (language.h)
        bool devTools = false;      // [Dev] Tools: the development hotkeys and words (dev_tools.h)
        std::string autostart;      // the mission to start without the main menu; a client's "host": the host's
    };

    // MafiaCoop.ini [Log]: which diagnostic categories go to the log (log::Category)
    void LoadLogCategories();

    // MafiaCoop.ini next to Game.exe, then command-line overrides
    // (so a launcher, or two test windows from one folder, can pick different roles):
    //   -coop host | -coop client | -coop off
    //   -connect <address>   -port <port>   -nick <name>   -password <word>
    //   -fullscreen 0|1   -size <width>x<height>   (a window, or over the whole monitor; instead of [Display])
    //   -mode walk | -mode story   (the host's: how many may join)
    //   -autostart freeitaly|freeride|freeridenoc|freekrajina|freekrajinanoc   (a walk or a ride, past the menu)
    //   -autostart menu   (the host's: the game's own choice of the place, the car and the traffic opens)
    //   -autostart host   (a client: wherever the host is)
    //   -lang ru | -lang en   (what the mod says; instead of [Text] Language)
    //   -background 1   (the window does not come to the front by itself)
    Config LoadConfig();
}
