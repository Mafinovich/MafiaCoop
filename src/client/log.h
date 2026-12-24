#pragma once

namespace coop::log
{
    // Opens MafiaCoop.log next to Game.exe (truncates the previous session)
    void Open();
    void Close();

    void Write(const char* fmt, ...);

    // Diagnostics that are noisy or only matter while working on one thing; each is switched on in
    // MafiaCoop.ini [Log] (all off by default). Events worth knowing about always go to LOG.
    enum class Category
    {
        Puppets,  // periodic status of every puppet, weapon switches, reloads
        Cars,     // seats, get in / get out, replicas
        Damage,   // every hit taken, given and replayed
        Traffic,  // every traffic car and pedestrian appearing and vanishing, population summary
        Net,      // network traffic details
        Weapons,  // weapons dropped and picked up, the fists stance of players and puppets
        Shots,    // every bullet made and what it hits, what the AI humans hold and aim at
        Police,   // the police's records of the players
        Rails,    // trams and metro trains, who rides in them
        Bridges,  // the drawbridges and the steamers that open them
        View,     // frame rate and memory every 5 s
        Count
    };

    void Enable(Category category, bool enabled);
    bool Enabled(Category category);
}

#define LOG(...) ::coop::log::Write(__VA_ARGS__)
#define LOG_IF(category, ...)                                                \
    do                                                                       \
    {                                                                        \
        if (::coop::log::Enabled(::coop::log::Category::category))           \
            ::coop::log::Write(__VA_ARGS__);                                 \
    } while (0)
