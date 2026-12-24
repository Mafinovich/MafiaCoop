#include "pedestrians.h"

#include <cmath>
#include <cstdio>
#include <cstring>
#include <unordered_map>

#include "../combat.h"
#include "../entities/entities.h"
#include "../game/engine.h"
#include "../log.h"
#include "../net/session.h"
#include "../players/remote_players.h"
#include "../vehicles/remote_cars.h"
#include "ai_humans.h"

namespace coop::traffic
{
    namespace
    {
        using game::Field;
        using game::ToNet;
        using game::ToVector;

        constexpr size_t kMaxPedestrians = 256;  // a longer list is not the list we think it is
        constexpr float kSnapDistance = 5.0f;
        constexpr float kSmoothing = 12.0f;
        constexpr float kMaxExtrapolation = 0.3f;  // s

        // --- host ---

        // Speed from how far it got since the last sample: frames come faster than the tick count changes
        constexpr DWORD kSpeedSampleMs = 100;

        struct Observed
        {
            S_vector anchor{};
            DWORD anchorAt = 0;
            S_vector velocity{};
        };

        // Per live pedestrian, for its speed
        std::unordered_map<uintptr_t, Observed> g_observed;

        void* ModelOf(uintptr_t element)
        {
            return Field<void*>(reinterpret_cast<void*>(element), game::kElementModel);
        }

        S_vector Forward(void* frame)
        {
            const float* matrix = &Field<float>(frame, game::kFrameMatrix);
            S_vector forward{matrix[8], 0.0f, matrix[10]};
            const float length = std::sqrt(forward.x * forward.x + forward.z * forward.z);
            return length > 1e-4f ? S_vector{forward.x / length, 0.0f, forward.z / length} : S_vector{0.0f, 0.0f, 1.0f};
        }

        void Enumerate(std::vector<entities::NativeObject>& out)
        {
            const auto* vector = reinterpret_cast<uintptr_t* const*>(game::kPedestrians);  // begin, end
            const uintptr_t* begin = vector[0];
            const uintptr_t* end = vector[1];
            if (!begin || end < begin || static_cast<size_t>(end - begin) > kMaxPedestrians)
                return;

            const DWORD now = GetTickCount();
            std::unordered_map<uintptr_t, Observed> observed;
            for (const uintptr_t* element = begin; element != end; ++element)
            {
                void* frame = *element ? ModelOf(*element) : nullptr;
                if (!frame || !Field<uint8_t>(reinterpret_cast<void*>(*element), game::kElementActive))
                    continue;
                const S_vector position = reinterpret_cast<MafiaSDK::I3D_Frame*>(frame)->GetInterface()->position;
                out.push_back({*element, position});

                const auto before = g_observed.find(*element);
                Observed sample = before != g_observed.end() ? before->second : Observed{position, now, {}};
                if (now - sample.anchorAt >= kSpeedSampleMs)
                {
                    const float dt = (now - sample.anchorAt) / 1000.0f;
                    sample.velocity = {(position.x - sample.anchor.x) / dt, (position.y - sample.anchor.y) / dt,
                                       (position.z - sample.anchor.z) / dt};
                    sample.anchor = position;
                    sample.anchorAt = now;
                }
                observed[*element] = sample;
            }
            g_observed.swap(observed);
        }

        bool Describe(uintptr_t element, net::EntitySpawnMsg& spawn)
        {
            void* frame = ModelOf(element);
            const char* model = frame ? game::FrameModel(frame) : nullptr;
            if (!model)
                return false;
            strncpy(spawn.model, game::WithoutDirectory(model), net::kCarNameLength - 1);
            spawn.motion.position = ToNet(reinterpret_cast<MafiaSDK::I3D_Frame*>(frame)->GetInterface()->position);
            spawn.motion.forward = ToNet(Forward(frame));
            return true;
        }

        void SendState(uintptr_t element, entities::EntityId id, uint8_t to)
        {
            void* frame = ModelOf(element);
            if (!frame)
                return;
            const auto observed = g_observed.find(element);
            const S_vector velocity = observed != g_observed.end() ? observed->second.velocity : S_vector{};

            net::PedestrianStateMsg state;
            state.to = to;
            state.entity = id;
            state.position = ToNet(reinterpret_cast<MafiaSDK::I3D_Frame*>(frame)->GetInterface()->position);
            state.forward = ToNet(Forward(frame));
            state.velocity = ToNet(velocity);
            const auto* data = reinterpret_cast<void*>(element);
            state.anim = static_cast<int16_t>(Field<int32_t>(data, game::kElementAnim));
            state.walkStyle = static_cast<uint8_t>(Field<int32_t>(data, game::kElementWalkStyle));
            state.woman = Field<uint8_t>(data, game::kElementWoman);
            state.loop = Field<uint8_t>(data, game::kElementAnimLoop);
            state.dead = Field<float>(data, game::kElementHealth) <= 0.0f;
            net::Send(state);
        }

        // --- client ---

        struct Replica
        {
            MafiaSDK::C_Human* human = nullptr;
            net::PedestrianStateMsg state;
            DWORD receivedAt = 0;
            int playing = -2;  // anim | style << 8 | woman << 16 of what it plays, -2 = nothing yet
            bool hasState = false;
            bool dead = false;      // played its death as a human (the host's fatal hit) or dropped dead
            DWORD deathSeenAt = 0;  // the host's says dead, the fatal hit has not come yet
            DWORD lastCarHit = 0;   // our car's run-over, sent at most every kCarHitIntervalMs
        };

        constexpr DWORD kFatalHitWaitMs = 500;
        constexpr DWORD kCarHitIntervalMs = 250;

        // The file C_traffic_element::SetAnim plays for an animation (0x459450)
        const char* AnimFile(const net::PedestrianStateMsg& state)
        {
            // The game's own strings: the names are easy to get wrong ("walk woman1.i3d")
            constexpr size_t kStyles = sizeof(game::kPedestrianWalkFiles) / sizeof(game::kPedestrianWalkFiles[0]);
            if (state.anim == game::kElementAnimWalk)
            {
                if (state.woman == 1)
                    return reinterpret_cast<const char*>(game::kPedestrianWomanWalkFile);
                return state.walkStyle < kStyles ? reinterpret_cast<const char*>(game::kPedestrianWalkFiles[state.walkStyle]) : nullptr;
            }
            const int index = reinterpret_cast<int(__fastcall*)(int)>(game::kPedestrianAnimIndex)(state.anim);
            return index < 0 ? nullptr : *reinterpret_cast<const char* const*>(game::kPedestrianAnimFiles + index * 8);
        }

        int PlayedAs(const net::PedestrianStateMsg& state) { return state.anim | state.walkStyle << 8 | state.woman << 16; }

        // The pedestrian's own animations (walk styles, gestures, jumping away from a car) come from its
        // animation machine; a human has the same one, played the way the pedestrian plays it
        void PlayAnim(Replica& replica)
        {
            const net::PedestrianStateMsg& state = replica.state;
            const int playing = PlayedAs(state);
            if (state.anim < 0 || playing == replica.playing)
                return;
            replica.playing = playing;
            const char* file = AnimFile(state);
            if (!file)
                return;
            reinterpret_cast<int(__fastcall*)(void*, void*, const char*, int, int)>(game::kHumanPlayAnim)(
                replica.human, nullptr, file, state.loop, 0);
            LOG_IF(Traffic, "pedestrian replica plays %s (anim %d)", file, state.anim);
        }

        // As the host's lies: the last frame of the element's death animation, which then must not play from its start
        void Lie(Replica& replica)
        {
            combat::KillPuppet(replica.human, replica.state.anim);
            replica.playing = PlayedAs(replica.state);
            replica.dead = true;
        }

        void* SpawnReplica(entities::EntityId id, const net::EntitySpawnMsg& spawn)
        {
            char name[32];
            sprintf(name, "pedestrian#%u", id);
            MafiaSDK::C_Human* human = game::CreateHuman(spawn.model, name, ToVector(spawn.motion.position));
            if (!human)
            {
                LOG("cannot load pedestrian model %s", spawn.model);
                return nullptr;
            }
            human->GetInterface()->entity.rotation = ToVector(spawn.motion.forward);
            auto* replica = new Replica{human};
            replica->state.position = spawn.motion.position;
            replica->state.forward = spawn.motion.forward;
            replica->receivedAt = GetTickCount();
            LOG_IF(Traffic, "pedestrian %u appears: %s", id, spawn.model);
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

        // --- hits (host) ---

        bool IsHost()
        {
            return net::GetMode() == net::Mode::Host;
        }

        using ElementHitFn = int(__fastcall*)(void*, void*, int, const S_vector*, int, void*, float);
        using DeactivateFn = void(__fastcall*)(void*, void*);
        using ProxyHitFn = int(__fastcall*)(void*, void*, int, const S_vector*, const S_vector*, const S_vector*, float, void*,
            unsigned long, void*);
        ElementHitFn g_elementHit = nullptr;
        DeactivateFn g_deactivate = nullptr;

        // Every hit on a pedestrian: a puppet's replayed bullets are left to its owner's game, which sends them
        int __fastcall ElementHitHook(void* element, void* edx, int hitType, const S_vector* direction, int bodyPart, void* attacker,
            float damage)
        {
            if (!IsHost())
                return g_elementHit(element, edx, hitType, direction, bodyPart, attacker, damage);
            entities::EntityId id = 0;
            entities::IdOf(net::EntityKind::Pedestrian, reinterpret_cast<uintptr_t>(element), id);
            const uint8_t owner = attacker ? players::PuppetOwner(attacker) : players::kNoPlayer;
            if (owner != players::kNoPlayer && !combat::ApplyingClientHit())
            {
                LOG_IF(Traffic, "pedestrian %u hit by player %u's puppet (type %d, damage %.1f): left to their game", id, owner,
                    hitType, damage);
                return 0;
            }
            const uint8_t kind = Field<uint8_t>(element, game::kElementKind);
            const float before = Field<float>(element, game::kElementHealth);
            // A client's car (its puppet drives our replica of it) hurts the way our player's car does: the engine
            // takes the health only for a car the local player drives. Taken here, before Hit: no lower than 0, as Hit
            // ignores one below 0 (already dead) and kills one below 0.5 (health -1, collision out, death anim).
            const int attackerType = attacker ? Field<int32_t>(attacker, game::kActorType) : -1;
            if (hitType == game::kElementHitCar && attackerType == game::kActorCar && kind != 4 && before >= 0.0f)
            {
                void* driver = reinterpret_cast<void*>(static_cast<MafiaSDK::C_Car*>(attacker)->GetOwner(game::kDriverSeat));
                if (driver && players::PuppetOwner(driver) != players::kNoPlayer)
                    Field<float>(element, game::kElementHealth) = before > damage ? before - damage : 0.0f;
            }
            const int result = g_elementHit(element, edx, hitType, direction, bodyPart, attacker, damage);
            // Kind 4 became an AI human in there, and a free element may be deleted with it: nothing more to read
            if (kind != 4 && id && before > 0.0f && Field<float>(element, game::kElementHealth) <= 0.0f)
            {
                net::PedestrianHitReactMsg react;
                react.entity = id;
                react.hit = ToAiHit(hitType, direction, nullptr, nullptr, damage, static_cast<unsigned long>(bodyPart));
                if (attackerType == game::kActorCar)
                    vehicles::DescribeCarRef(attacker, react.attackerCar);
                net::Send(react);
            }
            if (kind == 4)
                LOG_IF(Traffic, "pedestrian %u (kind 4) hit: type %d, part %d, damage %.1f, attacker %p (type %d, player %u)", id,
                    hitType, bodyPart, damage, attacker, attackerType, owner);
            else
                LOG_IF(Traffic, "pedestrian %u (kind %u) hit: type %d, part %d, damage %.1f, attacker %p (type %d, player %u), "
                    "health %.1f -> %.1f, anim %d -> %d", id, kind, hitType, bodyPart, damage, attacker, attackerType, owner, before,
                    Field<float>(element, game::kElementHealth), Field<int32_t>(element, game::kElementAnim),
                    Field<int32_t>(element, game::kElementAnimWanted));
            return result;
        }

        // A pedestrian the engine made an AI human of (hit, or scared by a shot) goes away right after: that human
        // goes on as an AI human entity, every replica keeps its human
        void __fastcall DeactivateHook(void* element, void* edx)
        {
            entities::EntityId id = 0;
            if (IsHost() && Field<uint8_t>(element, game::kElementBecameHuman)
                && entities::IdOf(net::EntityKind::Pedestrian, reinterpret_cast<uintptr_t>(element), id) && AdoptPedestrianHuman(id))
                entities::Handover(net::EntityKind::Pedestrian, reinterpret_cast<uintptr_t>(element));
            g_deactivate(element, edx);
        }

        // A client's player hit our pedestrian: it takes the hit the way a bullet's would come, from their puppet
        void OnClientHit(const net::PedestrianHitMsg& msg)
        {
            void* element = reinterpret_cast<void*>(entities::ObjectOf(net::EntityKind::Pedestrian, msg.entity));
            void* frame = element && Field<uint8_t>(element, game::kElementActive) ? ModelOf(reinterpret_cast<uintptr_t>(element)) : nullptr;
            if (!frame)
            {
                LOG_IF(Traffic, "player %u hit pedestrian %u, which is gone", msg.id, msg.entity);
                return;
            }
            const net::AiHit& hit = msg.hit;
            const S_vector direction = ToVector(hit.direction), position = ToVector(hit.position), normal = ToVector(hit.normal);
            void* attacker = players::PuppetOf(msg.id);
            combat::ClientHitScope scope;
            // Run over by their car: our replica of it hits the way a car's collision does (0x44CA50)
            if (msg.car.kind != net::EntityKind::None || msg.car.name[0])
            {
                void* car = vehicles::FindCar(msg.car);
                const float speed = std::sqrt(direction.x * direction.x + direction.y * direction.y + direction.z * direction.z);
                // One knocked down has no collision any more (Hit takes it, 0x5C38B0): a real car would not touch it
                const bool solid = Field<uint8_t>(element, game::kElementCollision) != 0;
                LOG_IF(Traffic, "player %u ran over pedestrian %u: car %p, speed %.1f, solid %d", msg.id, msg.entity, car, speed, solid);
                if (car && solid)
                    reinterpret_cast<ElementHitFn>(game::kElementHit)(element, nullptr, game::kElementHitCar, &direction,
                        game::kElementPartAny, car, speed * *reinterpret_cast<const float*>(game::kElementCarDamageScale));
                return;
            }
            LOG_IF(Traffic, "player %u hit pedestrian %u: type %d, part %u, damage %.1f, puppet %p", msg.id, msg.entity, hit.hitType,
                hit.bodyPart, hit.damage, attacker);
            // The proxy actor's Hit does not use `this`: it finds the element by its model frame
            reinterpret_cast<ProxyHitFn>(game::kPedestrianProxyHit)(nullptr, nullptr, hit.hitType, &direction, &position, &normal,
                hit.damage, attacker, hit.bodyPart, frame);
        }

        // The host's pedestrian died: ours dies as a human, by the hit that fits (a car's knocks it the car's way)
        void OnHitReact(const net::PedestrianHitReactMsg& react)
        {
            auto* replica = static_cast<Replica*>(entities::FindReplica(net::EntityKind::Pedestrian, react.entity));
            if (!replica || replica->dead)
                return;
            const net::AiHit& hit = react.hit;
            void* car = react.attackerCar.kind != net::EntityKind::None || react.attackerCar.name[0]
                ? vehicles::FindCar(react.attackerCar) : nullptr;
            const int hitType = hit.hitType == game::kElementHitCar ? game::kHumanHitCar : hit.hitType;
            const S_vector direction = ToVector(hit.direction);
            S_vector position = replica->human->GetInterface()->entity.position;
            position.y += 1.0f;
            const S_vector normal = {-direction.x, -direction.y, -direction.z};
            const int result = combat::ReplayHit(replica->human, true, hitType, direction, position, normal, hit.damage, hit.bodyPart, car);
            replica->dead = true;
            LOG_IF(Traffic, "pedestrian replica %u dies: type %d, part %u, damage %.1f, car %p, result %d, anim %u", react.entity,
                hitType, hit.bodyPart, hit.damage, car, result, replica->human->GetInterface()->animState);
        }

        void OnState(const net::PedestrianStateMsg& state)
        {
            if (auto* replica = static_cast<Replica*>(entities::FindReplica(net::EntityKind::Pedestrian, state.entity)))
            {
                // Dead before we came: no hit will follow, it lies as it does for the host
                const bool corpse = !replica->hasState && !replica->dead && state.dead;
                replica->state = state;
                replica->hasState = true;
                replica->receivedAt = GetTickCount();
                if (corpse)
                {
                    auto& entity = replica->human->GetInterface()->entity;
                    entity.position = ToVector(state.position);
                    entity.rotation = ToVector(state.forward);
                    game::TurnFrame(entity.frame, entity.position, entity.rotation);
                    Lie(*replica);
                    LOG_IF(Traffic, "pedestrian replica %u lies dead already, anim %d", state.entity, state.anim);
                }
            }
        }

        // Walks where the host's walks: the last position moved on by its speed, eased in; the engine
        // plays the walk for the anim state, the way puppets walk
        void Follow(Replica& replica, DWORD now, float dt)
        {
            MafiaSDK::C_Human_Interface* human = replica.human->GetInterface();
            // The host's says dead and no fatal hit came (it came into range dead): it drops dead, as puppets do
            if (replica.state.dead && !replica.dead)
            {
                if (!replica.deathSeenAt)
                    replica.deathSeenAt = now;
                else if (now - replica.deathSeenAt > kFatalHitWaitMs)
                {
                    Lie(replica);
                    LOG_IF(Traffic, "pedestrian replica died with no fatal hit: dropped dead");
                }
            }
            float age = (now - replica.receivedAt) / 1000.0f;
            age = age > kMaxExtrapolation ? kMaxExtrapolation : age;
            const net::PedestrianStateMsg& state = replica.state;
            const S_vector target = {state.position.x + state.velocity.x * age, state.position.y + state.velocity.y * age,
                                     state.position.z + state.velocity.z * age};

            // Falls and jumps turn the body by themselves, here as for the host: the host's turn on top would
            // turn it twice. Only walking and standing follow the host's facing.
            // Dead, it plays the element's anims on the host's facing (its own death turned it elsewhere).
            const bool ownTurn = !replica.dead && state.anim != game::kElementAnimWalk && state.anim != game::kAnimIdle;
            if (game::Distance(human->entity.position, target) > kSnapDistance)
            {
                human->entity.position = target;
                if (!ownTurn)
                    human->entity.rotation = ToVector(state.forward);
            }
            else
            {
                const float t = 1.0f - std::exp(-kSmoothing * dt);
                human->entity.position = game::Lerp(human->entity.position, target, t);
                if (!ownTurn)
                    human->entity.rotation = game::Normalized(game::Lerp(human->entity.rotation, ToVector(state.forward), t));
            }
            // A dead human's position comes back from its model frame (the corpse stayed 1-2 m off the host's): the frame
            // is moved too
            if (replica.dead)
                if (auto* frame = human->entity.frame)
                    frame->SetWorldPos(human->entity.position);
            // Dead as a human it stays down, and plays the host's element anims on (its death and lying): the human's
            // own death throws the body elsewhere than the element's (run-overs ended 1-2 m apart)
            PlayAnim(replica);
        }

        bool Init()
        {
            entities::RegisterKind(net::EntityKind::Pedestrian,
                {Enumerate, Describe, SendState, SpawnReplica, DestroyReplica, ReplicaObject});
            net::On<net::PedestrianStateMsg>(OnState);
            net::On<net::PedestrianHitMsg>(OnClientHit);
            net::On<net::PedestrianHitReactMsg>(OnHitReact);
            return game::Hook(game::kElementHit, &ElementHitHook, &g_elementHit)
                && game::Hook(game::kPedestrianDeactivate, &DeactivateHook, &g_deactivate);
        }

        DWORD g_lastPositionLog = 0;

        void Tick(float dt)
        {
            const DWORD now = GetTickCount();
            const bool logPositions = log::Enabled(log::Category::Traffic) && now - g_lastPositionLog >= 1000;
            if (logPositions)
                g_lastPositionLog = now;
            entities::ForEachReplica(net::EntityKind::Pedestrian, [&](entities::EntityId id, void* handle) {
                auto& replica = *static_cast<Replica*>(handle);
                Follow(replica, now, dt);
                if (!logPositions)
                    return;
                const auto* human = replica.human->GetInterface();
                LOG("pedestrian replica %u at (%.1f, %.1f, %.1f) stream (%.1f, %.1f, %.1f) anim %d", id, human->entity.position.x,
                    human->entity.position.y, human->entity.position.z, replica.state.position.x, replica.state.position.y,
                    replica.state.position.z, replica.state.anim);
            });
        }

        void OnMissionLoaded()
        {
            g_observed.clear();
        }
    }

    bool PedestrianReplicaHit(void* human, void* attacker, bool ours, int hitType, const S_vector* direction,
        const S_vector* position, const S_vector* normal, float damage, unsigned long bodyPart, int& result)
    {
        entities::EntityId id = 0;
        if (IsHost() || !human || !entities::IdOf(net::EntityKind::Pedestrian, reinterpret_cast<uintptr_t>(human), id))
            return false;
        result = 0;

        // Run over by the car we drive: the host's pedestrian takes it from our car's replica there. Hit says it
        // took it, so the car does not stop at it as at a wall (to be seen in the test).
        MafiaSDK::C_Player* player = game::LocalPlayer();
        MafiaSDK::C_Car* car = game::CarOf(player);
        if (attacker && attacker == static_cast<void*>(car))
        {
            result = 1;
            auto* replica = static_cast<Replica*>(entities::FindReplica(net::EntityKind::Pedestrian, id));
            const DWORD now = GetTickCount();
            if (!replica || replica->dead || now - replica->lastCarHit < kCarHitIntervalMs)
                return true;
            replica->lastCarHit = now;
            net::PedestrianHitMsg msg;
            msg.entity = id;
            msg.hit = ToAiHit(hitType, &car->GetInterface()->vehicle_interface.speed, position, normal, damage, bodyPart);
            vehicles::DescribeCarRef(car, msg.car);
            net::Send(msg);
            LOG_IF(Traffic, "our car ran over pedestrian %u: hit type %d, damage %.1f, part %lu", id, hitType, damage, bodyPart);
            return true;
        }
        if (ours)
        {
            net::PedestrianHitMsg msg;
            msg.entity = id;
            msg.hit = ToAiHit(hitType, direction, position, normal, damage, bodyPart);
            net::Send(msg);
            LOG_IF(Traffic, "we hit pedestrian %u: type %d, part %lu, damage %.1f", id, hitType, bodyPart, damage);
        }
        return true;
    }

    uint16_t PedestrianGettingInto(const void* car)
    {
        const auto* vector = reinterpret_cast<uintptr_t* const*>(game::kPedestrians);  // begin, end
        const uintptr_t* begin = vector[0];
        const uintptr_t* end = vector[1];
        if (!begin || end < begin || static_cast<size_t>(end - begin) > kMaxPedestrians)
            return 0;
        const S_vector at = static_cast<MafiaSDK::C_Car*>(const_cast<void*>(car))->GetInterface()->vehicle_interface.position;
        entities::EntityId nearest = 0;
        float best = 0.0f;
        for (const uintptr_t* element = begin; element != end; ++element)
        {
            void* data = reinterpret_cast<void*>(*element);
            void* frame = data ? ModelOf(*element) : nullptr;
            entities::EntityId id = 0;
            if (!frame || !Field<uint8_t>(data, game::kElementActive) || Field<const void*>(data, game::kElementTargetCar) != car
                || !entities::IdOf(net::EntityKind::Pedestrian, *element, id))
                continue;
            const float distance = game::Distance(at, reinterpret_cast<MafiaSDK::I3D_Frame*>(frame)->GetInterface()->position);
            if (!nearest || distance < best)
                nearest = id, best = distance;
        }
        return nearest;
    }

    MafiaSDK::C_Human* TakePedestrianHuman(uint16_t entity)
    {
        auto* replica = static_cast<Replica*>(entities::ReleaseReplica(net::EntityKind::Pedestrian, entity));
        if (!replica)
            return nullptr;
        MafiaSDK::C_Human* human = replica->human;
        delete replica;
        return human;
    }

    const Module kPedestriansModule = {"pedestrians", Init, Tick, OnMissionLoaded, nullptr};
}
