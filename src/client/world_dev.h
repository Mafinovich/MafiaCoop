#pragma once

#include <string>

// Development: what of the world two games agree on. The words in MafiaCoop.dev / MafiaCoop.2.dev: `world` writes the
// cars, the dead, the weapons on the ground and the players to the log, in the same form in every game; `dent`, `boom`,
// `slay` and `drop` leave something for whoever comes later to find. `die` and `lost` kill our player, a word with "/"
// is a command of the chat.
namespace coop::world_dev
{
    void Command(const std::string& word);
}
