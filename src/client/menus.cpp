#include "menus.h"

#include <algorithm>
#include <intrin.h>

#include "autostart.h"
#include "game/engine.h"
#include "log.h"
#include "net/session.h"

namespace coop::menus
{
    namespace
    {
        bool g_live = false;

        using ExecuteMenuFn = uint32_t(__fastcall*)(void*, int, int);
        ExecuteMenuFn g_executeMenu = nullptr;
        using PauseSoundsFn = int(__fastcall*)(void*, void*);
        PauseSoundsFn g_pauseSounds = nullptr;

        using MissionTickFn = void(__fastcall*)(void*, void*, int);
        MissionTickFn g_missionTick = nullptr;

        // The game's std::vector of items (16 bytes each)
        struct Items
        {
            uint32_t allocator;
            char *first, *last, *end;
            bool Empty() const { return first == last; }
        };
        Items g_dropped = {};
        void* g_inventory = nullptr;     // its menu, waiting for the end of the world's tick
        bool g_inventoryOpen = false;
        MafiaSDK::C_Player* g_owner = nullptr;

        // The menu's loop does not read the bound controls: they would stay as they were when it opened, and the
        // player walk on. The game loop empties them the same way while a console command is typed.
        // The inventory's loop does read them, for its own key to close it: that key's state is left alone, else holding it
        // would count as pressed anew every frame.
        void ReleaseControls()
        {
            using GetInputStateFn = int(__fastcall*)(void*, void*, float**, bool);
            for (const bool pressedOnly : {false, true})
            {
                float* actions = nullptr;
                const int count = reinterpret_cast<GetInputStateFn>(game::kInputGetState)(reinterpret_cast<void*>(game::kInput),
                    nullptr, &actions, pressedOnly);
                for (int i = 0; actions && i < count; ++i)
                    if (pressedOnly || i != game::kControlInventory)
                        actions[i] = 0.0f;
            }
        }

        // What the game loop does besides the mission's tick: the city around a passenger on the move
        void StreamCity()
        {
            auto* cache = reinterpret_cast<void*>(game::kCityCache);
            static DWORD last = 0;
            const DWORD now = GetTickCount();
            const DWORD passed = std::min<DWORD>(now - last, 249);  // the engine's longest frame
            last = now;
            if (game::Field<uint8_t>(cache, game::kCityCacheOn))
                reinterpret_cast<void(__fastcall*)(void*, void*, int)>(game::kCityCacheTick)(cache, nullptr, passed);
        }

        uint32_t RunOverLiveWorld(void* menu, int unknown)
        {
            LOG("%s: the world goes on", g_inventoryOpen ? "inventory" : "pause menu");
            const bool drove = game::CarOf(game::LocalPlayer()) != nullptr;
            ReleaseControls();
            g_live = true;
            const uint32_t choice = g_executeMenu(menu, true, unknown);
            g_live = false;
            LOG("%s closed: %d", g_inventoryOpen ? "inventory" : "pause menu", static_cast<int>(choice));
            // The game put the HUD back as it was; we may have been pulled out of the car since
            if (drove && game::LocalPlayer() && !game::CarOf(game::LocalPlayer()))
                game::Field<uint32_t>(reinterpret_cast<void*>(game::kHud), game::kHudShown) &= ~game::kHudDriving;
            return choice;
        }

        bool MayHoldInventory()
        {
            MafiaSDK::C_Player* const player = game::LocalPlayer();
            if (!player || player != g_owner)
                return false;
            const auto& human = player->GetInterface()->humanObject;
            return human.health > 0.0f && !human.carLeavingOrEntering && !game::Field<uint8_t>(player, game::kPlayerControlsLocked);
        }

        // The game opens the inventory in the middle of the player's own tick, where the world cannot go on. The menu is kept
        // and its caller told that nothing was chosen; it opens once the world's tick is over, as the pause menu does.
        bool KeepInventory(void* menu)
        {
            MafiaSDK::C_Player* const player = game::LocalPlayer();
            if (!player || game::Field<uintptr_t>(menu, game::kInventoryMenuOf) != reinterpret_cast<uintptr_t>(player) + game::kInventory)
                return false;
            if (g_inventory)
                reinterpret_cast<void(__fastcall*)(void*)>(game::kMenuDestroy)(g_inventory);
            g_dropped = {};
            game::Field<Items*>(menu, game::kInventoryMenuDropped) = &g_dropped;
            g_inventory = menu;
            g_owner = player;
            return true;
        }

        void OpenInventory()
        {
            void* const menu = g_inventory;
            g_inventory = nullptr;
            if (!MayHoldInventory())
            {
                reinterpret_cast<void(__fastcall*)(void*)>(game::kMenuDestroy)(menu);
                return;
            }
            const uint16_t before = game::Field<uint16_t>(g_owner, game::kHumanItemInHand);
            g_inventoryOpen = true;
            RunOverLiveWorld(menu, true);
            g_inventoryOpen = false;

            // What its caller does with the choice
            if (MayHoldInventory())
            {
                auto* const human = reinterpret_cast<MafiaSDK::C_Human*>(g_owner);
                if (game::Field<void*>(human, game::kHumanCar))
                {
                    human->ChangeWeaponModel();
                    if (game::Field<uint8_t>(human, game::kHumanAiming))
                        reinterpret_cast<void(__thiscall*)(void*, bool)>(game::kHumanDoAimed)(human, false);
                }
                else
                {
                    if (game::Field<uint16_t>(human, game::kHumanItemInHand) != before)
                        human->Do_ChangeWeapon(0, !g_dropped.Empty());
                    if (!g_dropped.Empty())  // in a car it is just gone, as in the original
                        reinterpret_cast<bool(__thiscall*)(void*, Items*)>(game::kHumanDropOutItems)(human, &g_dropped);
                }
                if (game::Field<uint16_t>(human, game::kHumanItemInHand) != before)  // the caller has named the old one already
                    reinterpret_cast<void(__fastcall*)(void*)>(game::kPlayerShowWeapon)(human);
            }
            if (g_dropped.first)
                reinterpret_cast<void(__cdecl*)(void*)>(game::kGameDelete)(g_dropped.first);
            g_dropped = {};
        }

        bool g_pressKey = false;  // DevCommand

        void __fastcall MissionTickHook(void* mission, void* edx, int ms)
        {
            if (g_pressKey && !g_live)
            {
                float* pressed = nullptr;
                const int count = reinterpret_cast<int(__fastcall*)(void*, void*, float**, bool)>(game::kInputGetState)(
                    reinterpret_cast<void*>(game::kInput), nullptr, &pressed, true);
                if (pressed && count > game::kControlInventory)
                    pressed[game::kControlInventory] = 1.0f;
                g_pressKey = false;
            }
            if (g_inventoryOpen)
            {
                ReleaseControls();  // its loop has just read them, and our player is about to
                if (!MayHoldInventory())
                    *reinterpret_cast<uint32_t*>(game::kMenuResult) = ~0u;  // dead, pulled out of the car: it closes
            }
            g_missionTick(mission, edx, ms);
            if (g_inventory && !g_live)
                OpenInventory();
        }

        // A menu out of the world's tick (the mission failed) while the pause menu is open: it takes its place
        uint32_t RunInside(void* menu, int tickMission, int unknown)
        {
            auto& active = *reinterpret_cast<void**>(game::kActiveMenu);
            void* const pause = active;
            const uint32_t choice = g_executeMenu(menu, tickMission, unknown);
            active = pause;  // cleared by now, and the pause menu's loop is not through with it
            *reinterpret_cast<uint32_t*>(game::kMenuResult) = game::kPauseMenuContinue;
            LOG("a menu over the pause menu, answered %u: both close", choice);
            return choice;
        }

        uint32_t __fastcall ExecuteMenuHook(void* menu, int tickMission, int unknown)
        {
            tickMission &= 0xFF;  // a bool in dl
            uint32_t choice = 0;
            if (autostart::AnswerMenu(menu, choice))
                return choice;
            if (g_live)
                return RunInside(menu, tickMission, unknown);
            if (menu && game::Field<uintptr_t>(menu, 0) == game::kPauseMenuVtable && net::IsActive() && game::LocalPlayer())
                return RunOverLiveWorld(menu, unknown);
            if (menu && game::Field<uintptr_t>(menu, 0) == game::kInventoryMenuVtable && net::IsActive() && KeepInventory(menu))
                return 0;
            const bool mainMenu = menu && game::Field<uintptr_t>(menu, 0) == game::kMainMenuVtable;
            if (mainMenu)
                autostart::MainMenuOpens();
            choice = g_executeMenu(menu, tickMission, unknown);
            if (mainMenu)
                autostart::MainMenuAnswered(choice);
            return choice;
        }

        // Before the pause menu the game notes the sounds playing and stops them, and starts the same ones after it.
        // In a living world they may be deleted by then, and it needs its sounds anyway.
        int __fastcall PauseSoundsHook(void* game, void* edx)
        {
            if (net::IsActive() && game::LocalPlayer() && reinterpret_cast<uintptr_t>(_ReturnAddress()) == game::kPauseMenuSoundsReturn)
                return 0;
            return g_pauseSounds(game, edx);
        }

        bool Init()
        {
            return game::Hook(game::kExecuteMenu, &ExecuteMenuHook, &g_executeMenu)
                && game::Hook(game::kMissionTick, &MissionTickHook, &g_missionTick)
                && game::Hook(game::kPauseSounds, &PauseSoundsHook, &g_pauseSounds);
        }

        void Tick(float)
        {
            if (!g_live)
                return;
            ReleaseControls();
            StreamCity();
        }
    }

    void DevCommand(const std::string& word)
    {
        if (word == "inventory")
            g_pressKey = true;
    }

    bool OverLiveWorld()
    {
        return g_live;
    }

    const Module kModule = {"menus", Init, Tick, nullptr, nullptr};
}
