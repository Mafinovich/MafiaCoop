#pragma once

#include "module.h"

// The Russian version's fonts, better than the stock ones: font0..3_cyr.tga and .gmf in scripts\MafiaCoop, which the launcher
// puts there. The game gets them instead of its own, whose files stay as they are; without ours it takes its own.
namespace coop::fonts
{
    void Enable(bool on);  // [Text] Fonts, before the modules start
    extern const Module kModule;
}
