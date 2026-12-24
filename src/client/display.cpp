#include "display.h"

#include <Windows.h>
#include <MinHook.h>
#include <cstdint>

#include "log.h"

namespace coop::display
{
    namespace
    {
        constexpr uintptr_t kInitSystem = 0x005BF5A0;

        // The game's own settings, packed: WinMain fills them from the registry before InitSystem. Only those we touch
        constexpr uintptr_t kSettings = 0x00647EE4;
        constexpr uintptr_t kWidth = kSettings + 0x02, kHeight = kSettings + 0x06;  // int
        constexpr uintptr_t kFullscreen = kSettings + 0x15;                         // byte
        constexpr uintptr_t kStopsInBackground = kSettings + 0x1F;                  // byte: the game stands while another window is active

        using InitSystemFn = bool(__fastcall*)(HINSTANCE, bool*);

        InitSystemFn g_initSystem = nullptr;
        Config g_config;

        int32_t& Width() { return *reinterpret_cast<int32_t*>(kWidth); }
        int32_t& Height() { return *reinterpret_cast<int32_t*>(kHeight); }
        uint8_t& Fullscreen() { return *reinterpret_cast<uint8_t*>(kFullscreen); }
        uint8_t& StopsInBackground() { return *reinterpret_cast<uint8_t*>(kStopsInBackground); }

        bool __fastcall InitSystemHook(HINSTANCE instance, bool* profileSelectionClosed)
        {
            const int32_t width = Width(), height = Height();
            const uint8_t fullscreen = Fullscreen(), stops = StopsInBackground();

            StopsInBackground() = 0;
            if (g_config.windowed)
            {
                Fullscreen() = 0;
                Width() = g_config.width;
                Height() = g_config.height;
            }
            LOG("InitSystem: %dx%d %s, suspend when inactive off",
                Width(), Height(), Fullscreen() ? "fullscreen" : g_config.windowed && g_config.borderless ? "borderless" : "windowed");

            const bool ok = g_initSystem(instance, profileSelectionClosed);

            // The game writes its settings back to the registry on exit; keep the player's own there
            Width() = width;
            Height() = height;
            Fullscreen() = fullscreen;
            StopsInBackground() = stops;
            return ok;
        }
    }

    bool InstallHooks(const Config& config)
    {
        g_config = config;
        auto target = reinterpret_cast<void*>(kInitSystem);
        return MH_CreateHook(target, reinterpret_cast<void*>(&InitSystemHook), reinterpret_cast<void**>(&g_initSystem)) == MH_OK
            && MH_EnableHook(target) == MH_OK;
    }
}
