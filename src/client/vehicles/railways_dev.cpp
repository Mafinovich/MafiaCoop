#include "railways.h"

#include <cmath>
#include <cstring>
#include <unordered_map>

#include "../game/engine.h"
#include "../log.h"
#include "../net/session.h"
#include "../players/remote_players.h"

namespace coop::railways
{
    namespace
    {
        using game::Distance;
        using game::Field;
        using game::LocalPlayer;

        S_vector& PositionOf(void* rail) { return Field<S_vector>(rail, game::kRailPosition); }
        const char* NameOf(void* rail)
        {
            const char* name = game::FrameName(Field<void*>(rail, game::kActorFrame));
            return name ? name : "?";
        }

        bool IsMetro(void* rail) { return Field<uint8_t>(rail, game::kRailIsMetro) != 0; }

        // --- the waypoints of the tracks ---

        const uint8_t* Waypoint(int index)
        {
            const auto gameData = *reinterpret_cast<const uintptr_t*>(game::kGame);
            const auto net = Field<uintptr_t>(reinterpret_cast<void*>(gameData), game::kGameWaypoints);
            return Field<const uint8_t*>(reinterpret_cast<void*>(net), 4) + index * game::kWaypointSize;
        }

        int NextWaypoint(int index)
        {
            const uint8_t* point = Waypoint(index);
            const uint8_t* links = Field<const uint8_t*>(point, game::kWaypointLinks);
            for (int i = 0; i < Field<uint8_t>(point, game::kWaypointLinkCount); ++i)
                if (!(links[i * 8 + 2] & 0x80))
                    return *reinterpret_cast<const uint16_t*>(links + i * 8);
            return -1;
        }

        int HeadWaypoint(void* rail)
        {
            const int* points = Field<const int*>(rail, game::kRailWaypoints);
            return points ? *points : -1;
        }

        // --- diagnostics ---

        struct Seen
        {
            int state = -1;
            int distance = -1;
        };
        std::unordered_map<void*, Seen> g_seen;
        DWORD g_lastLog = 0;
        constexpr DWORD kLogInterval = 2000;

        void LogRailway(const char* what, void* rail)
        {
            S_vector camera = {};
            game::CameraPosition(camera);
            const S_vector& at = PositionOf(rail);
            const int point = HeadWaypoint(rail);
            LOG("rail %s \"%s\" %s wagons %d: state %d far %d speed %.2f -> %.2f timer %d at (%.2f, %.2f, %.2f) point %d lock %d people %d camera %.0f m, behind the host %.2f m, jumps %u",
                what, NameOf(rail), IsMetro(rail) ? "metro" : "tram", Field<int>(rail, game::kRailWagonCount),
                Field<int>(rail, game::kRailState), Field<int>(rail, game::kRailDistanceState), Field<float>(rail, game::kRailSpeed),
                Field<float>(rail, game::kRailTargetSpeed), Field<int>(rail, game::kRailTimer), at.x, at.y, at.z, point,
                Field<int>(rail, game::kRailLock),
                (Field<int>(rail, game::kRailPeople + 4) - Field<int>(rail, game::kRailPeople)) / 4, Distance(at, camera),
                BehindHost(rail), JumpsOf(rail));
        }

        void LogRider(const char* who, MafiaSDK::C_Human* human)
        {
            const auto* data = human->GetInterface();
            void* in = data->playersCar;
            void* entering = data->carLeavingOrEntering;
            if (!(in && Field<int>(in, game::kActorType) == game::kActorRailway)
                && !(entering && Field<int>(entering, game::kActorType) == game::kActorRailway))
                return;
            const auto* frame = data->entity.frame;
            const S_vector seen = frame ? const_cast<MafiaSDK::I3D_Frame*>(frame)->GetInterface()->position : S_vector{};
            LOG("rail rider %s: in \"%s\" using \"%s\" wagon %d pos (%.2f, %.2f, %.2f) seen (%.2f, %.2f, %.2f) anim %u/%u head ahead %.2f", who,
                in ? NameOf(in) : "-", entering ? NameOf(entering) : "-", Field<int>(human, game::kHumanWagon), data->entity.position.x,
                data->entity.position.y, data->entity.position.z, seen.x, seen.y, seen.z, data->animState, data->animStateLocal,
                Field<S_vector>(human, game::kHumanNeckWay).z);
        }

        void Diagnose()
        {
            if (!log::Enabled(log::Category::Rails))
                return;
            const DWORD now = GetTickCount();
            const bool all = now - g_lastLog >= kLogInterval;
            if (all)
                g_lastLog = now;
            for (int i = 0; i < Count(); ++i)
            {
                void* rail = At(i);
                Seen& seen = g_seen[rail];
                const Seen is = {Field<int>(rail, game::kRailState), Field<int>(rail, game::kRailDistanceState)};
                if (is.state != seen.state || (is.distance != seen.distance && is.distance != 0 && is.distance != 3))
                    LogRailway(seen.state < 0 ? "new" : "turns", rail);
                else if (all && (is.distance == 0 || is.distance == 2))
                    LogRailway("near", rail);
                seen = is;
            }
            if (!all)
                return;
            LogRider("me", reinterpret_cast<MafiaSDK::C_Human*>(LocalPlayer()));
            for (uint8_t id = 0; id < net::kMaxPlayers; ++id)
                if (auto* puppet = static_cast<MafiaSDK::C_Human*>(players::PuppetOf(id)))
                    LogRider("puppet", puppet);
        }

        // --- dev commands ---

        void* g_devRail = nullptr;  // our copy of the one the players were sent to
        DWORD g_devUntil = 0;

        // Getting out of a car goes on moving the player for a while, so the place is held for a few frames after that
        struct Place
        {
            S_vector position;
            S_vector facing;
            DWORD from = 0;
            DWORD until = 0;
        } g_place;

        void PlacePlayer(const S_vector& position, const S_vector& facing)
        {
            auto* player = reinterpret_cast<MafiaSDK::C_Human*>(LocalPlayer());
            void* car = player->GetInterface()->playersCar;
            const bool seated = car && Field<int>(car, game::kActorType) == game::kActorCar;
            if (seated)
                player->Intern_FromCar();
            const DWORD now = GetTickCount();
            g_place = {position, facing, now + (seated ? 700 : 0), now + (seated ? 1000 : 300)};
        }

        void HoldPlace()
        {
            const DWORD now = GetTickCount();
            if (!g_place.until || now < g_place.from)
                return;
            auto& entity = LocalPlayer()->GetInterface()->humanObject.entity;
            entity.position = g_place.position;
            entity.rotation = g_place.facing;
            if (now >= g_place.until)
                g_place.until = 0;
        }

        // --- a shot, for the tests in a wagon ---

        DWORD g_fireAt = 0;
        constexpr uint8_t kDevGun = 10;
        constexpr DWORD kDrawMs = 1500, kTriggerMs = 900;  // raising the gun takes a while

        // Both got in through the same door and stand in the same place: the client goes two metres on through the wagon
        void SpreadInWagon()
        {
            auto& position = LocalPlayer()->GetInterface()->humanObject.entity.position;
            if (net::LocalId() == net::kHostId || !game::RailwayOf(LocalPlayer()))
                return;
            for (uint8_t id = 0; id < net::kMaxPlayers; ++id)
                if (auto* puppet = static_cast<MafiaSDK::C_Human*>(players::PuppetOf(id)))
                    if (game::RailwayOf(puppet) == game::RailwayOf(LocalPlayer())
                        && Distance(puppet->GetInterface()->entity.position, position) < 1.0f)
                    {
                        position.z += position.z < 0.0f ? 2.1f : -2.1f;
                        return;
                    }
        }

        void DevFire()
        {
            MafiaSDK::C_Human* player = reinterpret_cast<MafiaSDK::C_Human*>(LocalPlayer());
            if (Field<uint16_t>(player, game::kHumanItemInHand) != kDevGun)
            {
                S_GameItem item = {kDevGun, 8, 32, 0};
                player->G_Inventory_AddItem(item);
                player->G_Inventory_SelectByID(kDevGun);
                player->Do_ChangeWeapon(0, 0);
                player->ChangeWeaponModel();
            }
            g_fireAt = GetTickCount() + kDrawMs;

            // Right at the side of a wagon the engine does not let anybody raise a gun: three metres back
            const S_vector& we = LocalPlayer()->GetInterface()->humanObject.entity.position;
            for (uint8_t id = 0; id < net::kMaxPlayers; ++id)
                if (auto* puppet = static_cast<MafiaSDK::C_Human*>(players::PuppetOf(id)))
                {
                    const S_vector at = puppet->GetInterface()->entity.frame->GetInterface()->position;
                    if (game::RailwayOf(LocalPlayer()) || !game::RailwayOf(puppet) || Distance(at, we) > 4.0f)
                        continue;
                    const S_vector way = game::Normalized({at.x - we.x, 0.0f, at.z - we.z});
                    PlacePlayer({we.x - way.x * 3.0f, we.y + 0.1f, we.z - way.z * 3.0f}, way);
                    return;
                }
        }

        void PullTrigger()
        {
            const DWORD now = GetTickCount();
            if (!g_fireAt || now < g_fireAt)
                return;
            const S_vector& we = LocalPlayer()->GetInterface()->humanObject.entity.frame->GetInterface()->position;
            S_vector target = {we.x, we.y + 1.3f, we.z + 10.0f};
            float best = 1e9f;
            for (uint8_t id = 0; id < net::kMaxPlayers; ++id)
                if (auto* puppet = static_cast<MafiaSDK::C_Human*>(players::PuppetOf(id)))
                {
                    const S_vector at = puppet->GetInterface()->entity.frame->GetInterface()->position;
                    if (Distance(at, we) < best)
                        best = Distance(at, we), target = {at.x, at.y - 0.4f + (now - g_fireAt) * 0.0014f, at.z};  // from the feet up (a rider fires from the eyes)
                }
            const bool pull = now - g_fireAt < kTriggerMs;
            const auto doShoot = reinterpret_cast<void(__fastcall*)(void*, void*, BOOL, const S_vector*)>(game::kHumanDoShoot);
            // Let go at once: held, the engine's own update would fire where the player looks
            if (pull)
            {
                // Nobody fires at what is behind them
                const net::RideRef ride = RideOf(LocalPlayer());
                const S_vector way = game::Normalized({target.x - we.x, 0.0f, target.z - we.z});
                LocalPlayer()->GetInterface()->humanObject.entity.rotation = ride.rail >= 0 ? DirectionToWagon(ride, way) : way;
                doShoot(LocalPlayer(), nullptr, TRUE, &target);
            }
            doShoot(LocalPlayer(), nullptr, FALSE, &target);
            if (!pull)
                g_fireAt = 0;
        }

        // Which of several players at the same door we are: they stand side by side
        float DevSide()
        {
            return net::LocalId() == net::kHostId ? -0.5f : 0.5f;
        }

        void OnDevRail(const net::DevRailMsg& msg)
        {
            if (!LocalPlayer())
                return;
            if (msg.action == net::DevRailAction::Go)
            {
                g_devRail = nullptr;
                for (int i = 0; i < Count(); ++i)
                    if (strcmp(NameOf(At(i)), msg.name) == 0)
                        g_devRail = At(i);
                g_devUntil = GetTickCount() + 180000;
                S_vector position = game::ToVector(msg.position);
                const S_vector facing = game::ToVector(msg.facing);
                position.x += facing.z * DevSide();
                position.z -= facing.x * DevSide();
                PlacePlayer(position, facing);
                LOG("dev: to the stop of \"%s\" at (%.1f, %.1f, %.1f), ours %p", msg.name, position.x, position.y, position.z, g_devRail);
                return;
            }
            if (msg.action == net::DevRailAction::Fire)
                SpreadInWagon();
            if (msg.player != 0xFF && msg.player != (net::LocalId() == net::kHostId ? 0 : 1))
                return;
            if (msg.action == net::DevRailAction::Fire)
                return DevFire();
            auto* player = LocalPlayer();
            void* in = player->GetInterface()->humanObject.playersCar;
            const bool ride = msg.action == net::DevRailAction::Ride;
            void* rail = ride ? g_devRail : in;
            if (!rail || Field<int>(rail, game::kActorType) != game::kActorRailway || (ride && in))
                return;
            const int state = Field<int>(rail, game::kRailState);
            if (ride && (state < 2 || state > 4 || Distance(PositionOf(rail), player->GetInterface()->humanObject.entity.position) > 60.0f))
            {
                LOG("dev: \"%s\" is not at our stop", NameOf(rail));
                return;
            }
            const bool done = reinterpret_cast<bool(__fastcall*)(void*, void*, void*, int, int, int)>(game::kHumanUseActor)(
                player, nullptr, rail, ride ? 1 : 2, 0, 0);
            LOG("dev: %s \"%s\": %d", ride ? "getting in" : "getting out of", NameOf(rail), done);
        }

        // Once the doors are open: right in front of them
        void DevGoToDoors()
        {
            if (!g_devRail || GetTickCount() > g_devUntil)
                return;
            const int state = Field<int>(g_devRail, game::kRailState);
            if (state >= 2 && state <= 4 && Distance(PositionOf(g_devRail), LocalPlayer()->GetInterface()->humanObject.entity.position) < 60.0f)
            {
                S_vector position = {}, inwards = {};
                unsigned int wagon = 0;
                if (reinterpret_cast<bool(__thiscall*)(void*, void*, S_vector*, S_vector*, unsigned int*)>(game::kRailGetEntry)(
                        g_devRail, LocalPlayer(), &position, &inwards, &wagon))
                {
                    LOG("dev: \"%s\" is here, door at (%.2f, %.2f, %.2f) inwards (%.2f, %.2f) wagon %u", NameOf(g_devRail), position.x,
                        position.y, position.z, inwards.x, inwards.z, wagon);
                    inwards = game::Normalized({inwards.x, 0.0f, inwards.z});
                    position.x += -inwards.x * 0.7f + inwards.z * DevSide();
                    position.z += -inwards.z * 0.7f - inwards.x * DevSide();
                    PlacePlayer(position, inwards);
                }
                g_devUntil = 0;
            }
        }

        // The ground below, within 2 m down
        bool Ground(const S_vector& from, S_vector& ground)
        {
            const S_vector line = {0.0f, -2.0f, 0.0f};
            S_vector normal;
            return reinterpret_cast<int(__fastcall*)(void*, void*, const S_vector*, const S_vector*, S_vector*, S_vector*, uint32_t, uint32_t)>(
                game::kTestLineV)(nullptr, nullptr, &from, &line, &ground, &normal, game::kTestLineGround, game::kTestLineGround2) != 0;
        }

        bool DevGo(bool metro)
        {
            // The one that comes to its next stop first, not to wait for minutes
            void* nearest = nullptr;
            int point = -1, before = -1;
            float shortest = 1e9f;
            for (int i = 0; i < Count(); ++i)
            {
                if (IsMetro(At(i)) != metro)
                    continue;
                float way = 0.0f;
                int at = HeadWaypoint(At(i)), last = -1;
                for (int step = 0; step < 2000 && at >= 0 && way < shortest; ++step)
                {
                    const auto& here = *reinterpret_cast<const S_vector*>(Waypoint(at));
                    way += Distance(here, last >= 0 ? *reinterpret_cast<const S_vector*>(Waypoint(last)) : PositionOf(At(i)));
                    if (last >= 0 && (Field<uint8_t>(Waypoint(at), game::kWaypointType) & game::kWaypointStop) && way > 40.0f)
                    {
                        if (way < shortest)
                            shortest = way, nearest = At(i), point = at, before = last;
                        break;
                    }
                    last = at;
                    at = NextWaypoint(at);
                }
            }
            if (!nearest)
            {
                LOG("dev: no %s with a stop ahead in this mission (%d railways)", metro ? "metro" : "tram", Count());
                return true;
            }
            const auto& stop = *reinterpret_cast<const S_vector*>(Waypoint(point));
            const auto& previous = *reinterpret_cast<const S_vector*>(Waypoint(before));
            const S_vector along = game::Normalized({stop.x - previous.x, 0.0f, stop.z - previous.z});
            net::DevRailMsg msg;
            msg.action = net::DevRailAction::Go;
            strncpy(msg.name, NameOf(nearest), sizeof(msg.name) - 1);
            // The front halts at the point; the platform is the highest ground beside the track a few metres before it
            float best = -100.0f;
            for (const float side : {3.0f, -3.0f, 4.0f, -4.0f, 5.0f, -5.0f})
            {
                S_vector ground;
                const S_vector from = {stop.x + along.z * side - along.x * 6.0f, stop.y + 1.5f, stop.z - along.x * side - along.z * 6.0f};
                const bool found = Ground(from, ground);
                LOG("dev: %.0f m to the side: ground %d at %.2f, the track %.2f", side, found, found ? ground.y : 0.0f, stop.y);
                if (!found || ground.y < best + 0.05f)
                    continue;
                best = ground.y;
                msg.position = {ground.x, ground.y + 0.1f, ground.z};
                msg.facing = side > 0 ? net::Vec3{-along.z, 0.0f, along.x} : net::Vec3{along.z, 0.0f, -along.x};
            }
            if (best < -99.0f)
                return true;
            LOG("dev: \"%s\" next stops at point %d (%.1f, %.1f, %.1f), %.0f m away from it", NameOf(nearest), point, stop.x, stop.y, stop.z,
                Distance(stop, PositionOf(nearest)));
            net::Send(msg);
            OnDevRail(msg);
            return true;
        }

        bool Init()
        {
            net::On<net::DevRailMsg>(OnDevRail);
            return true;
        }

        void Tick(float)
        {
            if (!LocalPlayer())
                return;
            Diagnose();
            HoldPlace();
            DevGoToDoors();
            PullTrigger();
        }

        void OnMissionLoaded()
        {
            g_seen.clear();
            g_devRail = nullptr;
            g_place = {};
        }
    }

    bool DevCommand(const std::string& command)
    {
        if (command == "tram" || command == "metro")
            return DevGo(command == "metro");
        net::DevRailMsg msg;
        if (command.rfind("ride", 0) == 0)
            msg.action = net::DevRailAction::Ride;
        else if (command.rfind("leave", 0) == 0)
            msg.action = net::DevRailAction::Leave;
        else if (command.rfind("fire", 0) == 0)
            msg.action = net::DevRailAction::Fire;
        else
            return false;
        const char last = command.back();
        msg.player = last == '1' ? 0 : last == '2' ? 1 : 0xFF;
        net::Send(msg);
        OnDevRail(msg);
        return true;
    }

    const Module kDevModule = {"railways dev", Init, Tick, OnMissionLoaded, nullptr};
}
