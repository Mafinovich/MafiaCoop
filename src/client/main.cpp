// The only translation unit that compiles the mafia-sdk function bodies
#define MAFIA_SDK_IMPLEMENTATION
#include <string> // the SDK uses std::string without including it
#include <MafiaSDK/MafiaSDK.h>
#include <MinHook.h>

#include "arms.h"
#include "autostart.h"
#include "chat.h"
#include "combat.h"
#include "commands.h"
#include "config.h"
#include "dev_tools.h"
#include "entities/entities.h"
#include "display.h"
#include "events.h"
#include "fonts.h"
#include "game_version.h"
#include "gunfire.h"
#include "hud.h"
#include "language.h"
#include "log.h"
#include "menus.h"
#include "module.h"
#include "multi_instance.h"
#include "net/session.h"
#include "notices.h"
#include "players/nicknames.h"
#include "players/map_marks.h"
#include "players/remote_players.h"
#include "players/roster.h"
#include "players/skins.h"
#include "players/throwables.h"
#include "players/weapon_drops.h"
#include "police.h"
#include "profile.h"
#include "respawn.h"
#include "traffic/ai_humans.h"
#include "traffic/pedestrians.h"
#include "traffic/population_diag.h"
#include "traffic/traffic.h"
#include "vehicles/bridges.h"
#include "vehicles/car_damage.h"
#include "vehicles/car_snapshot.h"
#include "vehicles/railways.h"
#include "vehicles/remote_cars.h"
#include "vehicles/start_place.h"
#include "version.h"
#include "view.h"
#include "window.h"

namespace
{
    // Every feature of the mod; each step runs over them in this order
    const coop::Module* const kModules[] = {
        &coop::start_place::kModule,  // before the players: they send our state
        &coop::players::kModule,
        &coop::skins::kModule,
        &coop::hud::kModule,
        &coop::map_marks::kModule,
        &coop::chat::kModule,
        &coop::commands::kModule,
        &coop::roster::kModule,
        &coop::events::kModule,
        &coop::nicknames::kModule,
        &coop::notices::kModule,
        &coop::weapon_drops::kModule,
        &coop::throwables::kModule,
        &coop::vehicles::kModule,
        &coop::railways::kModule,
        &coop::railways::kDevModule,
        &coop::bridges::kModule,
        &coop::bridges::kDevModule,
        &coop::combat::kModule,
        &coop::gunfire::kModule,
        &coop::arms::kModule,
        &coop::car_damage::kModule,
        &coop::vehicles::kSnapshotModule,
        &coop::entities::kModule,
        &coop::traffic::kModule,
        &coop::traffic::kPedestriansModule,
        &coop::traffic::kAiHumansModule,
        &coop::police::kModule,
        &coop::respawn::kModule,
        &coop::menus::kModule,
        &coop::view::kModule,
        &coop::fonts::kModule,
        &coop::autostart::kModule,
        &coop::profile::kModule,
        &coop::dev::kModule,
        &coop::traffic::kDiagnosticsModule,
    };

    LARGE_INTEGER g_frequency;
    LARGE_INTEGER g_lastTick;

    coop::Config g_config;
    bool g_netStarted = false;

    // Winsock must not be initialized under the loader lock, so the network starts on the first frame. A host's a
    // little earlier, before the city loads: whoever asks what we play gets an answer meanwhile.
    void StartNetwork()
    {
        if (g_netStarted)
            return;
        g_netStarted = true;
        if (!coop::net::Start(g_config.net))
            LOG("network did not start");
    }

    float FrameDelta()
    {
        LARGE_INTEGER now;
        QueryPerformanceCounter(&now);
        const float dt = g_lastTick.QuadPart ? float(now.QuadPart - g_lastTick.QuadPart) / float(g_frequency.QuadPart) : 0.0f;
        g_lastTick = now;
        return dt > 0.25f ? 0.25f : dt;  // after loads and stalls don't jump
    }

    // Runs inside the game's own frame, so touching game objects here is safe
    void OnGameTick()
    {
        StartNetwork();

        const float dt = FrameDelta();
        coop::net::Poll();
        for (const coop::Module* module : kModules)
            if (module->tick)
                module->tick(dt);
    }

    void OnGameInit()
    {
        LOG("mission loaded: %s", MafiaSDK::GetCurrentMissionName());
        for (const coop::Module* module : kModules)
            if (module->onMissionLoaded)
                module->onMissionLoaded();
    }

    void Init()
    {
        coop::log::Open();
        LOG("MafiaCoop " MAFIACOOP_VERSION " by mafinovich, client loaded");

        if (!coop::IsSupportedGameBuild())
        {
            LOG("Unsupported Game.exe build, the mod stays disabled (need Steam 1.2)");
            return;
        }

        if (MH_Initialize() != MH_OK)
        {
            LOG("MinHook init failed");
            return;
        }

        g_config = coop::LoadConfig();
        coop::LoadLogCategories();
        coop::autostart::Set(g_config, StartNetwork);
        coop::traffic::SetDensity(g_config.trafficCars, g_config.pedestrians);
        coop::view::Set(g_config.view);
        coop::fonts::Enable(g_config.fonts);
        coop::language::Set(g_config.language);
        coop::chat::SetKey(g_config.chatKey);
        coop::dev::Enable(g_config.devTools);
        QueryPerformanceFrequency(&g_frequency);

        if (!coop::display::InstallHooks(g_config.display))
            LOG("display hooks failed");
        if (!coop::window::InstallHooks(g_config.display))
            LOG("window hooks failed");
        if (!coop::multi_instance::InstallHooks())
            LOG("multi-instance hook failed");

        for (const coop::Module* module : kModules)
            if (module->init && !module->init())
                LOG("%s: hooks failed", module->name);
        coop::net::OnPlayerLeft([](uint8_t id) {
            for (const coop::Module* module : kModules)
                if (module->onPlayerLeft)
                    module->onPlayerLeft(id);
        });

        MafiaSDK::C_Game_Hooks::HookOnGameInit(OnGameInit);
        MafiaSDK::C_Game_Hooks::HookOnGameTick(OnGameTick);
        LOG("hooks installed");
    }
}

BOOL APIENTRY DllMain(HMODULE module, DWORD reason, LPVOID)
{
    if (reason == DLL_PROCESS_ATTACH)
    {
        DisableThreadLibraryCalls(module);
        Init();
    }
    else if (reason == DLL_PROCESS_DETACH)
    {
        coop::log::Close();
    }
    return TRUE;
}
