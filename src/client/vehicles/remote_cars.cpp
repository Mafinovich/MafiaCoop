#include "remote_cars.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <vector>

#include "../entities/entities.h"
#include "../game/engine.h"
#include "../log.h"
#include "../net/session.h"
#include "../players/remote_players.h"
#include "../traffic/ai_humans.h"
#include "car_motion.h"
#include "car_snapshot.h"
#include "railways.h"

namespace coop::vehicles
{
    namespace
    {
        using game::FrameModel;
        using game::FrameName;
        using game::kActionGetIn;
        using game::kActionGetOut;
        using game::kDriverSeat;
        using game::LocalPlayer;
        using game::ToVector;
        using game::WithoutDirectory;

        constexpr int kSeatCount = 4;

        constexpr DWORD kStateTimeout = 500;  // ms without CarState: the player no longer drives
        constexpr DWORD kParkedTimeout = 3000;  // ms without a parked CarState: the player's car is gone
        constexpr DWORD kCarSendInterval = 50;      // ms, ~20 Hz while we drive
        constexpr DWORD kParkedCarInterval = 500;   // ms, our own car standing

        using UseActorFn = bool(__fastcall*)(MafiaSDK::C_Human*, void*, MafiaSDK::C_Actor*, int, int, int);
        UseActorFn g_useActor = nullptr;
        using ThrowFromCarFn = bool(__fastcall*)(MafiaSDK::C_Human*, void*, MafiaSDK::C_Car*, int);
        ThrowFromCarFn g_throwFromCar = nullptr;

        constexpr int kMaxActions = 64;
        using GetInputStateFn = int(__fastcall*)(void*, void*, float**, bool);

        // The game lets a passenger in but has no way out for one (only scripts seat Tommy as a passenger).
        // We learn which action is "use" from the press that got the player in, and on that press again
        // a passenger gets out through the same Use_Actor the game uses for a driver.
        uint64_t g_useActions = 0;
        uint64_t g_lastPressed = 0;
        DWORD g_lastAimedAt = 0;

        // A passenger with a gun out of the window puts it away on the first "use"; only the next one gets out
        constexpr DWORD kExitAfterAimMs = 400;

        struct RemoteCar
        {
            // The car this player drives, from their stream
            bool hasState = false;
            DWORD lastStateAt = 0;
            net::CarStateMsg state;

            // Their own car standing with nobody at the wheel, from their stream
            bool hasParked = false;
            DWORD lastParkedAt = 0;
            net::CarStateMsg parked;

            // The replicas standing for this player's copies of cars, when ours were not usable: one per car
            // (the car they drive and their own car standing somewhere are two)
            std::vector<MafiaSDK::C_Car*> replicas;
            // The player loaded a mission again (a restart): their car is a fresh one, and the replicas go as
            // soon as nobody sits in them. A restart may be over before any state says they left the world.
            bool replicaStale = false;
            bool knowsLoads = false;
            uint8_t missionLoads = 0;

            // Where this player sits, from their player state
            int seat = -1;
            net::CarRef car;

            // Where their puppet sits here
            void* seatedPuppet = nullptr;
            MafiaSDK::C_Car* seatedCar = nullptr;
            int seatedSeat = -1;
        };

        RemoteCar g_cars[net::kMaxPlayers];

        // Every player starts free ride in "their" car of the same name: those are as many cars as players,
        // so another player's car of that name is never our copy. Ours is the car we sat in at mission start.
        bool g_personalCarKnown = false;
        MafiaSDK::C_Car* g_personalCar = nullptr;
        char g_personalCarName[net::kCarNameLength] = {};

        bool IsCar(MafiaSDK::C_Actor* actor)
        {
            return actor && actor->GetInterface()->entity.objectType == MafiaSDK::C_Mission_Enum::ObjectTypes::Car;
        }

        bool IsCarOfModel(MafiaSDK::C_Actor* actor, const char* model)
        {
            if (!IsCar(actor))
                return false;
            const char* path = FrameModel(actor->GetInterface()->entity.frame);
            return path && _stricmp(WithoutDirectory(path), model) == 0;
        }

        // Replicas are named "<name>#<owner>"; the wire carries the plain name
        bool HasBaseName(MafiaSDK::C_Actor* actor, const char* name)
        {
            const char* frameName = FrameName(actor->GetInterface()->entity.frame);
            if (!frameName)
                return false;
            const size_t length = strlen(name);
            return strncmp(frameName, name, length) == 0 && (frameName[length] == 0 || frameName[length] == '#');
        }

        bool SitsIn(MafiaSDK::C_Car* car, int seat, const void* human)
        {
            return car->GetOwner(seat) == reinterpret_cast<unsigned long>(human);
        }

        // Our own copy of a scene car (replicas never match: they carry a suffix)
        MafiaSDK::C_Car* SceneCar(const net::CarRef& ref)
        {
            MafiaSDK::C_Actor* actor = game::Mission()->FindActorByName(ref.name);
            return IsCarOfModel(actor, ref.model) ? reinterpret_cast<MafiaSDK::C_Car*>(actor) : nullptr;
        }

        // A car we made ourselves (commands.cpp): a temporary actor, which FindActorByName does not look at
        MafiaSDK::C_Car* OwnMadeCar(const net::CarRef& ref)
        {
            for (const uintptr_t actor : game::ActorsOfType(game::kActorCar))
            {
                auto* car = reinterpret_cast<MafiaSDK::C_Actor*>(actor);
                const char* name = FrameName(car->GetInterface()->entity.frame);
                if (name && strcmp(name, ref.name) == 0 && IsCarOfModel(car, ref.model))
                    return reinterpret_cast<MafiaSDK::C_Car*>(car);
            }
            return nullptr;
        }

        MafiaSDK::C_Car* SpawnReplica(uint8_t owner, const net::CarRef& ref, const S_vector& position)
        {
            char name[net::kCarNameLength + 8];
            sprintf(name, "%s#%u", ref.name, owner);
            MafiaSDK::C_Car* car = CreateCar(ref.model, name, position);
            if (car)
            {
                LOG("spawned replica \"%s\" (%s)", name, ref.model);
                AskForDamage(ref);
            }
            return car;
        }

        // The car a reference means in this game:
        // - our own copy: our scene car;
        // - another player's copy: the replica we keep for them, or else our scene car of that name.
        // A driver's stream may create the replica: when we have no such car, or its wheel is taken here
        // (both players drive "their" taxi). Scene cars are looked up every time: traffic deletes cars.
        MafiaSDK::C_Car* ResolveCar(const net::CarRef& ref, const void* driver = nullptr, const S_vector* spawnAt = nullptr)
        {
            // An entity: the host's car, or the replica the entity layer keeps for it (never made here)
            if (ref.kind != net::EntityKind::None)
            {
                auto* actor = reinterpret_cast<MafiaSDK::C_Actor*>(entities::ObjectOf(ref.kind, ref.entity));
                return IsCar(actor) ? reinterpret_cast<MafiaSDK::C_Car*>(actor) : nullptr;
            }
            if (ref.owner == net::LocalId())
            {
                MafiaSDK::C_Car* own = SceneCar(ref);
                return own ? own : OwnMadeCar(ref);
            }
            if (ref.owner >= net::kMaxPlayers)
                return nullptr;

            RemoteCar& owner = g_cars[ref.owner];
            for (MafiaSDK::C_Car* replica : owner.replicas)
                if (IsCarOfModel(replica, ref.model) && HasBaseName(replica, ref.name))
                    return replica;

            const bool theirOwnCar = g_personalCarName[0] && strcmp(ref.name, g_personalCarName) == 0;
            MafiaSDK::C_Car* scene = theirOwnCar ? nullptr : SceneCar(ref);
            if (scene && (!driver || scene->GetOwner(kDriverSeat) == 0 || SitsIn(scene, kDriverSeat, driver)))
                return scene;
            if (!spawnAt)
                return scene;

            MafiaSDK::C_Car* replica = SpawnReplica(ref.owner, ref, *spawnAt);
            if (replica)
                owner.replicas.push_back(replica);
            return replica;
        }

        // How the other games should name a car we sit in
        void DescribeCar(MafiaSDK::C_Car* car, net::CarRef& ref)
        {
            MafiaSDK::I3D_Frame* frame = car->GetInterface()->entity.frame;
            const char* name = FrameName(frame);
            const char* model = FrameModel(frame);
            strncpy(ref.model, model ? WithoutDirectory(model) : "", net::kCarNameLength - 1);

            // A traffic car (or one a player took from traffic): the host's, by its entity id
            entities::EntityId entity = 0;
            if (entities::IdOf(net::EntityKind::TrafficCar, reinterpret_cast<uintptr_t>(car), entity))
            {
                ref.owner = net::kHostId;
                ref.kind = net::EntityKind::TrafficCar;
                ref.entity = entity;
                snprintf(ref.name, net::kCarNameLength, "traffic#%u", entity);
                return;
            }
            ref.kind = net::EntityKind::None;
            ref.entity = 0;

            ref.owner = net::LocalId();
            for (uint8_t id = 0; id < net::kMaxPlayers; ++id)
                if (std::find(g_cars[id].replicas.begin(), g_cars[id].replicas.end(), car) != g_cars[id].replicas.end())
                    ref.owner = id;

            strncpy(ref.name, name ? name : "", net::kCarNameLength - 1);
            if (char* suffix = strchr(ref.name, '#'))
                *suffix = 0;
        }

        DWORD g_lastCarLog = 0;
        int SeatOf(MafiaSDK::C_Car* car, const void* human);

        void ApplyState(MafiaSDK::C_Car* car, const RemoteCar& remote, float dt)
        {
            ApplyMotion(car, remote.state.motion, (GetTickCount() - remote.lastStateAt) / 1000.0f, dt, Follow::Physics);

            const DWORD now = GetTickCount();
            if (!log::Enabled(log::Category::Cars) || now - g_lastCarLog < 1000)
                return;
            g_lastCarLog = now;
            const S_vector& at = car->GetInterface()->vehicle_interface.position;
            MafiaSDK::I3D_Frame* frame = car->GetInterface()->entity.frame;
            const S_vector seen = frame ? frame->GetInterface()->position : S_vector{};
            const net::Vec3& stream = remote.state.motion.position;
            LOG("car \"%s\" at (%.1f, %.1f, %.1f) model at (%.1f, %.1f, %.1f) stream (%.1f, %.1f, %.1f) %u ms old, we sit in it: %d, flags %08X",
                FrameName(frame), at.x, at.y, at.z, seen.x, seen.y, seen.z, stream.x, stream.y, stream.z, now - remote.lastStateAt,
                SeatOf(car, LocalPlayer()), game::Field<uint32_t>(car, game::kCarVehicle + game::kVehicleFlags));
        }

        // The other player's own car where their stream says it stands, a replica if need be. Only while
        // nobody sits at its wheel here: someone driving it streams it themselves.
        void PlaceParkedCar(RemoteCar& remote)
        {
            if (!remote.hasParked || GetTickCount() - remote.lastParkedAt > kParkedTimeout)
                return;
            const S_vector position = ToVector(remote.parked.motion.position);
            MafiaSDK::C_Car* car = ResolveCar(remote.parked.car, nullptr, &position);
            if (car && car->GetOwner(kDriverSeat) == 0)
                PlaceAtRest(car, remote.parked.motion);
        }

        void RememberPersonalCar()
        {
            if (g_personalCarKnown)
                return;
            g_personalCarKnown = true;
            g_personalCar = game::CarOf(LocalPlayer());
            const char* name = g_personalCar ? FrameName(g_personalCar->GetInterface()->entity.frame) : nullptr;
            strncpy(g_personalCarName, name ? name : "", net::kCarNameLength - 1);
            if (g_personalCar)
                LOG("our own car is \"%s\"", g_personalCarName);
        }

        // Replicas that stand for no car any more (LeaveBehind), deleted once our player is out of them
        std::vector<MafiaSDK::C_Car*> g_orphans;

        // The owner's puppet gets into the fresh replica made for the new car
        void DropStaleReplicas()
        {
            for (uint8_t id = 0; id < net::kMaxPlayers; ++id)
            {
                RemoteCar& remote = g_cars[id];
                if (!remote.replicaStale)
                    continue;
                remote.replicaStale = false;
                std::vector<MafiaSDK::C_Car*> cars;
                cars.swap(remote.replicas);
                for (MafiaSDK::C_Car* car : cars)
                {
                    LeaveBehind(car);
                    LOG("player %u loaded the mission again: their car's replica is left behind", id);
                }
            }

            // Only our own player keeps one standing; a dead puppet may stay registered in its seat for good
            for (auto it = g_orphans.begin(); it != g_orphans.end();)
            {
                bool ourPlayerIn = LocalPlayer()->GetInterface()->humanObject.carLeavingOrEntering == static_cast<void*>(*it);
                for (int seat = 0; seat < kSeatCount; ++seat)
                    ourPlayerIn = ourPlayerIn || SitsIn(*it, seat, LocalPlayer());
                if (ourPlayerIn)
                {
                    ++it;
                    continue;
                }
                LOG("a replica left behind is deleted");
                DeleteCar(*it);
                it = g_orphans.erase(it);
            }
        }

        // The puppet is in the middle of a get in / get out animation (replayed Use_Actor, which may also
        // slide it over to another seat): leave it alone until the engine is done
        bool InCarAnimation(MafiaSDK::C_Human* puppet)
        {
            return puppet && puppet->GetInterface()->carLeavingOrEntering != nullptr;
        }

        // While the owner gets out the puppet plays its own exit animation (replayed Use_Actor);
        // only when the owner is already on foot and the puppet still sits is it pulled out at once
        void Unseat(RemoteCar& remote, MafiaSDK::C_Human* puppet, bool ownerOnFoot)
        {
            if (ownerOnFoot && game::CarOf(puppet) && !InCarAnimation(puppet))
                puppet->Intern_FromCar();
            remote.seatedPuppet = nullptr;
            remote.seatedCar = nullptr;
            remote.seatedSeat = -1;
        }

        // Two players may grab the same seat at the same moment, each in their own game. Every game
        // applies the same rule, so they agree without talking: the lower player id keeps the seat,
        // and the other player's own game takes them out.
        bool MayTakeSeat(MafiaSDK::C_Car* car, int seat, uint8_t id, const void* puppet)
        {
            if (seat < 0 || seat >= kSeatCount)
                return false;
            const unsigned long occupant = car->GetOwner(seat);
            if (occupant == 0 || occupant == reinterpret_cast<unsigned long>(puppet))
                return true;

            MafiaSDK::C_Player* local = LocalPlayer();
            if (occupant == reinterpret_cast<unsigned long>(local) && id < net::LocalId())
            {
                local->Intern_FromCar();
                LOG_IF(Cars, "seat %d is player %u's (lower id), we get out", seat, id);
                return true;
            }
            return false;
        }

        uint64_t PressedActions()
        {
            float* actions = nullptr;
            const int count = reinterpret_cast<GetInputStateFn>(game::kInputGetState)(reinterpret_cast<void*>(game::kInput), nullptr, &actions, false);
            uint64_t pressed = 0;
            for (int i = 0; actions && i < count && i < kMaxActions; ++i)
                if (actions[i] > 0.5f)
                    pressed |= uint64_t{1} << i;
            return pressed;
        }

        int SeatOf(MafiaSDK::C_Car* car, const void* human)
        {
            for (int seat = 0; seat < kSeatCount; ++seat)
                if (SitsIn(car, seat, human))
                    return seat;
            return -1;
        }

        void UpdateLocalPassenger()
        {
            MafiaSDK::C_Player* player = LocalPlayer();
            MafiaSDK::C_Car* car = game::CarOf(player);
            const uint64_t pressed = PressedActions();
            const uint64_t justPressed = pressed & ~g_lastPressed;
            g_lastPressed = pressed;

            if (player->GetInterface()->humanObject.isAiming)
                g_lastAimedAt = GetTickCount();
            if (!car || player->GetInterface()->humanObject.carLeavingOrEntering || !(justPressed & g_useActions)
                || GetTickCount() - g_lastAimedAt < kExitAfterAimMs)
                return;
            const int seat = SeatOf(car, player);
            if (seat > kDriverSeat)
            {
                // Through the hooked game function, so the exit is announced like any other
                reinterpret_cast<UseActorFn>(game::kHumanUseActor)(player, nullptr, reinterpret_cast<MafiaSDK::C_Actor*>(car),
                    kActionGetOut, seat, 0);
            }
        }

        bool __fastcall UseActorHook(MafiaSDK::C_Human* human, void* edx, MafiaSDK::C_Actor* actor, int action, int seat, int extra)
        {
            // Named before the call: getting into a traffic car swaps it for another car (the entity moves to that one)
            const bool ours = IsCar(actor) && human == static_cast<void*>(LocalPlayer()) && (action == kActionGetIn || action == kActionGetOut);
            net::UseCarMsg use;
            if (ours)
                DescribeCar(reinterpret_cast<MafiaSDK::C_Car*>(actor), use.car);
            const bool result = g_useActor(human, edx, actor, action, seat, extra);

            if (ours)
            {
                // Only what went down for this get-in: keys already held (walking up to the car) are not "use"
                const uint64_t pressed = PressedActions();
                const uint64_t justPressed = pressed & ~g_lastPressed;
                if (action == kActionGetIn && (justPressed || pressed))
                {
                    g_useActions = justPressed ? justPressed : pressed;
                    LOG_IF(Cars, "use action mask %016llX", static_cast<unsigned long long>(g_useActions));
                }

                use.action = action;
                use.seat = seat;
                use.extra = extra;
                net::Send(use);
                LOG_IF(Cars, "we %s \"%s\" (copy of %u), seat %d", action == kActionGetIn ? "get in" : "get out", use.car.name,
                    use.car.owner, seat);
            }
            else if (human == static_cast<void*>(LocalPlayer()) && game::IsRailway(actor))
                railways::OnLocalUse(actor);
            return result;
        }

        // Pulling someone out of a car is its own engine action, not a Use_Actor
        bool __fastcall ThrowFromCarHook(MafiaSDK::C_Human* human, void* edx, MafiaSDK::C_Car* car, int seat)
        {
            if (!car)
                return g_throwFromCar(human, edx, car, seat);
            if (human != static_cast<void*>(LocalPlayer()))
            {
                // The host's police (gangsters...) pull a puppet out: the player it stands for has to get out too
                net::CarJackMsg jack;
                const void* victim = seat >= 0 && seat < kSeatCount ? reinterpret_cast<void*>(car->GetOwner(seat)) : nullptr;
                jack.victim = players::PuppetOwner(victim);
                const bool tell = net::GetMode() == net::Mode::Host && jack.victim != players::kNoPlayer
                    && traffic::RefOf(human, jack.jacker);
                if (tell)
                    DescribeCar(car, jack.car);
                jack.seat = seat;
                const bool result = g_throwFromCar(human, edx, car, seat);
                if (tell && result)
                {
                    net::Send(jack);
                    LOG("AI human %u pulls player %u out of seat %d of \"%s\"", jack.jacker.entity, jack.victim, seat, jack.car.name);
                }
                else if (jack.victim != players::kNoPlayer)
                    LOG("human %p pulls player %u out of seat %d here, not told: known %d, thrown %d", human, jack.victim, seat, tell, result);
                return result;
            }

            // Who sits there and how the car is named, read before the throw empties the seat (and, on the
            // host, takes the car out of traffic)
            const void* occupant = seat >= 0 && seat < kSeatCount ? reinterpret_cast<void*>(car->GetOwner(seat)) : nullptr;
            net::CarJackMsg jack;
            jack.victim = players::PuppetOwner(occupant);
            DescribeCar(car, jack.car);
            jack.seat = seat;
            const traffic::ThrowWatch watch = traffic::BeforeThrow(car, seat);
            const bool result = g_throwFromCar(human, edx, car, seat);
            traffic::AfterThrow(watch);

            // A traffic car's driver is no player: a model on the host, a human of ours in a replica
            LOG("we pull %p out of seat %d of \"%s\" (player %u): %s", occupant, seat, jack.car.name, jack.victim,
                result ? "ok" : "refused");
            if (result && (jack.victim != players::kNoPlayer || jack.car.kind == net::EntityKind::TrafficCar))
                net::Send(jack);
            return result;
        }
    }

    void LeaveBehind(MafiaSDK::C_Car* car)
    {
        for (int seat = 0; seat < kSeatCount; ++seat)
        {
            auto* human = reinterpret_cast<MafiaSDK::C_Human*>(car->GetOwner(seat));
            if (human && players::PuppetOwner(human) != players::kNoPlayer)
                human->Intern_FromCar();
        }
        for (uint8_t id = 0; id < net::kMaxPlayers; ++id)
            if (g_cars[id].seatedCar == car)
                OnPuppetRemoved(id);
        g_orphans.push_back(car);
    }

    void PlaceMadeCar(const net::CarRef& ref, const net::CarMotion& motion)
    {
        if (ref.kind != net::EntityKind::None || ref.owner == net::LocalId())
            return;
        const S_vector position = ToVector(motion.position);
        MafiaSDK::C_Car* car = ResolveCar(ref, nullptr, &position);
        if (car && car->GetOwner(kDriverSeat) == 0)
            PlaceAtRest(car, motion);
    }

    void DropMadeCar(const net::CarRef& ref)
    {
        if (ref.kind != net::EntityKind::None || ref.owner >= net::kMaxPlayers)
            return;
        auto& replicas = g_cars[ref.owner].replicas;
        for (auto it = replicas.begin(); it != replicas.end(); ++it)
            if (IsCarOfModel(*it, ref.model) && HasBaseName(*it, ref.name))
            {
                MafiaSDK::C_Car* const car = *it;
                replicas.erase(it);
                LeaveBehind(car);
                return;
            }
    }

    void DescribeCarRef(void* car, net::CarRef& ref)
    {
        DescribeCar(static_cast<MafiaSDK::C_Car*>(car), ref);
    }

    void* FindCar(const net::CarRef& ref)
    {
        return ResolveCar(ref);
    }

    void OnUseCar(const net::UseCarMsg& use)
    {
        auto* puppet = static_cast<MafiaSDK::C_Human*>(players::PuppetOf(use.id));
        if (!puppet)
            return;

        // Getting out is from whatever car the puppet sits in here; getting in needs the same car
        MafiaSDK::C_Car* car = use.action == kActionGetOut ? game::CarOf(puppet) : ResolveCar(use.car);
        if (!car || (use.action == kActionGetIn && !MayTakeSeat(car, use.seat, use.id, puppet)))
            return;
        if (use.action == kActionGetIn)
            players::HolsterPuppet(use.id);

        g_useActor(puppet, nullptr, reinterpret_cast<MafiaSDK::C_Actor*>(car), use.action, use.seat, use.extra);
        LOG_IF(Cars, "player %u %s \"%s\" (copy of %u), seat %d", use.id, use.action == kActionGetIn ? "gets in" : "gets out",
            use.car.name, use.car.owner, use.seat);
    }

    void OnCarJack(const net::CarJackMsg& jack)
    {
        const bool byAi = jack.jacker.kind != net::EntityKind::None;
        auto* puppet = byAi ? traffic::HumanOf(jack.jacker) : static_cast<MafiaSDK::C_Human*>(players::PuppetOf(jack.id));
        if (!puppet && !byAi)
            return;

        // The victim is us: whatever car we sit in here is the one they pulled us out of
        MafiaSDK::C_Player* local = LocalPlayer();
        MafiaSDK::C_Car* car = jack.victim == net::LocalId() ? game::CarOf(local) : ResolveCar(jack.car);
        if (!car || jack.seat < 0 || jack.seat >= kSeatCount)
        {
            LOG("player %u pulls player %u out of \"%s\": no such car here", jack.id, jack.victim, jack.car.name);
            return;
        }

        const void* occupant = reinterpret_cast<void*>(car->GetOwner(jack.seat));
        const traffic::ThrowWatch watch = traffic::BeforeThrow(car, jack.seat);
        const bool result = puppet && g_throwFromCar(puppet, nullptr, car, jack.seat);
        traffic::AfterThrow(watch);
        // The host has us out of the car already, so out it is, if only by ourselves
        if (byAi && !result && jack.victim == net::LocalId() && !local->GetInterface()->humanObject.carLeavingOrEntering)
            reinterpret_cast<UseActorFn>(game::kHumanUseActor)(local, nullptr, reinterpret_cast<MafiaSDK::C_Actor*>(car), kActionGetOut,
                jack.seat, 0);
        if (byAi)
            LOG("AI human %u of the host's (%p) pulls player %u out of \"%s\", seat %d, occupant %p: %s", jack.jacker.entity, puppet,
                jack.victim, jack.car.name, jack.seat, occupant, result ? "ok" : "refused");
        else
            LOG("player %u pulls player %u out of \"%s\" (copy of %u), seat %d, occupant %p: %s", jack.id, jack.victim,
            jack.car.name, jack.car.owner, jack.seat, occupant, result ? "ok" : "refused");
    }

    void OnPlayerState(const net::PlayerStateMsg& state)
    {
        RemoteCar& remote = g_cars[state.id];
        const bool reloaded = remote.knowsLoads && state.missionLoads != remote.missionLoads;
        if ((!state.inWorld || reloaded) && !remote.replicas.empty())
            remote.replicaStale = true;
        remote.knowsLoads = true;
        remote.missionLoads = state.missionLoads;
        remote.seat = state.inCar ? state.seat : -1;
        remote.car = state.car;
        remote.car.name[net::kCarNameLength - 1] = 0;
        remote.car.model[net::kCarNameLength - 1] = 0;
    }

    void OnCarState(const net::CarStateMsg& car)
    {
        RemoteCar& remote = g_cars[car.id];
        if (car.parked)
        {
            remote.parked = car;
            remote.parked.car.name[net::kCarNameLength - 1] = 0;
            remote.parked.car.model[net::kCarNameLength - 1] = 0;
            remote.hasParked = true;
            remote.lastParkedAt = GetTickCount();
            return;
        }
        remote.state = car;
        remote.state.car.name[net::kCarNameLength - 1] = 0;
        remote.state.car.model[net::kCarNameLength - 1] = 0;
        remote.hasState = true;
        remote.lastStateAt = GetTickCount();
    }

    void OnPuppetRemoved(uint8_t id)
    {
        RemoteCar& remote = g_cars[id];
        remote.seatedPuppet = nullptr;
        remote.seatedCar = nullptr;
        remote.seatedSeat = -1;
    }

    void OnPlayerLeft(uint8_t id)
    {
        // Whoever comes with this id next has cars of their own, as they are by then
        std::vector<MafiaSDK::C_Car*> cars;
        cars.swap(g_cars[id].replicas);
        for (MafiaSDK::C_Car* car : cars)
            LeaveBehind(car);
        if (!cars.empty())
            LOG("player %u left: %u replicas of their cars are left behind", id, static_cast<unsigned>(cars.size()));
        g_cars[id] = {};
    }

    void OnMissionLoaded()
    {
        for (auto& remote : g_cars)
            remote = {};
        g_orphans.clear();  // gone with the mission
        g_personalCarKnown = false;
        g_personalCar = nullptr;
        g_personalCarName[0] = 0;
    }

    void Update(float dt)
    {
        if (!LocalPlayer())
            return;
        UpdateLocalPassenger();
        RememberPersonalCar();
        DropStaleReplicas();

        for (uint8_t id = 0; id < net::kMaxPlayers; ++id)
        {
            RemoteCar& remote = g_cars[id];
            auto* puppet = static_cast<MafiaSDK::C_Human*>(players::PuppetOf(id));
            PlaceParkedCar(remote);

            const bool inCar = players::IsInCar(id) && remote.seat >= 0 && remote.seat < kSeatCount && remote.car.name[0];
            if (!inCar || !puppet)
            {
                Unseat(remote, puppet, !players::IsInCar(id));
                continue;
            }
            if (InCarAnimation(puppet))
                continue;

            // A driver's stream may create the car; a passenger only sits in a car that is already here
            const bool drives = remote.seat == kDriverSeat && remote.hasState
                && GetTickCount() - remote.lastStateAt < kStateTimeout;
            const S_vector spawnAt = ToVector(remote.state.motion.position);
            MafiaSDK::C_Car* car = drives ? ResolveCar(remote.state.car, puppet, &spawnAt) : ResolveCar(remote.car);
            if (!car)
                continue;

            if (remote.seatedPuppet != puppet || remote.seatedCar != car || remote.seatedSeat != remote.seat)
            {
                // Usually the replayed Use_Actor animation got it there already
                if (!SitsIn(car, remote.seat, puppet))
                {
                    if (!MayTakeSeat(car, remote.seat, id, puppet))
                        continue;
                    players::HolsterPuppet(id);
                    puppet->Intern_UseCar(car, remote.seat);
                }
                remote.seatedPuppet = puppet;
                remote.seatedCar = car;
                remote.seatedSeat = remote.seat;
                LOG_IF(Cars, "player %u sits in \"%s\" (copy of %u), seat %d", id, remote.car.name, remote.car.owner, remote.seat);
            }

            // Only the one behind the wheel here gets to move the car
            if (drives && SitsIn(car, kDriverSeat, puppet))
                ApplyState(car, remote, dt);
        }
    }

    bool IsSeated(uint8_t id)
    {
        return id < net::kMaxPlayers && g_cars[id].seatedPuppet != nullptr;
    }

    bool CaptureLocalCar(net::CarStateMsg& out)
    {
        MafiaSDK::C_Player* player = LocalPlayer();
        MafiaSDK::C_Car* car = game::CarOf(player);
        if (!car || !SitsIn(car, kDriverSeat, player))
            return false;

        DescribeCar(car, out.car);
        CaptureMotion(car, out.motion);
        return true;
    }

    bool CaptureParkedCar(net::CarStateMsg& out)
    {
        // The car may be gone (exploded and cleaned up, mission scripts), and the pointer with it: looked up by name
        MafiaSDK::C_Actor* actor = g_personalCar && g_personalCarName[0] ? game::Mission()->FindActorByName(g_personalCarName) : nullptr;
        MafiaSDK::C_Car* car = g_personalCar;
        if (!IsCar(actor) || reinterpret_cast<MafiaSDK::C_Car*>(actor) != car || car->GetOwner(kDriverSeat) != 0)
            return false;
        // Exploded, it stays, hidden, where its wreck is: a newcomer would get a whole one
        if (!(game::Field<uint32_t>(car->GetInterface()->entity.frame, game::kFrameFlags) & 1))
            return false;

        DescribeCar(car, out.car);
        CaptureMotion(car, out.motion);
        out.parked = 1;
        return true;
    }

    void CaptureLocalSeat(net::PlayerStateMsg& state)
    {
        state.seat = -1;
        MafiaSDK::C_Player* player = LocalPlayer();
        MafiaSDK::C_Car* car = game::CarOf(player);
        if (!car)
            return;

        for (int seat = 0; seat < kSeatCount; ++seat)
        {
            if (SitsIn(car, seat, player))
            {
                state.seat = static_cast<int8_t>(seat);
                break;
            }
        }
        DescribeCar(car, state.car);
    }

    namespace
    {
        DWORD g_lastCarSent = 0;
        DWORD g_lastParkedCarSent = 0;

        bool Init()
        {
            net::On<net::PlayerStateMsg>(OnPlayerState);
            net::On<net::CarStateMsg>(OnCarState);
            net::On<net::UseCarMsg>(OnUseCar);
            net::On<net::CarJackMsg>(OnCarJack);
            return game::Hook(game::kHumanUseActor, &UseActorHook, &g_useActor)
                && game::Hook(game::kHumanThrowFromCar, &ThrowFromCarHook, &g_throwFromCar);
        }

        void Tick(float dt)
        {
            Update(dt);

            const DWORD now = GetTickCount();
            if (now - g_lastCarSent < kCarSendInterval)
                return;
            g_lastCarSent = now;
            net::CarStateMsg car;
            if (CaptureLocalCar(car))
                net::Send(car);
            else if (now - g_lastParkedCarSent >= kParkedCarInterval && CaptureParkedCar(car))
            {
                g_lastParkedCarSent = now;
                net::Send(car);
            }
        }
    }

    const Module kModule = {"vehicles", Init, Tick, OnMissionLoaded, OnPlayerLeft};
}
