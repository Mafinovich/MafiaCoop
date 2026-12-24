#include "dev_tools.h"

#include <cctype>
#include <cstring>
#include <fstream>

#include "game/engine.h"
#include "log.h"
#include "menus.h"
#include "net/session.h"
#include "players/map_marks.h"
#include "players/remote_players.h"
#include "players/skins.h"
#include "police.h"
#include "traffic/traffic.h"
#include "vehicles/bridges.h"
#include "vehicles/railways.h"
#include "view.h"
#include "world_dev.h"

namespace coop::dev
{
    namespace
    {
        constexpr S_GameItem kWeaponKit[] = {
            {4, 0, 0, 0},     // baseball bat
            {9, 7, 56, 0},    // Colt 1911
            {10, 50, 200, 0}, // Thompson 1928
            {11, 8, 40, 0},   // pump-action shotgun
            {5, 5, 0, 0},     // Molotov cocktails (the count is the loaded rounds)
            {15, 5, 0, 0},    // grenades
        };

        bool g_enabled = false;
        bool g_f5WasDown = false;
        bool g_f7WasDown = false;
        bool g_f8WasDown = false;

        bool OurWindowIsFocused()
        {
            DWORD pid = 0;
            GetWindowThreadProcessId(GetForegroundWindow(), &pid);
            return pid == GetCurrentProcessId();
        }

        bool Pressed(int key, bool& wasDown)
        {
            const bool down = (GetAsyncKeyState(key) & 0x8000) != 0;
            const bool pressed = down && !wasDown;
            wasDown = down;
            return pressed && OurWindowIsFocused();
        }

        // Host only: the police run there
        void ToggleWanted(void* player)
        {
            // They come in the police cars of traffic close by, and there may be none for minutes
            if (police::ToggleWanted(player))
                traffic::MakePoliceCar();
        }

        // The word in MafiaCoop.dev, a client's in MafiaCoop.2.dev, looked for four times a second
        std::string TakeCommand(float dt)
        {
            const char* const kFile = net::GetMode() == net::Mode::Client ? "MafiaCoop.2.dev" : "MafiaCoop.dev";
            static float wait = 0.0f;
            std::string command;
            if ((wait -= dt) > 0.0f)
                return command;
            wait = 0.25f;
            {
                std::ifstream file(kFile);
                file >> command;
            }
            if (!command.empty())
                DeleteFileA(kFile);
            return command;
        }

        void* g_lastCar = nullptr;

        // Readable C string at this address, or nullptr
        const char* AsString(uintptr_t address)
        {
            if (address < 0x10000 || IsBadReadPtr(reinterpret_cast<const void*>(address), 64))
                return nullptr;
            const char* text = reinterpret_cast<const char*>(address);
            int length = 0;
            while (length < 64 && text[length] && isprint(static_cast<unsigned char>(text[length])))
                ++length;
            return length >= 3 && length < 64 && text[length] == 0 ? text : nullptr;
        }

        void DescribeCar(void* car)
        {
            auto* frame = reinterpret_cast<MafiaSDK::C_Actor*>(car)->GetInterface()->entity.frame;
            const uintptr_t base = reinterpret_cast<uintptr_t>(frame);
            const char* name = frame ? AsString(*reinterpret_cast<uintptr_t*>(base + game::kFrameName)) : nullptr;
            const char* model = frame ? AsString(*reinterpret_cast<uintptr_t*>(base + game::kFrameModel)) : nullptr;
            LOG_IF(Cars, "dev: entered car \"%s\" (%s)", name ? name : "?", model ? model : "?");
        }

        void Tick(float dt)
        {
            if (!g_enabled)
                return;
            MafiaSDK::C_Player* player = game::LocalPlayer();
            if (player)
            {
                void* car = player->GetInterface()->humanObject.playersCar;
                if (car && car != g_lastCar)
                    DescribeCar(car);
                g_lastCar = car;
            }

            const bool f7 = Pressed(VK_F7, g_f7WasDown), f8 = Pressed(VK_F8, g_f8WasDown);
            const std::string command = player ? TakeCommand(dt) : std::string();
            if (command == "restart")
            {
                LOG("dev: the mission starts again");
                game::Field<int32_t>(game::Game(), game::kGameMissionEnd) = game::kMissionEndRetry;
            }
            if (player)
            {
                world_dev::Command(command);
                view::DevCommand(command);
                skins::DevCommand(command);
                map_marks::DevCommand(command);
                bridges::DevCommand(command);
                menus::DevCommand(command);
            }
            if (player && net::GetMode() == net::Mode::Host)
            {
                railways::DevCommand(command);
                // Shift: on the other player
                const bool shift = (GetAsyncKeyState(VK_SHIFT) & 0x8000) != 0;
                void* other = nullptr;
                for (uint8_t id = 0; id < net::kMaxPlayers && !other; ++id)
                    other = players::PuppetOf(id);
                const bool atOther = command == "gangsters2" || (f8 && shift);
                if (other && (command == "police2" || (f7 && shift)))
                    ToggleWanted(other);
                else if (f7 || command == "police")
                    ToggleWanted(player);
                if (atOther && other)
                    traffic::ProvokeGangsters(other);
                else if (f8 || command == "gangsters")
                    traffic::ProvokeGangsters(player);
            }

            const bool f5Down = (GetAsyncKeyState(VK_F5) & 0x8000) != 0;
            const bool pressed = f5Down && !g_f5WasDown;
            g_f5WasDown = f5Down;
            if (command != "kit" && (!pressed || !OurWindowIsFocused() || !player))
                return;

            // Replace rather than add: pressing F5 again must not fill the inventory with duplicates
            for (const S_GameItem& item : kWeaponKit)
                player->G_Inventory_RemoveWeapon(static_cast<short>(item.weaponId));
            for (const S_GameItem& item : kWeaponKit)
                player->G_Inventory_AddItem(item);
            LOG("dev: weapon kit given");
        }
    }

    void Enable(bool on)
    {
        g_enabled = on;
        if (on)
            LOG("dev: the tools are on");
    }

    bool Enabled() { return g_enabled; }

    // A key for the game's menus without the window in front: the word in MafiaCoop.key (a client's: MafiaCoop.2.key).
    // Asked for in every loop that reads keys, the menus' as well, where our ticks may not run.
    uint32_t TakeMenuKey()
    {
        static DWORD last = 0;
        const DWORD now = GetTickCount();
        if (!g_enabled || now - last < 500)
            return 0;
        last = now;
        const char* const file = net::GetMode() == net::Mode::Client ? "MafiaCoop.2.key" : "MafiaCoop.key";
        std::string word;
        std::ifstream(file) >> word;
        if (word.empty())
            return 0;
        DeleteFileA(file);
        LOG("dev: key %s", word.c_str());
        return word == "esc" ? 0x01 : word == "enter" ? 0x1C : word == "up" ? 0xC8 : word == "down" ? 0xD0 : word == "x" ? 0x2D : 0;  // DIK_*
    }

    const Module kModule = {"dev", nullptr, Tick, nullptr, nullptr};
}
