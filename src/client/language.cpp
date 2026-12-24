#include "language.h"

#include <Windows.h>

namespace coop::language
{
    namespace
    {
        bool g_russian = true;

        bool WindowsIsRussian()
        {
            const WORD primary = PRIMARYLANGID(GetUserDefaultUILanguage());
            return primary == LANG_RUSSIAN || primary == LANG_UKRAINIAN || primary == LANG_BELARUSIAN || primary == LANG_KAZAK;
        }
    }

    void Set(const std::string& name)
    {
        if (_stricmp(name.c_str(), "ru") == 0)
            g_russian = true;
        else if (_stricmp(name.c_str(), "en") == 0)
            g_russian = false;
        else
            g_russian = WindowsIsRussian();
    }

    void Set(bool russian) { g_russian = russian; }
    bool IsRussian() { return g_russian; }
}
