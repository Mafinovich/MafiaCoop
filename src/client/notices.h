#pragma once

#include <cstdint>
#include <string>

#include "module.h"

// What the player has to know about the session, in the game's own messages (bottom left, 5 s)
namespace coop::notices
{
    extern const Module kModule;

    // UTF-8 in; the game draws one byte a letter, in the Russian version code page 1251
    void Show(const char* text, uint32_t color = 0xFFFFFF);

    constexpr unsigned kGameCodePage = 1251;
    constexpr size_t kLineLength = 63;
    char Drawable(char letter);  // the game's letters have no "ё": it is "е"
    std::string ToGameText(const char* utf8);
    void ShowLine(const char* gameText, uint32_t color, float seconds);  // cut at kLineLength
}
