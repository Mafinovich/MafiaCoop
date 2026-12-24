#pragma once

#include "module.h"

// The game's profile the mod plays under, so that the player's own ones, their controls and saved games are left alone:
// made on the first start with modern controls and everything open.
namespace coop::profile
{
    extern const Module kModule;

    // Makes the profile if there is none yet and chooses it, in place of the profiles' menu
    void Select();
}
