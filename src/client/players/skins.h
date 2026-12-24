#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "../module.h"

namespace MafiaSDK
{
    class C_Human;
}

// Who a player is, the same in every game. By their number at first: 1 Tommy, 2 Paulie, 3 Sam, 4 one of Salieri's men;
// on a walk they may choose another of the list ("/skin"). The puppets are made with the model, our own player changes into it.
namespace coop::skins
{
    const char* ModelOf(uint8_t id);
    uint32_t ColorOf(uint8_t id);  // 0xRRGGBB: their mark on the map and the radar, their lines in the chat

    void Follow(uint8_t id, MafiaSDK::C_Human* puppet);  // a player who has changed: their puppet too, once it can

    struct Skin
    {
        const char* model;
        const char* english;
        const char* russian;
        int group;
    };
    constexpr int kGroups = 5;
    const char* GroupName(int group);     // in the player's language, UTF-8
    const std::vector<Skin>& All();       // by groups; the numbers of "/skin" are their places here, from 1
    constexpr int kOwn = -1;
    void Choose(int index);               // ours: in All(), or kOwn, the one of our number
    int Chosen();
    const Skin& Default();                // the one of our number

    extern const Module kModule;

    // Dev: `look<model>`, e.g. lookSalMan03: our player in this model until the mission starts again, only in our game;
    // `skin<number>`: as "/skin"
    void DevCommand(const std::string& word);
}
