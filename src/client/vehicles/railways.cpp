#include "railways.h"

#include <algorithm>
#include <cmath>
#include <cstring>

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
        using game::ToNet;
        using game::ToVector;

        constexpr int kMaxRailways = 64;

        using AIFn = void(__fastcall*)(void*, void*, uint32_t);
        using PlainFn = int(__fastcall*)(void*, void*);
        AIFn g_ai = nullptr;
        PlainFn g_gameInit = nullptr;
        PlainFn g_newPeople = nullptr;

        void Call(uintptr_t function, void* rail) { reinterpret_cast<PlainFn>(function)(rail, nullptr); }

        S_vector& PositionOf(const void* rail) { return Field<S_vector>(rail, game::kRailPosition); }
        S_vector& DirectionOf(const void* rail) { return Field<S_vector>(rail, game::kRailDirection); }
        bool IsMetro(const void* rail) { return Field<uint8_t>(rail, game::kRailIsMetro) != 0; }
        bool IsNear(const void* rail)
        {
            const int distance = Field<int>(rail, game::kRailDistanceState);
            return distance == 0 || distance == 2;
        }

        float Dot(const S_vector& a, const S_vector& b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
        S_vector Along(const S_vector& from, const S_vector& direction, float distance)
        {
            return {from.x + direction.x * distance, from.y + direction.y * distance, from.z + direction.z * distance};
        }

        // --- the same people in every game ---

        // Who sits in a railway and who gets in at a stop is random: drawn from the railway's name (and the stop) it
        // comes out the same everywhere
        uint32_t SeedOf(const void* rail, uint32_t stop)
        {
            uint32_t hash = 2166136261u ^ stop;
            for (const char* c = game::FrameName(Field<void*>(rail, game::kActorFrame)); c && *c; ++c)
                hash = (hash ^ static_cast<uint8_t>(*c)) * 16777619u;
            return hash;
        }

        int __fastcall GameInitHook(void* rail, void* edx)
        {
            const game::SeedScope seed(SeedOf(rail, 0));
            return g_gameInit(rail, edx);
        }

        int __fastcall NewPeopleHook(void* rail, void* edx)
        {
            const int* points = Field<const int*>(rail, game::kRailWaypoints);
            const game::SeedScope seed(SeedOf(rail, points ? *points + 1 : 0));
            return g_newPeople(rail, edx);
        }

        // --- the host's drive ---

        struct Sent
        {
            DWORD at = 0;
            int state = -1;
        };
        Sent g_sent[kMaxRailways];
        constexpr DWORD kSendNearMs = 66, kSendFarMs = 1000;

        // A railway stops, looks out for what is in its way and has people only near the camera. On the host that is the
        // nearest player's: our camera or another player's puppet.
        void DriveAsHost(void* rail, uint32_t ms)
        {
            MafiaSDK::I3D_Frame** camera = game::CameraSlot();
            S_vector own;
            if (!camera || !game::CameraPosition(own))
                return g_ai(rail, nullptr, ms);
            MafiaSDK::I3D_Frame* nearest = nullptr;
            const S_vector at = PositionOf(rail);
            float best = Distance(at, own);
            for (uint8_t id = 0; id < net::kMaxPlayers; ++id)
            {
                auto* puppet = static_cast<MafiaSDK::C_Human*>(players::PuppetOf(id));
                MafiaSDK::I3D_Frame* frame = puppet ? puppet->GetInterface()->entity.frame : nullptr;
                const float distance = frame ? Distance(at, frame->GetInterface()->position) : best;
                if (distance < best)
                    best = distance, nearest = frame;
            }
            MafiaSDK::I3D_Frame* const saved = *camera;
            if (nearest)
                *camera = nearest;
            g_ai(rail, nullptr, ms);
            *camera = saved;
        }

        void SendStates()
        {
            const DWORD now = GetTickCount();
            const int count = Count();
            for (int i = 0; i < count; ++i)
            {
                const void* rail = At(i);
                const bool isNear = IsNear(rail);
                const int state = Field<int>(rail, game::kRailState);
                const int* points = Field<const int*>(rail, game::kRailWaypoints);
                Sent& sent = g_sent[i];
                if (!points || (state == sent.state && now - sent.at < (isNear ? kSendNearMs : kSendFarMs)))
                    continue;
                sent = {now, state};
                net::RailStateMsg msg;
                msg.rail = static_cast<uint8_t>(i);
                msg.count = static_cast<uint8_t>(count);
                msg.isNear = isNear;
                msg.state = static_cast<uint8_t>(state);
                msg.waypoint = static_cast<uint16_t>(*points);
                msg.position = ToNet(PositionOf(rail));
                msg.direction = ToNet(DirectionOf(rail));
                msg.speed = Field<float>(rail, game::kRailSpeed);
                net::Send(msg);
            }
        }

        // --- a client's follows the host's ---

        struct Follower
        {
            bool known = false;
            DWORD at = 0;
            net::RailStateMsg host;
            DWORD hostLeftAt = 0;  // the host's left the stop ours still stands at
            bool entries = false;  // stands between stops with its doors usable
            int sound = -1;
            float behind = 0.0f;  // m, along the track
            uint32_t jumps = 0;
        };
        Follower g_followers[kMaxRailways];

        constexpr DWORD kNearAheadMs = 300, kFarAheadMs = 1200;  // how long the last word of the host is carried on
        constexpr DWORD kPeopleWaitMs = 4000;  // our people are still in the doors, the host's has left
        constexpr float kCatchUpTime = 0.4f;   // s
        constexpr float kMaxCatchUp = 8.0f;    // m/s over the host's
        constexpr float kJumpNear = 10.0f, kJumpFar = 40.0f, kAheadOfStanding = 0.5f;  // m

        bool AtStop(int state) { return state >= game::kRailOpens && state <= game::kRailWaitsForDoors; }
        bool Stands(int state)
        {
            return state == game::kRailObstacle || state == game::kRailRedLight || state == game::kRailStopped
                || state == game::kRailAnotherAhead;
        }

        void Move(void* rail, uint32_t ms) { reinterpret_cast<void(__fastcall*)(void*, void*, int)>(game::kRailMove)(rail, nullptr, ms); }

        // Onto the host's place at once, the way the engine's own SaveGameLoad (0x496F80) does it
        void JumpTo(void* rail, const net::RailStateMsg& host)
        {
            int*& points = Field<int*>(rail, game::kRailWaypoints);
            if (!points)
                return;
            const S_vector position = ToVector(host.position);
            const S_vector direction = game::Normalized(ToVector(host.direction));
            const float half = Field<float>(rail, game::kRailBogieDistance) * 0.5f;
            const S_vector front = Along(position, direction, half);
            PositionOf(rail) = position;
            DirectionOf(rail) = direction;
            Field<S_vector>(rail, game::kRailSegment) = {0.0f, 0.0f, 0.0f};
            Field<S_vector>(rail, game::kRailFrontBogie) = front;
            Field<S_vector>(rail, game::kRailRearBogie) = Along(position, direction, -half);
            *points = host.waypoint;
            Field<int*>(rail, game::kRailWaypoints + 4) = points + 1;
            Field<int*>(rail, game::kRailWaypointsAhead + 4) = Field<int*>(rail, game::kRailWaypointsAhead);
            reinterpret_cast<void(__fastcall*)(void*, void*, S_vector)>(game::kRailFindWaypointsBehind)(rail, nullptr, front);
            reinterpret_cast<void(__fastcall*)(void*, void*, int, float)>(game::kRailFindWaypointsAhead)(rail, nullptr, host.waypoint,
                Field<float>(rail, game::kRailBrakingDistance) + 5.0f);
            Move(rail, 1);
        }

        void EngineSound(void* rail, Follower& follower, float speed)
        {
            void* sound = Field<void*>(rail, game::kRailEngineSound);
            if (!sound)
                return;
            void** methods = *static_cast<void***>(sound);
            const int on = speed > 0.01f;
            if (on)
                reinterpret_cast<void(__stdcall*)(void*, float)>(methods[0x68 / 4])(sound, speed / Field<float>(rail, game::kRailMaxSpeed));
            if (on != follower.sound)
                reinterpret_cast<void(__stdcall*)(void*, int)>(methods[0x24 / 4])(sound, on);
            follower.sound = on;
        }

        // Standing between two stops a tram can be got in and out of too
        void KeepEntries(void* rail, Follower& follower, bool usable)
        {
            if (usable)
                Call(game::RailwayOf(LocalPlayer()) == rail ? game::kRailAddInnerEntries : game::kRailAddOuterEntries, rail);
            else if (follower.entries)
            {
                Call(game::kRailRemoveInnerEntries, rail);
                Call(game::kRailRemoveOuterEntries, rail);
            }
            follower.entries = usable;
        }

        // The engine's own stop: doors, people out, people in. It lasts as long as the host's.
        void StandAtStop(void* rail, Follower& follower, uint32_t ms)
        {
            const DWORD now = GetTickCount();
            int& state = Field<int>(rail, game::kRailState);
            if (AtStop(follower.host.state) && std::fabs(follower.behind) < kJumpNear)
                follower.hostLeftAt = 0;
            else if (!follower.hostLeftAt)
                follower.hostLeftAt = now;
            const bool doorsFree = Field<int>(rail, game::kRailLock) == 0;
            if (state == game::kRailWaits)
                Field<int>(rail, game::kRailTimer) = 0;
            if (follower.hostLeftAt && doorsFree && (state >= game::kRailWaits || now - follower.hostLeftAt > kPeopleWaitMs))
                state = game::kRailLeaves;
            if (state == game::kRailLeaves)
                follower.sound = -1;  // the engine turns it on itself
            g_ai(rail, nullptr, ms);
        }

        void DriveAsClient(void* rail, Follower& follower, uint32_t ms)
        {
            const net::RailStateMsg& host = follower.host;
            const DWORD age = GetTickCount() - follower.at;
            const float ahead = host.speed * std::min(age, host.isNear ? kNearAheadMs : kFarAheadMs) / 1000.0f;
            const S_vector at = Along(ToVector(host.position), ToVector(host.direction), ahead);
            const S_vector& ours = PositionOf(rail);
            const S_vector way = {at.x - ours.x, at.y - ours.y, at.z - ours.z};
            follower.behind = Dot(way, DirectionOf(rail));

            int& state = Field<int>(rail, game::kRailState);
            if (state >= game::kRailOpens && state <= game::kRailLeaves)
                return StandAtStop(rail, follower, ms);

            // Near or far, the doors, the people: the engine's AI in a state it does nothing else in
            state = game::kRailNoState;
            g_ai(rail, nullptr, ms);
            Call(game::kRailCloseDoors, rail);
            const bool isNear = IsNear(rail);

            const float distance = std::sqrt(Dot(way, way));
            const bool hostStands = host.speed < 0.01f;
            if (distance > (isNear ? kJumpNear : kJumpFar) || (hostStands && follower.behind < -kAheadOfStanding))
            {
                JumpTo(rail, host);
                ++follower.jumps;
                follower.behind = ahead;
            }

            float& speed = Field<float>(rail, game::kRailSpeed);
            float wanted = std::clamp(host.speed + follower.behind / kCatchUpTime, 0.0f, host.speed + kMaxCatchUp);
            if (hostStands && follower.behind < 0.03f)
                wanted = 0.0f;
            // Somebody is in the doors: it waits for them
            if (follower.entries && Field<int>(rail, game::kRailLock) != 0)
                wanted = 0.0f;

            if (isNear && AtStop(host.state) && std::fabs(follower.behind) < kAheadOfStanding && wanted < 1.0f)
            {
                KeepEntries(rail, follower, false);
                follower.hostLeftAt = 0;
                follower.sound = -1;
                speed = 0.0f;
                state = game::kRailOpens;
                return;
            }

            state = Stands(host.state) || host.state == game::kRailBrakes ? host.state : game::kRailDrives;
            speed = wanted;
            Field<float>(rail, game::kRailTargetSpeed) = host.speed;
            KeepEntries(rail, follower, isNear && wanted == 0.0f && Stands(host.state) && !IsMetro(rail));
            EngineSound(rail, follower, wanted);
            Move(rail, ms);
            if (isNear)
                Call(game::kRailPush, rail);
        }

        void __fastcall AIHook(void* rail, void*, uint32_t ms)
        {
            if (net::GetMode() == net::Mode::Host)
                return DriveAsHost(rail, ms);
            const int index = IndexOf(rail);
            if (index >= 0 && index < kMaxRailways && g_followers[index].known && net::IsActive())
                return DriveAsClient(rail, g_followers[index], ms);
            g_ai(rail, nullptr, ms);
        }

        void OnRailState(const net::RailStateMsg& msg)
        {
            S_vector host;
            if (net::GetMode() != net::Mode::Client || msg.id != net::kHostId || msg.rail >= kMaxRailways || msg.count != Count()
                || !players::RemotePosition(net::kHostId, host))
                return;
            Follower& follower = g_followers[msg.rail];
            follower.known = true;
            follower.at = GetTickCount();
            follower.host = msg;
        }

        // The host is in another mission or in none: ours drive by themselves
        void ForgetAbsentHost()
        {
            S_vector host;
            if (players::RemotePosition(net::kHostId, host))
                return;
            for (Follower& follower : g_followers)
                follower.known = false;
        }

        // --- riders ---

        MafiaSDK::I3D_Frame* WagonFrame(const net::RideRef& ride)
        {
            void* rail = ride.rail >= 0 ? At(ride.rail) : nullptr;
            return rail ? reinterpret_cast<MafiaSDK::I3D_Frame*(__fastcall*)(void*, void*, uint32_t)>(game::kRailGetWagon)(rail, nullptr, ride.wagon)
                        : nullptr;
        }

        const float* MatrixOf(const net::RideRef& ride)
        {
            const void* frame = WagonFrame(ride);
            return frame ? &Field<float>(frame, game::kFrameMatrix) : nullptr;
        }

        bool GetsOut(const void* human)
        {
            return game::RailwayOf(human) && Field<int>(human, game::kHumanVehicleAction) == game::kVehicleRailwayOut;
        }

        void* GetsInto(const void* human)
        {
            void* actor = Field<void*>(human, game::kHumanUsingCar);
            return game::IsRailway(actor) ? actor : nullptr;
        }

        void UseRailway(void* human, bool in)
        {
            reinterpret_cast<void(__fastcall*)(void*, void*, int)>(game::kHumanUseRailway)(human, nullptr, in);
        }

        // Intern_UseRailway lets go of the doors, which the walk through them holds: at once, nobody held them yet
        void PutIn(MafiaSDK::C_Human* puppet, void* rail, const net::PlayerStateMsg& state)
        {
            if (game::CarOf(puppet))
                puppet->Intern_FromCar();
            auto& entity = puppet->GetInterface()->entity;
            entity.position = ToWorld(state.ride, ToVector(state.ridePosition));
            entity.rotation = DirectionToWorld(state.ride, ToVector(state.rideFacing));
            Field<int>(puppet, game::kHumanWagon) = state.ride.wagon;
            Field<void*>(puppet, game::kHumanUsingCar) = rail;
            ++Field<int>(rail, game::kRailLock);
            UseRailway(puppet, true);
        }

        void PutOut(void* puppet)
        {
            if (!GetsOut(puppet))
                ++Field<int>(game::RailwayOf(puppet), game::kRailLock);
            UseRailway(puppet, false);
        }

        struct Rider
        {
            DWORD busySince = 0;
            DWORD differsSince = 0;
        };
        Rider g_riders[net::kMaxPlayers];
        constexpr DWORD kMaxDoorsMs = 5000;  // a walk through the doors takes about 2 s
        constexpr DWORD kDiffersMs = 400;    // the message about the doors may come after the state

        void OnUseRail(const net::UseRailMsg& msg)
        {
            auto* puppet = static_cast<MafiaSDK::C_Human*>(players::PuppetOf(msg.id));
            void* rail = At(msg.rail);
            if (!puppet || !rail || puppet->GetInterface()->health <= 0.0f || GetsInto(puppet) || GetsOut(puppet)
                || (game::RailwayOf(puppet) == rail) == (msg.in != 0) || game::CarOf(puppet))
                return;
            reinterpret_cast<bool(__fastcall*)(void*, void*, void*, int, int, int)>(game::kHumanUseActor)(puppet, nullptr, rail,
                msg.in ? 1 : 2, 0, 0);
            LOG_IF(Rails, "player %u gets %s railway %u, wagon %d", msg.id, msg.in ? "into" : "out of", msg.rail,
                Field<int>(puppet, game::kHumanWagon));
        }

        bool Init()
        {
            net::On<net::RailStateMsg>(OnRailState);
            net::On<net::UseRailMsg>(OnUseRail);
            return game::Hook(game::kRailAI, &AIHook, &g_ai) && game::Hook(game::kRailGameInit, &GameInitHook, &g_gameInit)
                && game::Hook(game::kRailNewPeople, &NewPeopleHook, &g_newPeople);
        }

        void Tick(float)
        {
            if (net::GetMode() == net::Mode::Host && net::IsActive())
                SendStates();
            else if (net::GetMode() == net::Mode::Client)
                ForgetAbsentHost();
        }

        void OnMissionLoaded()
        {
            std::fill(std::begin(g_sent), std::end(g_sent), Sent{});
            std::fill(std::begin(g_followers), std::end(g_followers), Follower{});
            std::fill(std::begin(g_riders), std::end(g_riders), Rider{});
        }

        void OnPlayerLeft(uint8_t id) { g_riders[id] = {}; }
    }

    int Count()
    {
        const auto* list = reinterpret_cast<void** const*>(game::kRailways);
        return list[0] && MafiaSDK::GetCurrentMissionName() && LocalPlayer() ? static_cast<int>(list[1] - list[0]) : 0;
    }

    void* At(int index)
    {
        return index >= 0 && index < Count() ? (*reinterpret_cast<void** const*>(game::kRailways))[index] : nullptr;
    }

    int IndexOf(const void* rail)
    {
        for (int i = 0; i < Count(); ++i)
            if (At(i) == rail)
                return i;
        return -1;
    }

    net::RideRef RideOf(const void* human)
    {
        net::RideRef ride;
        const void* rail = game::RailwayOf(human);
        ride.rail = rail ? static_cast<int8_t>(IndexOf(rail)) : -1;
        ride.wagon = rail ? static_cast<uint8_t>(Field<int>(human, game::kHumanWagon)) : 0;
        return ride;
    }

    // The matrix has the wagon's right, up and forward in its rows, then its place
    S_vector DirectionToWagon(const net::RideRef& ride, const S_vector& v)
    {
        const float* m = MatrixOf(ride);
        return m ? S_vector{v.x * m[0] + v.y * m[1] + v.z * m[2], v.x * m[4] + v.y * m[5] + v.z * m[6], v.x * m[8] + v.y * m[9] + v.z * m[10]} : v;
    }

    S_vector DirectionToWorld(const net::RideRef& ride, const S_vector& v)
    {
        const float* m = MatrixOf(ride);
        return m ? S_vector{v.x * m[0] + v.y * m[4] + v.z * m[8], v.x * m[1] + v.y * m[5] + v.z * m[9], v.x * m[2] + v.y * m[6] + v.z * m[10]} : v;
    }

    S_vector ToWagon(const net::RideRef& ride, const S_vector& point)
    {
        const float* m = MatrixOf(ride);
        return m ? DirectionToWagon(ride, {point.x - m[12], point.y - m[13], point.z - m[14]}) : point;
    }

    S_vector ToWorld(const net::RideRef& ride, const S_vector& point)
    {
        const float* m = MatrixOf(ride);
        const S_vector turned = DirectionToWorld(ride, point);
        return m ? S_vector{turned.x + m[12], turned.y + m[13], turned.z + m[14]} : point;
    }

    void CaptureRide(net::PlayerStateMsg& state)
    {
        const auto* player = LocalPlayer();
        state.ride = {};
        state.inDoors = GetsInto(player) || GetsOut(player);
        if (state.inDoors)
            return;
        state.ride = RideOf(player);
        if (state.ride.rail < 0)
            return;
        const auto& entity = const_cast<MafiaSDK::C_Player*>(player)->GetInterface()->humanObject.entity;
        state.ridePosition = ToNet(entity.position);
        state.rideFacing = ToNet(entity.rotation);
        state.rotation = ToNet(DirectionToWorld(state.ride, entity.rotation));
        // The engine turns no head of its player in a wagon (0x593B42), so the last point is one from before the doors. They look
        // where the camera does, as on foot
        S_vector lookAt = ToVector(state.pose);
        MafiaSDK::I3D_Frame* const* const slot = game::CameraSlot();
        const void* const camera = slot ? *slot : nullptr;
        if (camera)
        {
            constexpr float kLookAhead = 10.0f;  // m, the engine's
            const S_vector& from = Field<S_vector>(camera, game::kFramePosition);
            const S_vector ahead = game::Normalized(Field<S_vector>(camera, game::kFrameDirection));
            lookAt = {from.x + ahead.x * kLookAhead, from.y + ahead.y * kLookAhead, from.z + ahead.z * kLookAhead};
        }
        state.pose = ToNet(ToWagon(state.ride, lookAt));
    }

    void OnLocalUse(void* actor)
    {
        const bool in = GetsInto(LocalPlayer()) == actor;
        if (!in && !GetsOut(LocalPlayer()))
            return;
        net::UseRailMsg msg;
        msg.rail = static_cast<uint8_t>(IndexOf(actor));
        msg.in = in;
        net::Send(msg);
        LOG_IF(Rails, "we get %s railway %u", in ? "into" : "out of", msg.rail);
    }

    Ride FollowRide(uint8_t player, MafiaSDK::C_Human* puppet, const net::PlayerStateMsg& state)
    {
        Rider& rider = g_riders[player];
        const DWORD now = GetTickCount();
        void* in = game::RailwayOf(puppet);
        void* const getsInto = GetsInto(puppet);
        if (getsInto || GetsOut(puppet))
        {
            if (!rider.busySince)
                rider.busySince = now;
            if (now - rider.busySince < kMaxDoorsMs)
                return Ride::Busy;
            LOG("player %u's puppet is stuck in the doors of a railway: through at once", player);
            UseRailway(puppet, getsInto != nullptr);
            in = game::RailwayOf(puppet);
        }
        rider.busySince = 0;

        void* const wanted = At(state.ride.rail);
        if (in == wanted && (!in || Field<int>(puppet, game::kHumanWagon) == state.ride.wagon))
        {
            rider.differsSince = 0;
            return in ? Ride::Yes : state.inDoors ? Ride::Busy : Ride::No;
        }
        if (state.inDoors)
            return Ride::Busy;
        if (!rider.differsSince)
            rider.differsSince = now;
        if (now - rider.differsSince < kDiffersMs)
            return Ride::Busy;
        rider.differsSince = 0;
        LOG_IF(Rails, "player %u's puppet goes %s railway %d wagon %u at once", player, wanted ? "into" : "out of", state.ride.rail,
            state.ride.wagon);
        if (in)
            PutOut(puppet);
        if (wanted)
            PutIn(puppet, wanted, state);
        return Ride::Busy;
    }

    void LetGo(void* human)
    {
        if (void* rail = GetsInto(human))
        {
            int& lock = Field<int>(rail, game::kRailLock);
            lock = std::max(0, lock - 1);
            Field<void*>(human, game::kHumanUsingCar) = nullptr;
            Field<int>(human, game::kHumanVehicleAction) = 0;
        }
        if (game::RailwayOf(human))
            PutOut(human);
    }

    float BehindHost(const void* rail)
    {
        const int index = IndexOf(rail);
        return index >= 0 && index < kMaxRailways ? g_followers[index].behind : 0.0f;
    }

    uint32_t JumpsOf(const void* rail)
    {
        const int index = IndexOf(rail);
        return index >= 0 && index < kMaxRailways ? g_followers[index].jumps : 0;
    }

    const Module kModule = {"railways", Init, Tick, OnMissionLoaded, OnPlayerLeft};
}
