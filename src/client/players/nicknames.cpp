#include "nicknames.h"

#include <cmath>

#include "../game/engine.h"
#include "../log.h"
#include "../net/session.h"
#include "../notices.h"
#include "remote_players.h"

namespace coop::nicknames
{
    namespace
    {
        using game::Field;

        constexpr float kReach = 1.5f;       // m, from the engine's own point 0.8 m ahead of the player
        constexpr float kReachHeight = 1.5f; // m, the same as the engine's
        constexpr DWORD kShownMs = 4000;     // the message stays 5 s: pressing again does not fill the screen with it

        uint8_t g_shown = players::kNoPlayer;
        DWORD g_shownAt = 0;

        using CollectFn = void(__fastcall*)(void*, void*, const S_vector*, const S_vector*, void*, void*);
        CollectFn g_collect = nullptr;

        uint8_t PlayerAt(const S_vector& point)
        {
            uint8_t nearest = players::kNoPlayer;
            float best = kReach;
            for (uint8_t id = 0; id < net::kMaxPlayers; ++id)
            {
                S_vector position;
                if (!players::PuppetOf(id) || players::IsInCar(id) || !players::RemotePosition(id, position)
                    || std::fabs(position.y - point.y) > kReachHeight)
                    continue;
                const float distance = game::Distance2D(position, point);
                if (distance < best)
                {
                    best = distance;
                    nearest = id;
                }
            }
            return nearest;
        }

        void Show(uint8_t id)
        {
            const DWORD now = GetTickCount();
            if (id == g_shown && now - g_shownAt < kShownMs)
                return;
            g_shown = id;
            g_shownAt = now;
            const char* nick = players::NickOf(id);
            LOG_IF(Puppets, "nickname of player %u shown: \"%s\"", id, nick);
            notices::Show(nick);
        }

        // What the use key can do here, only our player asks. Nothing: then maybe somebody stands there.
        void __fastcall CollectHook(void* registry, void* edx, const S_vector* point, const S_vector* facing, void* found, void* sector)
        {
            g_collect(registry, edx, point, facing, found, sector);
            if (Field<uintptr_t>(found, 4) != Field<uintptr_t>(found, 8))  // std::vector: first, last
                return;
            const uint8_t id = PlayerAt(*point);
            if (id != players::kNoPlayer)
                Show(id);
        }

        bool Init() { return game::Hook(game::kUsingObjectsCollect, &CollectHook, &g_collect); }

        void OnPlayerLeft(uint8_t id)
        {
            if (id == g_shown)
                g_shown = players::kNoPlayer;  // the next player may get the same number
        }
    }

    const Module kModule = {"nicknames", Init, nullptr, nullptr, OnPlayerLeft};
}
