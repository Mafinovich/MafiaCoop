#include "ai_humans.h"

#include <cmath>
#include <cstdio>
#include <cstring>
#include <unordered_map>

#include "../arms.h"
#include "../combat.h"
#include "../entities/entities.h"
#include "../game/engine.h"
#include "../log.h"
#include "../net/session.h"
#include "../players/remote_players.h"
#include "../vehicles/remote_cars.h"
#include "pedestrians.h"
#include "traffic.h"

namespace coop::traffic
{
    namespace
    {
        using game::Field;
        using game::ToNet;
        using game::ToVector;

        constexpr float kSnapDistance = 5.0f;
        constexpr float kSmoothing = 12.0f;
        constexpr float kMaxExtrapolation = 0.3f;  // s
        constexpr DWORD kAnimLocalStuckMs = 500;  // as for puppets: the engine walks animStateLocal along itself
        constexpr DWORD kSpeedSampleMs = 100;

        bool IsHost()
        {
            return net::GetMode() == net::Mode::Host;
        }

        bool IsTemporaryActor(uintptr_t actor)
        {
            uintptr_t* actors = nullptr;
            const size_t count = game::TemporaryActors(actors);
            for (size_t i = 0; i < count; ++i)
                if (actors[i] == actor)
                    return true;
            return false;
        }

        // --- host ---

        struct Watched
        {
            uint16_t car = 0;
            int8_t seat = -1;
            uint16_t pedestrian = 0;  // or the pedestrian entity it was
            std::vector<net::AiHumanHitReactMsg> pending;  // hits before it had an entity id (the one that made it)
            S_vector anchor{};
            DWORD anchorAt = 0;
            S_vector velocity{};
            uint8_t animSeq = 0;
            uint8_t animLoop = 0;
            char anim[48] = {};
            DWORD lastLog = 0;
        };

        // The AI humans that are entities, by actor
        std::unordered_map<uintptr_t, Watched> g_humans;

        using PlayAnimFn = int(__fastcall*)(void*, void*, const char*, int, int);
        PlayAnimFn g_playAnim = nullptr;

        // What the host's AI plays on top of its anim state (panic, cowering...) is a Do_PlayAnim of its own
        int __fastcall PlayAnimHook(void* human, void* edx, const char* file, int loop, int b)
        {
            if (!g_humans.empty() && file)
            {
                const auto it = g_humans.find(reinterpret_cast<uintptr_t>(human));
                if (it != g_humans.end())
                {
                    Watched& watched = it->second;
                    strncpy(watched.anim, file, sizeof(watched.anim) - 1);
                    watched.animLoop = static_cast<uint8_t>(loop);
                    ++watched.animSeq;
                    LOG_IF(Traffic, "AI human %p plays %s (loop %d, %d)", human, file, loop, b);
                }
            }
            return g_playAnim(human, edx, file, loop, b);
        }

        void LogHuman(uintptr_t actor, Watched& watched, DWORD now)
        {
            if (!log::Enabled(log::Category::Traffic) || now - watched.lastLog < 500)
                return;
            watched.lastLog = now;
            auto* human = reinterpret_cast<MafiaSDK::C_Human*>(actor)->GetInterface();
            const S_vector model = human->entity.frame ? human->entity.frame->GetInterface()->position : S_vector{};
            LOG("AI human %p model (%.1f, %.1f, %.1f) at (%.1f, %.1f, %.1f) speed %.1f anim %u/%u mode %u/%u duck %d action %d health %.0f car %p/%p",
                reinterpret_cast<void*>(actor), model.x, model.y, model.z, human->entity.position.x, human->entity.position.y, human->entity.position.z,
                std::sqrt(watched.velocity.x * watched.velocity.x + watched.velocity.z * watched.velocity.z), human->animState,
                human->animStateLocal, human->isInAnimWithCar, human->isInAnimWithCarLocal, human->isDucking,
                Field<int32_t>(reinterpret_cast<void*>(actor), game::kHumanAction), human->health, human->playersCar,
                human->carLeavingOrEntering);
        }

        void Enumerate(std::vector<entities::NativeObject>& out)
        {
            const DWORD now = GetTickCount();
            for (auto it = g_humans.begin(); it != g_humans.end();)
            {
                // The engine removes it in its own time (far away, a mission end): gone from its actors
                if (!IsTemporaryActor(it->first))
                {
                    LOG_IF(Traffic, "AI human %p is gone", reinterpret_cast<void*>(it->first));
                    it = g_humans.erase(it);
                    continue;
                }
                const S_vector position = reinterpret_cast<MafiaSDK::C_Human*>(it->first)->GetInterface()->entity.position;
                out.push_back({it->first, position});

                Watched& watched = it->second;
                // Its spawn went out last tick: now the hits it took before can follow
                entities::EntityId id = 0;
                if (!watched.pending.empty() && entities::IdOf(net::EntityKind::AiHuman, it->first, id))
                {
                    for (net::AiHumanHitReactMsg& react : watched.pending)
                    {
                        react.entity = id;
                        net::Send(react);
                    }
                    LOG_IF(Traffic, "AI human %u: %u early hits sent", id, static_cast<unsigned>(watched.pending.size()));
                    watched.pending.clear();
                }
                if (now - watched.anchorAt >= kSpeedSampleMs)
                {
                    const float dt = (now - watched.anchorAt) / 1000.0f;
                    if (watched.anchorAt)
                        watched.velocity = {(position.x - watched.anchor.x) / dt, (position.y - watched.anchor.y) / dt,
                                            (position.z - watched.anchor.z) / dt};
                    watched.anchor = position;
                    watched.anchorAt = now;
                }
                LogHuman(it->first, watched, now);
                ++it;
            }
        }

        bool Describe(uintptr_t actor, net::EntitySpawnMsg& spawn)
        {
            auto* human = reinterpret_cast<MafiaSDK::C_Human*>(actor)->GetInterface();
            const char* model = human->entity.frame ? game::FrameModel(human->entity.frame) : nullptr;
            if (!model)
                return false;
            strncpy(spawn.model, game::WithoutDirectory(model), net::kCarNameLength - 1);
            spawn.motion.position = ToNet(human->entity.position);
            spawn.motion.forward = ToNet(human->entity.rotation);
            const auto it = g_humans.find(actor);
            if (it != g_humans.end() && it->second.pedestrian)
            {
                spawn.from = it->second.pedestrian;
                spawn.fromKind = net::EntityKind::Pedestrian;
            }
            else if (it != g_humans.end() && it->second.car)
            {
                spawn.from = it->second.car;
                spawn.fromSeat = it->second.seat;
                spawn.fromKind = net::EntityKind::TrafficCar;
            }
            return true;
        }

        void SendState(uintptr_t actor, entities::EntityId id, uint8_t to)
        {
            const auto it = g_humans.find(actor);
            if (it == g_humans.end())
                return;
            const Watched& watched = it->second;
            auto* human = reinterpret_cast<MafiaSDK::C_Human*>(actor)->GetInterface();

            net::AiHumanStateMsg state;
            state.to = to;
            state.entity = id;
            state.position = ToNet(human->entity.position);
            state.rotation = ToNet(human->entity.rotation);
            state.velocity = ToNet(watched.velocity);
            state.health = human->health;
            if (human->health <= 0.0f)
                state.deathAnim = static_cast<int16_t>(Field<int32_t>(reinterpret_cast<void*>(actor), game::kHumanAction));
            state.animState = human->animStateLocal;
            state.animMode = human->isInAnimWithCarLocal;
            state.ducking = human->isDucking;
            state.animSeq = watched.animSeq;
            state.animLoop = watched.animLoop;
            memcpy(state.anim, watched.anim, sizeof(state.anim));
            const void* object = reinterpret_cast<void*>(actor);
            const uint16_t inHand = Field<uint16_t>(object, game::kHumanItemInHand);
            state.weapon = inHand < 256 ? static_cast<uint8_t>(inHand) : 0;
            state.aiming = Field<uint8_t>(object, game::kHumanAiming);
            state.reloading = arms::Reloads(object);
            state.poseFlags = static_cast<uint8_t>(Field<int32_t>(object, game::kHumanPoseFlags));
            state.pose = ToNet(Field<S_vector>(object, game::kHumanPose));
            state.ammo = static_cast<uint16_t>(Field<int32_t>(object, game::kHumanAmmoInHand));
            state.reserve = static_cast<uint16_t>(Field<int32_t>(object, game::kHumanReserveInHand));
            net::Send(state);
        }

        // --- client ---

        struct Replica
        {
            MafiaSDK::C_Human* human = nullptr;
            net::AiHumanStateMsg state;
            bool hasState = false;
            DWORD receivedAt = 0;
            int playedSeq = -1;
            DWORD animLocalStuckSince = 0;
            DWORD lastLog = 0;
            bool dead = false;       // played its death (the host's fatal hit) or dropped dead
            DWORD deathSeenAt = 0;   // the host's state says dead, the fatal hit has not come yet
            uint8_t reactionAnim = 0;  // a replayed hit's reaction plays: the host's anim state is held off it
            DWORD reactionUntil = 0;
            bool hostReloading = false;
            bool hit = false;  // took a hit, maybe while being thrown out (which the hit cuts, as on the host)
        };

        // How long a dead one waits for the fatal hit before it just drops dead, as puppets do
        constexpr DWORD kFatalHitWaitMs = 500;
        constexpr DWORD kMaxReactionMs = 1500;

        void* SpawnReplica(entities::EntityId id, const net::EntitySpawnMsg& spawn)
        {
            // Thrown out of a replica by a puppet or by us: the human of ours that fell out is this one; a pedestrian
            // the host's engine made an AI human of: our replica's human
            MafiaSDK::C_Human* human = nullptr;
            if (spawn.fromKind == net::EntityKind::Pedestrian)
            {
                human = TakePedestrianHuman(spawn.from);
                if (human)
                    LOG_IF(Traffic, "AI human %u is our pedestrian %u", id, spawn.from);
            }
            else if (spawn.from)
            {
                human = TakeThrownHuman(spawn.from, spawn.fromSeat);
                if (human)
                    LOG_IF(Traffic, "AI human %u is our driver thrown out of traffic car %u", id, spawn.from);
            }
            if (!human)
            {
                char name[32];
                sprintf(name, "aihuman#%u", id);
                human = game::CreateHuman(spawn.model, name, ToVector(spawn.motion.position));
                if (!human)
                {
                    LOG("cannot load AI human model %s", spawn.model);
                    return nullptr;
                }
                human->GetInterface()->entity.rotation = ToVector(spawn.motion.forward);
                LOG_IF(Traffic, "AI human %u appears: %s (from kind %d, %u)", id, spawn.model, static_cast<int>(spawn.fromKind),
                    spawn.from);
            }
            arms::StartOver(human);  // what it holds is in its hands from the start
            auto* replica = new Replica{human};
            replica->state.position = spawn.motion.position;
            replica->state.rotation = spawn.motion.forward;
            replica->receivedAt = GetTickCount();
            return replica;
        }

        void DestroyReplica(void* handle, bool actorsAlive)
        {
            auto* replica = static_cast<Replica*>(handle);
            if (actorsAlive)
                game::DeleteHuman(replica->human);
            delete replica;
        }

        uintptr_t ReplicaObject(void* handle)
        {
            return reinterpret_cast<uintptr_t>(static_cast<Replica*>(handle)->human);
        }

        void Lie(Replica& replica)
        {
            combat::KillPuppet(replica.human, replica.state.deathAnim);
            replica.dead = true;
        }

        void OnState(const net::AiHumanStateMsg& state)
        {
            if (auto* replica = static_cast<Replica*>(entities::FindReplica(net::EntityKind::AiHuman, state.entity)))
            {
                // Dead before we came: no hit will follow, it lies as it does for the host
                const bool corpse = !replica->hasState && !replica->dead && !replica->hit && state.health <= 0.0f
                    && !game::CarOf(replica->human) && !replica->human->GetInterface()->carLeavingOrEntering;
                replica->state = state;
                replica->state.anim[sizeof(state.anim) - 1] = 0;
                replica->hasState = true;
                replica->receivedAt = GetTickCount();
                if (corpse)
                {
                    auto& entity = replica->human->GetInterface()->entity;
                    entity.position = ToVector(state.position);
                    entity.rotation = ToVector(state.rotation);
                    game::TurnFrame(entity.frame, entity.position, entity.rotation);
                    Lie(*replica);
                    LOG_IF(Traffic, "AI human replica %u lies dead already, anim %d", state.entity, state.deathAnim);
                }
            }
        }

        bool PlaysReaction(Replica& replica, DWORD now)
        {
            const auto* human = replica.human->GetInterface();
            if (replica.reactionAnim && now < replica.reactionUntil
                && (human->animState == replica.reactionAnim || human->animStateLocal == replica.reactionAnim))
                return true;
            replica.reactionAnim = 0;
            return false;
        }

        // The host's hit, replayed: the engine here plays the reaction or the death that fits it, as for puppets.
        // (Writing the host's death anim states does not do: a death is a chain of states this human would leave.)
        void OnHitReact(const net::AiHumanHitReactMsg& react)
        {
            auto* replica = static_cast<Replica*>(entities::FindReplica(net::EntityKind::AiHuman, react.entity));
            if (!replica)
                return;
            const auto* human = replica->human->GetInterface();
            if (replica->dead || (human->playersCar && !human->carLeavingOrEntering))
            {
                LOG_IF(Traffic, "AI human replica %u hit, not reacting (dead %d, in car %d)", react.entity, replica->dead,
                    human->playersCar || human->carLeavingOrEntering);
                return;
            }
            const net::AiHit& hit = react.hit;
            // Run over: with no car the engine knocks it away much farther than the host's
            void* car = react.attackerCar.kind != net::EntityKind::None || react.attackerCar.name[0]
                ? vehicles::FindCar(react.attackerCar) : nullptr;
            const int result = combat::ReplayHit(replica->human, react.fatal != 0, hit.hitType, ToVector(hit.direction),
                ToVector(hit.position), ToVector(hit.normal), hit.damage, hit.bodyPart, car);
            replica->hit = true;
            if (react.fatal)
                replica->dead = true;
            else
            {
                replica->reactionAnim = human->animState;
                replica->reactionUntil = GetTickCount() + kMaxReactionMs;
            }
            LOG_IF(Traffic, "AI human replica %u replays a %s hit: type %d, part %u, damage %.1f, car %p, result %d, anim %u",
                react.entity, react.fatal ? "fatal" : "", hit.hitType, hit.bodyPart, hit.damage, car, result, human->animState);
        }

        // Host: a client's player hit our AI human, from where its puppet stands
        void OnClientHit(const net::AiHumanHitMsg& msg)
        {
            void* human = reinterpret_cast<void*>(entities::ObjectOf(net::EntityKind::AiHuman, msg.entity));
            if (!human)
                return;
            const net::AiHit& hit = msg.hit;
            const S_vector direction = ToVector(hit.direction), position = ToVector(hit.position), normal = ToVector(hit.normal);
            void* attacker = players::PuppetOf(msg.id);
            const float before = static_cast<MafiaSDK::C_Human*>(human)->GetInterface()->health;
            const int result = combat::ApplyHit(human, hit.hitType, direction, position, normal, hit.damage, attacker, hit.bodyPart);
            LOG_IF(Traffic, "player %u hit AI human %u: type %d, damage %.1f, result %d", msg.id, msg.entity, hit.hitType,
                hit.damage, result);
            OnAiHumanHit(human, attacker, before, result, hit.hitType, &direction, &position, &normal, hit.damage, hit.bodyPart);
        }

        void FollowPosition(Replica& replica, DWORD now, float dt, bool turn)
        {
            MafiaSDK::C_Human_Interface* human = replica.human->GetInterface();
            const net::AiHumanStateMsg& state = replica.state;
            float age = (now - replica.receivedAt) / 1000.0f;
            age = age > kMaxExtrapolation ? kMaxExtrapolation : age;
            const S_vector target = {state.position.x + state.velocity.x * age, state.position.y + state.velocity.y * age,
                                     state.position.z + state.velocity.z * age};
            if (game::Distance(human->entity.position, target) > kSnapDistance)
            {
                human->entity.position = target;
                if (turn)
                    human->entity.rotation = ToVector(state.rotation);
            }
            else
            {
                const float t = 1.0f - std::exp(-kSmoothing * dt);
                human->entity.position = game::Lerp(human->entity.position, target, t);
                if (turn)
                    human->entity.rotation = game::Normalized(game::Lerp(human->entity.rotation, ToVector(state.rotation), t));
            }
        }

        // The weapon, aiming and reloads; the shots come by themselves (gunfire)
        void FollowArms(Replica& replica)
        {
            const net::AiHumanStateMsg& state = replica.state;
            MafiaSDK::C_Human* human = replica.human;
            arms::Follow(human, state.weapon);
            arms::Aim(human, state.aiming != 0);
            if ((state.poseFlags & game::kPoseNone) == 0 && state.poseFlags != 0)
                arms::SetPose(human, (state.poseFlags & game::kPoseAimed) != 0, ToVector(state.pose));

            if (state.reloading && !replica.hostReloading && state.weapon)
                arms::StartReload(human);
            else if (!state.reloading && arms::IsReloading(human))
                arms::EndReload(human);
            replica.hostReloading = state.reloading != 0;

            // Its real rounds, for whoever takes them from its body
            if (!state.reloading && Field<uint16_t>(human, game::kHumanItemInHand) == state.weapon)
            {
                Field<int32_t>(human, game::kHumanAmmoInHand) = state.ammo;
                Field<int32_t>(human, game::kHumanReserveInHand) = state.reserve;
            }
        }

        void Follow(Replica& replica, entities::EntityId id, DWORD now, float dt)
        {
            MafiaSDK::C_Human_Interface* human = replica.human->GetInterface();
            // Still being thrown out of the car here: the native throw plays to its end first, unless a hit cut it
            if (!replica.hasState || ((human->playersCar || human->carLeavingOrEntering) && !replica.hit))
                return;

            const net::AiHumanStateMsg& state = replica.state;
            if (log::Enabled(log::Category::Traffic) && now - replica.lastLog >= 500)
            {
                replica.lastLog = now;
                const S_vector model = human->entity.frame ? human->entity.frame->GetInterface()->position : S_vector{};
                LOG("AI human replica %u at (%.1f, %.1f, %.1f) model (%.1f, %.1f, %.1f) stream (%.1f, %.1f, %.1f) anim %u/%u (host %u) "
                    "action %d health %.0f dead %d reacting %d",
                    id, human->entity.position.x, human->entity.position.y, human->entity.position.z, model.x, model.y, model.z,
                    state.position.x, state.position.y, state.position.z, human->animState, human->animStateLocal, state.animState,
                    Field<int32_t>(replica.human, game::kHumanAction), state.health, replica.dead, replica.reactionAnim != 0);
            }
            // Dead, or reacting to a hit, it lies and turns by itself; it still ends up where the host's does
            const bool reacting = PlaysReaction(replica, now);
            FollowPosition(replica, now, dt, !replica.dead && !reacting && state.health > 0.0f);
            if (replica.dead)
                return;
            if (state.health <= 0.0f)
            {
                if (!replica.deathSeenAt)
                    replica.deathSeenAt = now;
                else if (now - replica.deathSeenAt > kFatalHitWaitMs)
                {
                    Lie(replica);
                    LOG_IF(Traffic, "AI human replica %u died with no fatal hit: dropped dead", id);
                }
                return;
            }
            replica.deathSeenAt = 0;
            if (reacting)
                return;

            if (replica.playedSeq != state.animSeq && state.anim[0])
            {
                replica.playedSeq = state.animSeq;
                reinterpret_cast<int(__fastcall*)(void*, void*, const char*, int, int)>(game::kHumanPlayAnim)(
                    replica.human, nullptr, state.anim, state.animLoop, 0);
                LOG_IF(Traffic, "AI human replica %u plays %s", id, state.anim);
            }

            // As for puppets: only the requested anim state is written, the engine plays the transitions
            human->animState = state.animState;
            human->isInAnimWithCar = state.animMode;
            if (human->animStateLocal == state.animState && human->isInAnimWithCarLocal == state.animMode)
                replica.animLocalStuckSince = 0;
            else if (!replica.animLocalStuckSince)
                replica.animLocalStuckSince = now;
            else if (now - replica.animLocalStuckSince > kAnimLocalStuckMs)
            {
                human->animStateLocal = state.animState;
                human->isInAnimWithCarLocal = state.animMode;
                replica.animLocalStuckSince = 0;
            }
            human->isDucking = state.ducking != 0;
            FollowArms(replica);
        }

        bool Init()
        {
            entities::RegisterKind(net::EntityKind::AiHuman,
                {Enumerate, Describe, SendState, SpawnReplica, DestroyReplica, ReplicaObject});
            net::On<net::AiHumanStateMsg>(OnState);
            net::On<net::AiHumanHitReactMsg>(OnHitReact);
            net::On<net::AiHumanHitMsg>(OnClientHit);
            return game::Hook(game::kHumanPlayAnim, &PlayAnimHook, &g_playAnim);
        }

        void Tick(float dt)
        {
            const DWORD now = GetTickCount();
            entities::ForEachReplica(net::EntityKind::AiHuman, [&](entities::EntityId id, void* handle) {
                Follow(*static_cast<Replica*>(handle), id, now, dt);
            });
        }

        void OnMissionLoaded()
        {
            g_humans.clear();
        }
    }

    ThrowWatch BeforeThrow(void* car, int seat)
    {
        ThrowWatch watch;
        if (!IsHost() || !car)
            return watch;
        entities::EntityId id = 0;
        if (!entities::IdOf(net::EntityKind::TrafficCar, reinterpret_cast<uintptr_t>(car), id))
            return watch;
        watch.car = id;
        watch.seat = seat;
        watch.actors = game::TemporaryActorCount();
        return watch;
    }

    void AfterThrow(const ThrowWatch& watch)
    {
        if (!watch.car)
            return;
        uintptr_t* actors = nullptr;
        const size_t count = game::TemporaryActors(actors);
        for (size_t i = watch.actors; i < count; ++i)
        {
            if (!game::IsActorOfType(actors[i], game::kActorEnemy))
                continue;
            Watched& watched = g_humans[actors[i]];
            watched = {};
            watched.car = watch.car;
            watched.seat = static_cast<int8_t>(watch.seat);
            LOG("traffic car %u: its driver thrown out is AI human %p", watch.car, reinterpret_cast<void*>(actors[i]));
        }
    }

    bool AdoptPedestrianHuman(uint16_t pedestrian)
    {
        if (!IsHost())
            return false;
        uintptr_t* actors = nullptr;
        for (size_t i = game::TemporaryActors(actors); i-- > 0;)
        {
            if (!game::IsActorOfType(actors[i], game::kActorEnemy) || g_humans.count(actors[i]))
                continue;
            Watched& watched = g_humans[actors[i]];
            watched = {};
            watched.pedestrian = pedestrian;
            LOG("pedestrian %u became AI human %p", pedestrian, reinterpret_cast<void*>(actors[i]));
            return true;
        }
        LOG("pedestrian %u became an AI human we cannot find", pedestrian);
        return false;
    }

    void AdoptCrewHuman(void* human, uint16_t car, int seat)
    {
        if (!IsHost() || g_humans.count(reinterpret_cast<uintptr_t>(human)))
            return;
        Watched& watched = g_humans[reinterpret_cast<uintptr_t>(human)];
        watched.car = car;
        watched.seat = static_cast<int8_t>(seat);
        LOG("traffic car %u: seat %d got out, AI human %p", car, seat, human);
    }

    void ForgetAiHuman(void* human)
    {
        g_humans.erase(reinterpret_cast<uintptr_t>(human));
    }

    bool IsTemporaryActor(const void* actor)
    {
        return IsTemporaryActor(reinterpret_cast<uintptr_t>(actor));
    }

    MafiaSDK::C_Human* TakeAiHuman(uint16_t entity)
    {
        auto* replica = static_cast<Replica*>(entities::ReleaseReplica(net::EntityKind::AiHuman, entity));
        if (!replica)
            return nullptr;
        MafiaSDK::C_Human* human = replica->human;
        delete replica;
        return human;
    }

    bool RefOf(const void* human, net::HumanRef& ref)
    {
        entities::EntityId id = 0;
        if (human && entities::IdOf(net::EntityKind::AiHuman, reinterpret_cast<uintptr_t>(human), id))
        {
            ref = {net::EntityKind::AiHuman, id, -1};
            return true;
        }
        int seat = -1;
        if (!SeatOf(human, id, seat))
            return false;
        ref = {net::EntityKind::TrafficCar, id, static_cast<int8_t>(seat)};
        return true;
    }

    MafiaSDK::C_Human* HumanOf(const net::HumanRef& ref)
    {
        if (ref.kind == net::EntityKind::AiHuman)
            return reinterpret_cast<MafiaSDK::C_Human*>(entities::ObjectOf(net::EntityKind::AiHuman, ref.entity));
        return ref.kind == net::EntityKind::TrafficCar ? SeatedReplica(ref.entity, ref.seat) : nullptr;
    }

    AiHumanRole AiHumanOf(const void* human)
    {
        if (!human)
            return AiHumanRole::None;
        // The host's: also one with no entity id yet (made a moment ago; the hit that made it comes now)
        if (IsHost())
            return g_humans.count(reinterpret_cast<uintptr_t>(human)) ? AiHumanRole::Real : AiHumanRole::None;
        entities::EntityId id = 0;
        return entities::IdOf(net::EntityKind::AiHuman, reinterpret_cast<uintptr_t>(human), id) ? AiHumanRole::Replica
                                                                                                : AiHumanRole::None;
    }

    net::AiHit ToAiHit(int hitType, const S_vector* direction, const S_vector* position, const S_vector* normal, float damage,
        unsigned long bodyPart)
    {
        net::AiHit hit;
        hit.hitType = hitType;
        hit.direction = direction ? ToNet(*direction) : net::Vec3{};
        hit.position = position ? ToNet(*position) : net::Vec3{};
        hit.normal = normal ? ToNet(*normal) : net::Vec3{};
        hit.damage = damage;
        hit.bodyPart = static_cast<uint32_t>(bodyPart);
        return hit;
    }

    void OnAiHumanHit(void* human, void* attacker, float healthBefore, int result, int hitType, const S_vector* direction,
        const S_vector* position, const S_vector* normal, float damage, unsigned long bodyPart)
    {
        entities::EntityId id = 0;
        const bool hasId = entities::IdOf(net::EntityKind::AiHuman, reinterpret_cast<uintptr_t>(human), id);
        const auto watched = g_humans.find(reinterpret_cast<uintptr_t>(human));
        if (!hasId && watched == g_humans.end())
            return;
        const float health = static_cast<MafiaSDK::C_Human*>(human)->GetInterface()->health;
        const int attackerType = attacker ? Field<int32_t>(attacker, game::kActorType) : -1;
        LOG_IF(Traffic, "AI human %u hit: type %d, part %lu, damage %.1f, attacker %p (type %d, player %u), result %d, health %.1f -> %.1f",
            id, hitType, bodyPart, damage, attacker, attackerType, players::PuppetOwner(attacker), result, healthBefore, health);
        if ((!result && health >= healthBefore) || healthBefore <= 0.0f)
            return;
        net::AiHumanHitReactMsg react;
        react.entity = id;
        react.fatal = health <= 0.0f;
        react.hit = ToAiHit(hitType, direction, position, normal, damage, bodyPart);
        if (attacker && Field<int32_t>(attacker, game::kActorType) == game::kActorCar)
            vehicles::DescribeCarRef(attacker, react.attackerCar);
        if (hasId)
            net::Send(react);
        else
            watched->second.pending.push_back(react);
    }

    void SendAiHumanHit(void* human, int hitType, const S_vector* direction, const S_vector* position, const S_vector* normal,
        float damage, unsigned long bodyPart)
    {
        entities::EntityId id = 0;
        if (!entities::IdOf(net::EntityKind::AiHuman, reinterpret_cast<uintptr_t>(human), id))
            return;
        net::AiHumanHitMsg msg;
        msg.entity = id;
        msg.hit = ToAiHit(hitType, direction, position, normal, damage, bodyPart);
        net::Send(msg);
        LOG_IF(Traffic, "we hit AI human %u: type %d, damage %.1f", id, hitType, damage);
    }

    const Module kAiHumansModule = {"ai humans", Init, Tick, OnMissionLoaded, nullptr};
}
