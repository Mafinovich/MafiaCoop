#pragma once

#include <cstdint>

#include "module.h"

// Drawing together with the game's own HUD, in its style: no fonts, frames or textures of ours
namespace coop::hud
{
    // Around the drawing of the HUD, every frame it is drawn. Register in a module's init.
    using Handler = void (*)();
    void OnDraw(Handler before, Handler after);

    struct Point
    {
        float x = 0.0f, y = 0.0f;
    };

    Point Origin();   // the HUD's left top corner, not the screen's on a wide one
    Point Size();     // from there to the right bottom one, in pixels
    Point Scale();    // pixels to a unit of the 800x600 the HUD was laid out for
    bool Shows(uint32_t parts);  // any of kHud* parts is on

    // The triangle the game marks us with on the city's map, dark around; `direction` on the screen, y down, any length
    void Arrow(const Point& at, const Point& direction, uint32_t color, float size = 1.0f);

    // In the letters of the console's lines, with a shadow: it may lie on the map. `at` in the HUD's 800x600
    void Text(const Point& at, const char* text, uint32_t color);

    extern const Module kModule;
}
