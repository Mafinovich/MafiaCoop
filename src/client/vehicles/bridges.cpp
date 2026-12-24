#include "bridges.h"

#include <algorithm>
#include <cmath>

#include "../log.h"
#include "../net/session.h"
#include "../players/remote_players.h"

namespace coop::bridges
{
    namespace
    {
        using game::Field;
        using game::LocalPlayer;

        constexpr int kSides = 2;
        constexpr uint8_t kNoBridge = 0xFF;
        void* g_bridges[kSides] = {};

        using RunFn = void(__fastcall*)(void*, void*, uint32_t);
        using DoneFn = void(__fastcall*)(void*, void*);
        using CarsOnFn = int(__fastcall*)(void*);
        RunFn g_ai = nullptr;
        RunFn g_update = nullptr;
        DoneFn g_gameDone = nullptr;
        CarsOnFn g_carsOn = nullptr;

        int& StateOf(void* bridge) { return Field<int>(bridge, game::kBridgeState); }
        int& TimerOf(void* bridge) { return Field<int>(bridge, game::kBridgeTimer); }
        uint32_t& CalledOf(int side) { return reinterpret_cast<uint32_t*>(game::kBridgeCalled)[side]; }

        // --- the host's word ---

        bool g_known = false;
        DWORD g_heardAt = 0;
        net::BridgesMsg g_host;
        constexpr DWORD kMaxAheadMs = 1500;  // how long it is carried on: a host that stopped its game is silent

        bool Follows() { return g_known && net::GetMode() == net::Mode::Client && net::IsActive(); }
        int Age() { return static_cast<int>(std::min(GetTickCount() - g_heardAt, kMaxAheadMs)); }

        DWORD g_sentAt = 0;
        int g_sentStates[kSides] = {-1, -1};
        constexpr DWORD kSendMs = 1000;

        void SendStates()
        {
            const DWORD now = GetTickCount();
            bool any = false, turned = false;
            net::BridgesMsg msg;
            for (int side = 0; side < kSides; ++side)
            {
                void* bridge = At(side);
                const int state = bridge ? StateOf(bridge) : -1;
                turned |= state != g_sentStates[side];
                g_sentStates[side] = state;
                if (!bridge)
                    continue;
                any = true;
                msg.bridges[side].state = static_cast<uint8_t>(state);
                msg.bridges[side].timer = TimerOf(bridge);
            }
            if (!any || (!turned && now - g_sentAt < kSendMs))
                return;
            g_sentAt = now;
            for (int i = 0; At(1) && i < game::kSteamerCount; ++i)
            {
                const void* ship = Steamer(i);
                msg.steamers[i].route = static_cast<uint8_t>(Field<int>(ship, game::kSteamerRoute));
                msg.steamers[i].segment = static_cast<uint8_t>(Field<int>(ship, game::kSteamerSegment));
                msg.steamers[i].fraction = Field<float>(ship, game::kSteamerFraction);
                msg.steamers[i].speed = Field<float>(ship, game::kSteamerSpeed);
            }
            net::Send(msg);
        }

        void OnBridges(const net::BridgesMsg& msg)
        {
            S_vector host;
            if (net::GetMode() != net::Mode::Client || msg.id != net::kHostId || !players::RemotePosition(net::kHostId, host))
                return;
            for (const auto& ship : msg.steamers)
                if (ship.route > 3 || ship.segment >= game::kSteamerSegments)
                    return;
            g_known = true;
            g_heardAt = GetTickCount();
            g_host = msg;
        }

        // --- a client's bridge ---

        // Into the next state at once, the engine's own way: its sounds, lamps and barriers come with it
        void NextState(void* bridge, int side)
        {
            switch (StateOf(bridge))
            {
            case game::kBridgeDown:
                CalledOf(side) = 1;
                break;
            case game::kBridgeRings:  // ...until the bell is over
                if (void* sound = Field<void*>(bridge, game::kBridgeSound))
                    reinterpret_cast<void(__stdcall*)(void*, int)>((*static_cast<void***>(sound))[0x24 / 4])(sound, 0);
                break;
            default:
                TimerOf(bridge) = -1;
            }
            g_ai(bridge, nullptr, 0);
            CalledOf(side) = 0;
        }

        constexpr int kSnapMs = 1000, kCatchUpMs = 500;

        void FollowHost(void* bridge, int side, uint32_t ms)
        {
            const auto& host = g_host.bridges[side];
            // What would start or keep it by itself; the steamers' horns still need the calls
            const uint32_t called = CalledOf(side);
            const uint8_t shutDown = Field<uint8_t>(bridge, game::kBridgeShutDown);
            CalledOf(side) = 0;
            Field<uint8_t>(bridge, game::kBridgeShutDown) = 0;
            Field<uint32_t>(bridge, game::kBridgeDelay) = 0;

            // A step a state, for whoever joins late too
            for (int i = 0; i <= game::kBridgeSinks && StateOf(bridge) != host.state; ++i)
            {
                const int before = StateOf(bridge);
                NextState(bridge, side);
                if (StateOf(bridge) == before)
                    break;
            }

            const int state = StateOf(bridge);
            if (state == host.state && state != game::kBridgeRings)  // that one ends with the host's bell
            {
                int step = static_cast<int>(ms);
                if (state != game::kBridgeDown)
                {
                    // A little faster or slower until the time left is the host's; the host is the first to go on
                    int& timer = TimerOf(bridge);
                    const int late = timer - (host.timer - Age());
                    if (std::abs(late) > kSnapMs)
                        timer -= late;
                    else
                        step = static_cast<int>(std::lround(step * std::clamp(1.0f + late / static_cast<float>(kCatchUpMs), 0.0f, 3.0f)));
                    timer = std::max(timer, step + 1);
                }
                g_ai(bridge, nullptr, step);
            }
            Field<uint8_t>(bridge, game::kBridgeShutDown) = shutDown;
            CalledOf(side) = called;
        }

        void __fastcall AIHook(void* bridge, void*, uint32_t ms)
        {
            const int side = Field<int>(bridge, game::kBridgeSide);
            if (side == 0 || side == 1)
            {
                g_bridges[side] = bridge;
                if (Follows() && g_host.bridges[side].state <= game::kBridgeSinks)
                    return FollowHost(bridge, side, ms);
            }
            g_ai(bridge, nullptr, ms);
        }

        // The host's bridge has waited for its cars already
        int __fastcall CarsOnHook(void* bridge) { return Follows() ? 0 : g_carsOn(bridge); }

        // --- a client's steamers ---

        constexpr float kShipJump = 20.0f;      // m
        constexpr float kShipCatchUp = 1.5f;    // s
        constexpr float kShipMaxSpeed = 10.0f;  // m/s, twice its own

        void SteerSteamer(int index, uint32_t ms)
        {
            const auto& host = g_host.steamers[index];
            void* ship = Steamer(index);
            int& route = Field<int>(ship, game::kSteamerRoute);
            int& segment = Field<int>(ship, game::kSteamerSegment);
            float& fraction = Field<float>(ship, game::kSteamerFraction);
            float& speed = Field<float>(ship, game::kSteamerSpeed);

            const float wanted = Travelled(host.route, host.segment, host.fraction) + host.speed * Age() / 1000.0f;
            float behind = wanted - Travelled(route, segment, fraction);
            if (route != host.route || std::fabs(behind) > kShipJump)
            {
                route = host.route;
                segment = host.segment;
                Field<int>(ship, game::kSteamerLastSegment) = host.segment;
                fraction = host.fraction;
                behind = 0.0f;
            }
            speed = std::clamp(host.speed + behind / kShipCatchUp, 0.0f, kShipMaxSpeed);
            // Where its route ends the engine draws another one: that is for the host to do
            if (Travelled(route, segment, fraction) + speed * ms / 1000.0f > RouteLength(route) - 0.1f)
                speed = 0.0f;
        }

        void __fastcall UpdateHook(void* bridge, void*, uint32_t ms)
        {
            if (Field<int>(bridge, game::kBridgeSide) == 1 && Follows() && g_host.bridges[1].state != kNoBridge)
                for (int i = 0; i < game::kSteamerCount; ++i)
                    SteerSteamer(i, ms);
            g_update(bridge, nullptr, ms);
        }

        void __fastcall GameDoneHook(void* bridge, void*)
        {
            for (void*& known : g_bridges)
                if (known == bridge)
                    known = nullptr;
            g_gameDone(bridge, nullptr);
        }

        bool Init()
        {
            net::On<net::BridgesMsg>(OnBridges);
            return game::Hook(game::kBridgeAI, &AIHook, &g_ai) && game::Hook(game::kBridgeUpdate, &UpdateHook, &g_update)
                && game::Hook(game::kBridgeCarsOn, &CarsOnHook, &g_carsOn) && game::Hook(game::kBridgeGameDone, &GameDoneHook, &g_gameDone);
        }

        void Tick(float)
        {
            S_vector host;
            if (net::GetMode() == net::Mode::Host && net::IsActive())
                SendStates();
            else if (net::GetMode() == net::Mode::Client && !players::RemotePosition(net::kHostId, host))
                g_known = false;  // the host is in another mission or in none: ours run by themselves
        }

        void OnMissionLoaded()
        {
            g_known = false;
            g_sentAt = 0;
        }
    }

    void* At(int side) { return LocalPlayer() ? g_bridges[side] : nullptr; }

    void* Steamer(int index) { return reinterpret_cast<void*>(game::kSteamers + index * game::kSteamerSize); }

    float Travelled(int route, int segment, float fraction)
    {
        const auto* lengths = reinterpret_cast<const float*>(game::kSteamerLengths) + route * game::kSteamerPoints;
        float way = fraction * lengths[segment];
        for (int i = 0; i < segment; ++i)
            way += lengths[i];
        return way;
    }

    float RouteLength(int route) { return Travelled(route, game::kSteamerSegments - 1, 1.0f); }

    const Module kModule = {"bridges", Init, Tick, OnMissionLoaded, nullptr};
}
