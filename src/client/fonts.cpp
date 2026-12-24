#include "fonts.h"

#include <windows.h>

#include <cstring>
#include <string>

#include "game/engine.h"
#include "log.h"

namespace coop::fonts
{
    namespace
    {
        constexpr const char* kFolder = "scripts\\MafiaCoop\\";
        constexpr int kInvalidHandle = -1;

        bool g_enabled = true;

        // rw_data.dll's: every file of the game and of the engine, packed or not, is opened with it
        using OpenFn = int(__stdcall*)(const char*, bool);
        OpenFn g_open = nullptr;

        // font0_cyr.tga .. font3_cyr.gmf
        bool IsRussianFont(const char* name)
        {
            return strlen(name) == 13 && _strnicmp(name, "font", 4) == 0 && name[4] >= '0' && name[4] <= '3' &&
                   _strnicmp(name + 5, "_cyr.", 5) == 0 && (_stricmp(name + 10, "tga") == 0 || _stricmp(name + 10, "gmf") == 0);
        }

        int __stdcall OpenHook(const char* path, bool packedFirst)
        {
            if (path)
            {
                const char* const slash = strrchr(path, '\\');
                const char* const name = slash ? slash + 1 : path;
                if (IsRussianFont(name))
                {
                    const int file = g_open((std::string(kFolder) + name).c_str(), false);
                    LOG("fonts: %s, %s", path, file == kInvalidHandle ? "the game's own" : "ours");
                    if (file != kInvalidHandle)
                        return file;
                }
            }
            return g_open(path, packedFirst);
        }

        bool Init()
        {
            if (!g_enabled)
                return true;
            const HMODULE data = GetModuleHandleA("rw_data.dll");
            const auto open = data ? reinterpret_cast<uintptr_t>(GetProcAddress(data, "_dtaOpen@8")) : 0;
            return open && game::Hook(open, &OpenHook, &g_open);
        }
    }

    void Enable(bool on)
    {
        g_enabled = on;
    }

    const Module kModule = {"fonts", Init, nullptr, nullptr, nullptr};
}
