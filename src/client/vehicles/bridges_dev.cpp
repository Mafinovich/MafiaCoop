#include "bridges.h"

#include "../log.h"
#include "../net/session.h"
#include "../players/remote_players.h"
#include "car_motion.h"

namespace coop::bridges
{
    namespace
    {
        using game::Field;
        using game::LocalPlayer;

        const S_vector& PlaceOf(const void* frame) { return *reinterpret_cast<const S_vector*>(&Field<float>(frame, game::kFrameMatrix + 0x30)); }

        // --- diagnostics: the same moment's lines of two logs are to be compared ---

        int g_lastState[2] = {-1, -1};
        DWORD g_lastLog = 0;

        // Where this game draws the players that are at a bridge
        void LogPlayers()
        {
            const auto log = [](const char* who, int id, MafiaSDK::C_Human* human) {
                const S_vector& at = PlaceOf(human->GetInterface()->entity.frame);
                for (int side = 0; side < 2; ++side)
                    if (void* bridge = At(side); bridge && game::Distance2D(at, PlaceOf(Field<void*>(bridge, game::kActorFrame))) < 120.0f)
                    {
                        auto* car = game::CarOf(human);
                        const S_vector wheels = car ? PlaceOf(car->GetInterface()->entity.frame) : S_vector{};
                        LOG("at bridge %d: %s %d (%.2f, %.2f, %.2f) car %d (%.2f, %.2f, %.2f) health %.0f", side, who, id, at.x, at.y, at.z,
                            car != nullptr, wheels.x, wheels.y, wheels.z, human->GetInterface()->health);
                    }
            };
            log("we", net::LocalId(), reinterpret_cast<MafiaSDK::C_Human*>(LocalPlayer()));
            for (uint8_t id = 0; id < net::kMaxPlayers; ++id)
                if (auto* puppet = static_cast<MafiaSDK::C_Human*>(players::PuppetOf(id)))
                    log("puppet", id, puppet);
        }

        void Diagnose()
        {
            if (!log::Enabled(log::Category::Bridges))
                return;
            const DWORD now = GetTickCount();
            const bool all = now - g_lastLog >= 1000;
            if (all)
                g_lastLog = now;
            for (int side = 0; side < 2; ++side)
            {
                void* bridge = At(side);
                const int state = bridge ? Field<int>(bridge, game::kBridgeState) : -1;
                if (bridge && (all || state != g_lastState[side]))
                {
                    const S_vector& hinge = PlaceOf(Field<void*>(bridge, game::kActorFrame));
                    LOG("bridge %c%s: state %d timer %d angle %.4f called %u open %d off %d delay %u cars of traffic on it %d, at (%.1f, %.1f, %.1f)",
                        side ? 'R' : 'L', state != g_lastState[side] ? " turns" : "", state, Field<int>(bridge, game::kBridgeTimer),
                        Field<float>(bridge, game::kBridgeAngle), reinterpret_cast<uint32_t*>(game::kBridgeCalled)[side],
                        reinterpret_cast<int*>(game::kBridgeIsOpen)[side], Field<uint8_t>(bridge, game::kBridgeShutDown),
                        Field<uint32_t>(bridge, game::kBridgeDelay),
                        reinterpret_cast<int(__fastcall*)(void*)>(game::kBridgeCarsOn)(bridge), hinge.x, hinge.y, hinge.z);
                }
                g_lastState[side] = state;
            }
            if (!all || !At(1))
                return;
            LogPlayers();
            for (int i = 0; i < game::kSteamerCount; ++i)
            {
                const void* ship = Steamer(i);
                const int route = Field<int>(ship, game::kSteamerRoute), segment = Field<int>(ship, game::kSteamerSegment);
                const float fraction = Field<float>(ship, game::kSteamerFraction);
                const S_vector& at = PlaceOf(Field<void*>(ship, game::kSteamerFrame));
                LOG("steamer %d: route %d segment %d + %.4f, %.1f of %.0f m, speed %.2f, at (%.1f, %.1f)", i, route, segment, fraction,
                    Travelled(route, segment, fraction), RouteLength(route), Field<float>(ship, game::kSteamerSpeed), at.x, at.z);
            }
        }

        // --- dev commands ---

        bool Ground(const S_vector& at, S_vector& ground)
        {
            const S_vector from = {at.x, at.y + 6.0f, at.z}, line = {0.0f, -14.0f, 0.0f};
            S_vector normal;
            return reinterpret_cast<int(__fastcall*)(void*, void*, const S_vector*, const S_vector*, S_vector*, S_vector*, uint32_t, uint32_t)>(
                game::kTestLineV)(nullptr, nullptr, &from, &line, &ground, &normal, game::kTestLineGround, game::kTestLineGround2) != 0;
        }

        // Getting out of a car goes on moving the player for a while: the place is held after that
        S_vector g_place, g_facing;
        DWORD g_holdFrom = 0, g_holdUntil = 0;

        // A car remembers where its wheels were and jumps off the ground there: it is let down from the air
        DWORD g_lowersFrom = 0;
        net::CarMotion g_carPlace;
        float g_health = 0.0f;
        constexpr DWORD kLowerMs = 1200;
        constexpr float kLowerFrom = 2.0f;  // m

        void LowerCar()
        {
            auto* const car = game::CarOf(LocalPlayer());
            const DWORD past = GetTickCount() - g_lowersFrom;
            if (!g_lowersFrom || !car || past > kLowerMs)
            {
                g_lowersFrom = 0;
                return;
            }
            net::CarMotion motion = g_carPlace;
            motion.position.y += kLowerFrom * (1.0f - past / static_cast<float>(kLowerMs));
            vehicles::Teleport(car, motion);
            LocalPlayer()->GetInterface()->humanObject.health = g_health;
        }

        void HoldPlace()
        {
            const DWORD now = GetTickCount();
            if (!g_holdUntil || now < g_holdFrom)
                return;
            auto& entity = LocalPlayer()->GetInterface()->humanObject.entity;
            entity.position = g_place;
            entity.rotation = g_facing;
            if (now >= g_holdUntil)
                g_holdUntil = 0;
        }

        void GoTo(int side, float away, bool withCar)
        {
            void* bridge = At(side);
            if (!bridge)
                return LOG("dev: no bridge %d here", side);
            const S_vector& a = PlaceOf(Field<void*>(bridge, game::kActorFrame));
            const S_vector& b = PlaceOf(Field<void*>(bridge, game::kBridgeOtherLeaf));
            const float sign = net::LocalId() == net::kHostId ? -1.0f : 1.0f;
            const S_vector along = game::Normalized(S_vector{(b.x - a.x) * sign, 0.0f, (b.z - a.z) * sign});
            const S_vector to = {(a.x + b.x) * 0.5f + along.x * away, (a.y + b.y) * 0.5f, (a.z + b.z) * 0.5f + along.z * away};
            S_vector ground;
            const bool found = Ground(to, ground);
            LOG("dev: bridge %d hinges (%.1f, %.1f, %.1f) and (%.1f, %.1f, %.1f), to (%.1f, %.1f), ground %d at %.2f", side, a.x, a.y, a.z, b.x,
                b.y, b.z, to.x, to.z, found, found ? ground.y : 0.0f);
            auto* const player = LocalPlayer();
            auto* const car = game::CarOf(player);
            g_place = {to.x, (found ? ground.y : to.y) + 0.2f, to.z};
            g_facing = {-along.x, 0.0f, -along.z};
            if (car && withCar)
            {
                net::CarMotion& motion = g_carPlace;
                vehicles::CaptureMotion(car, motion);
                const S_vector stood = game::ToVector(motion.position);
                S_vector under;
                const float height = Ground({stood.x, stood.y - 5.5f, stood.z}, under) ? stood.y - under.y : 0.5f;  // from under its roof
                LOG("dev: our car stood %.2f m over the ground", height);
                motion.position = game::ToNet({g_place.x - along.z * 2.0f, g_place.y + height, g_place.z + along.x * 2.0f});
                motion.forward = game::ToNet(g_facing);
                motion.up = {0.0f, 1.0f, 0.0f};
                motion.velocity = motion.angularVelocity = {};
                g_health = player->GetInterface()->humanObject.health;
                g_lowersFrom = GetTickCount();
                return;
            }
            if (car)
                reinterpret_cast<MafiaSDK::C_Human*>(player)->Intern_FromCar();
            g_holdFrom = GetTickCount() + (car ? 700 : 0);
            g_holdUntil = g_holdFrom + 300;
        }

        // About 15 s before the bridge is called: route 0 calls the left one at 0.72, route 2 the right one at 4.4
        void SendSteamer(int side)
        {
            void* ship = Steamer(side);
            Field<int>(ship, game::kSteamerRoute) = side ? 2 : 0;
            Field<int>(ship, game::kSteamerSegment) = Field<int>(ship, game::kSteamerLastSegment) = side ? 4 : 0;
            Field<float>(ship, game::kSteamerFraction) = side ? 0.23f : 0.64f;
            LOG("dev: steamer %d comes to its bridge", side);
        }

        void OnMissionLoaded()
        {
            g_lastState[0] = g_lastState[1] = -1;
            g_holdUntil = g_lowersFrom = 0;
        }

        void Tick(float)
        {
            if (!LocalPlayer())
                return;
            Diagnose();
            HoldPlace();
            LowerCar();
        }
    }

    bool DevCommand(const std::string& command)
    {
        const int side = !command.empty() && command.back() == '1';
        if (command == "bridge0" || command == "bridge1")
            GoTo(side, 60.0f, false);
        else if (command == "span0" || command == "span1")
            GoTo(side, 6.0f, true);
        else if (command == "foot0" || command == "foot1")
            GoTo(side, 6.0f, false);
        else if ((command == "ship0" || command == "ship1") && net::GetMode() != net::Mode::Client && At(1))
            SendSteamer(side);
        else
            return false;
        return true;
    }

    const Module kDevModule = {"bridges dev", nullptr, Tick, OnMissionLoaded, nullptr};
}
