#pragma once

#include <string>

// The language of what the mod itself says in the game (notices, the chat's commands): Russian or English
namespace coop::language
{
    // MafiaCoop.ini [Text] Language or -lang (the launcher's own): ru, en; anything else: as Windows
    void Set(const std::string& name);
    void Set(bool russian);
    bool IsRussian();

    inline const char* Pick(const char* russian, const char* english) { return IsRussian() ? russian : english; }
}
