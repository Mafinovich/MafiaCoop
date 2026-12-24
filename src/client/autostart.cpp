#include "autostart.h"

#include <string>

#include "game/engine.h"
#include "log.h"
#include "net/session.h"
#include "profile.h"

namespace coop::autostart
{
    namespace
    {
        // The main menu's choices (mafia-re, E_MAINMENU_RESULT)
        struct MenuChoice { const char* mission; uint32_t choice; };
        constexpr MenuChoice kMenuChoices[] = {{"freeitaly", 0x1C}, {"freeride", 0x1D}, {"freeridenoc", 0x1E},
            {"freekrajina", 0x1F}, {"freekrajinanoc", 0x20}};
        constexpr const char* kWhereTheHostIs = "host";
        constexpr const char* kLetTheHostChoose = "menu";
        constexpr uint32_t kAskHostMs = 8000;  // the launcher has just heard from it

        net::Config g_net;
        std::string g_mission;  // empty: nothing to start (any more)
        void (*g_startNetwork)() = nullptr;

        uint32_t ChoiceOf(const std::string& mission)
        {
            for (const MenuChoice& entry : kMenuChoices)
                if (mission == entry.mission)
                    return entry.choice;
            LOG("autostart: no such mission as \"%s\"", mission.c_str());
            return 0;
        }

        net::RideChoice& Ride() { return *reinterpret_cast<net::RideChoice*>(game::kFreeRide); }

        // 0: we do not know, the menu opens
        uint32_t AskHostWhere()
        {
            net::HostInfo info;
            if (!net::AskHost(g_net, kAskHostMs, info))
            {
                LOG("autostart: %s:%u does not say where it is", g_net.address.c_str(), g_net.port);
                return 0;
            }
            LOG("autostart: \"%s\" is in \"%s\", %u of %u players", info.nick, info.place, info.players, info.maxPlayers);
            Ride() = info.ride;
            return ChoiceOf(info.place);
        }

        using PlayLogoFn = bool(__fastcall*)(const char*, void*, float, float);
        PlayLogoFn g_playLogo = nullptr;

        bool __fastcall PlayLogoHook(const char* name, void* edx, float width, float height)
        {
            return g_mission.empty() ? g_playLogo(name, edx, width, height) : false;
        }

        // The main menu is up: on to its free ride, as if clicked. After a tick, where the menu's own clicks are done.
        bool g_openFreeRide = false;
        using MenuTickFn = int(__fastcall*)(void*, void*, int, int, int, uint32_t, uint32_t, uint32_t, uint32_t);
        MenuTickFn g_menuTick = nullptr;

        int __fastcall MenuTickHook(void* menu, void* edx, int x, int y, int z, uint32_t buttons, uint32_t key, uint32_t shift, uint32_t time)
        {
            const bool open = g_openFreeRide && game::Field<uintptr_t>(menu, 0) == game::kMainMenuVtable;
            const int result = g_menuTick(menu, edx, x, y, z, buttons, key, shift, time);
            if (open)
            {
                g_openFreeRide = false;
                reinterpret_cast<int(__fastcall*)(void*, void*, uint32_t)>(game::kMainMenuClick)(menu, nullptr, game::kMainMenuFreeRide);
                LOG("autostart: the free ride's menu");
            }
            return result;
        }

        bool Init()
        {
            return game::Hook(game::kMenuTick, &MenuTickHook, &g_menuTick) && game::Hook(game::kPlayLogo, &PlayLogoHook, &g_playLogo);
        }
    }

    void Set(const Config& config, void (*startNetwork)())
    {
        g_net = config.net;
        g_mission = config.autostart;
        g_startNetwork = startNetwork;
    }

    bool AnswerMenu(const void* menu, uint32_t& choice)
    {
        if (g_mission.empty() || !menu)
            return false;
        const auto vtable = game::Field<uintptr_t>(menu, 0);
        if (vtable == game::kProfileMenuVtable)
        {
            profile::Select();
            choice = game::kProfileChosen;
            return true;
        }
        if (vtable != game::kMainMenuVtable)
            return false;
        if (g_net.mode == net::Mode::Host)
            g_startNetwork();
        if (g_mission == kLetTheHostChoose)
        {
            g_mission.clear();
            g_openFreeRide = true;
            return false;
        }
        const uint32_t chosen = g_mission == kWhereTheHostIs ? AskHostWhere() : ChoiceOf(g_mission);
        g_mission.clear();
        if (!chosen)
            return false;
        // The menu object itself is a few dozen bytes, left where it is: only running it destroys it
        LOG("autostart: menu choice %u", chosen);
        choice = chosen;
        return true;
    }

    void MainMenuOpens()
    {
        if (g_net.mode == net::Mode::Host)
            net::SetPlace("", {});
    }

    void MainMenuAnswered(uint32_t choice)
    {
        if (g_net.mode != net::Mode::Host)
            return;
        for (const MenuChoice& entry : kMenuChoices)
            if (choice == entry.choice)
                net::SetPlace(entry.mission, Ride());
    }

    const Module kModule = {"autostart", Init, nullptr, nullptr, nullptr};
}
