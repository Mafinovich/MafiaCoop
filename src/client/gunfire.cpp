#include "gunfire.h"

#include <cmath>
#include <cstdio>
#include <unordered_map>

#include "arms.h"
#include "entities/entities.h"
#include "game/engine.h"
#include "log.h"
#include "net/session.h"
#include "players/remote_players.h"
#include "traffic/ai_humans.h"
#include "traffic/traffic.h"
#include "vehicles/railways.h"

namespace coop::gunfire
{
    namespace
    {
        using game::Field;

        using NewShootFn = bool(__fastcall*)(void* game, void* edx, void* shooter, S_vector from, S_vector line, float power,
            int muzzle, void* frame, int pellets);
        NewShootFn g_newShoot = nullptr;

        // Another game's bullet is being made by the human that stands for its shooter here
        struct Replay
        {
            const void* human = nullptr;
            const net::ShotMsg* shot = nullptr;
            bool made = false;
        };
        Replay g_replay;

        float Degrees(const S_vector& a, const S_vector& b)
        {
            const S_vector u = game::Normalized(a), v = game::Normalized(b);
            const float dot = u.x * v.x + u.y * v.y + u.z * v.z;
            return std::acos(dot > 1.0f ? 1.0f : dot < -1.0f ? -1.0f : dot) * 57.29578f;
        }

        uint32_t g_shots = 0;

        void LogBullet(const void* shooter, const char* how, const S_vector& from, const S_vector& line, int pellets, uint32_t seed)
        {
            if (!log::Enabled(log::Category::Shots) || !shooter)
                return;
            const S_vector target = Field<S_vector>(shooter, game::kHumanShotTarget);
            const S_vector direction = game::Normalized(line);
            LOG("bullet %u of %s%s: from (%.2f, %.2f, %.2f) dir (%.4f, %.4f, %.4f), %.2f deg off the target, pellets %d weapon %u rounds %d "
                "seed %08X", ++g_shots, NameOf(shooter).text, how, from.x, from.y, from.z, direction.x, direction.y, direction.z,
                Degrees({target.x - from.x, target.y - from.y, target.z - from.z}, line), pellets,
                Field<uint16_t>(shooter, game::kHumanItemInHand), Field<int32_t>(shooter, game::kHumanAmmoInHand), seed);
        }

        // The same bullet as in its shooter's game, pellets too
        bool MakeReplayed(void* game, void* edx, void* shooter, const S_vector& ownFrom, int muzzle, void* frame)
        {
            const net::ShotMsg& shot = *g_replay.shot;
            g_replay.made = true;
            // From a moving car the owner's muzzle is where the car was in its game: here it leaves this one's
            const bool seated = game::CarOf(shooter) != nullptr;
            const S_vector from = seated ? ownFrom : railways::ToWorld(shot.ride, game::ToVector(shot.from));
            const S_vector line = railways::DirectionToWorld(shot.ride, game::ToVector(shot.line));
            LogBullet(shooter, ", replayed", from, line, shot.pellets, shot.seed);
            uint32_t& seed = *reinterpret_cast<uint32_t*>(game::kRandomSeed);
            const uint32_t own = seed;
            seed = shot.seed;
            const bool result = g_newShoot(game, edx, shooter, from, line, shot.power, muzzle, frame, shot.pellets);
            seed = own;
            return result;
        }

        // A rider's bullet starts at the camera, in the player's own eyes: in the other games that is inside their puppet,
        // which would stop it. There it starts farther along the same line, level with the muzzle.
        S_vector PastOwnBody(void* shooter, const S_vector& from, const S_vector& line)
        {
            const auto* muzzle = Field<MafiaSDK::I3D_Frame*>(shooter, game::kHumanMuzzleFrame);
            if (!muzzle)
                return from;
            const S_vector at = const_cast<MafiaSDK::I3D_Frame*>(muzzle)->GetInterface()->position;
            const S_vector way = game::Normalized(line);
            const float ahead = (at.x - from.x) * way.x + (at.y - from.y) * way.y + (at.z - from.z) * way.z;
            return ahead > 0.0f ? S_vector{from.x + way.x * ahead, from.y + way.y * ahead, from.z + way.z * ahead} : from;
        }

        void SendShot(void* shooter, const S_vector& from, const S_vector& line, float power, int pellets, uint32_t seed)
        {
            net::ShotMsg shot;
            const bool ours = shooter && shooter == static_cast<void*>(game::LocalPlayer());
            if (!ours && (net::GetMode() != net::Mode::Host || !traffic::RefOf(shooter, shot.shooter)))
                return;
            const uint16_t inHand = Field<uint16_t>(shooter, game::kHumanItemInHand);
            shot.weapon = inHand < 256 ? static_cast<uint8_t>(inHand) : 0;
            shot.pellets = static_cast<uint8_t>(pellets);
            shot.power = power;
            shot.ride = railways::RideOf(shooter);
            shot.from = game::ToNet(railways::ToWagon(shot.ride, shot.ride.rail >= 0 ? PastOwnBody(shooter, from, line) : from));
            shot.line = game::ToNet(railways::DirectionToWagon(shot.ride, line));
            shot.seed = seed;
            net::Send(shot);
        }

        bool __fastcall NewShootHook(void* game, void* edx, void* shooter, S_vector from, S_vector line, float power, int muzzle,
            void* frame, int pellets)
        {
            if (shooter && shooter == g_replay.human)
                return MakeReplayed(game, edx, shooter, from, muzzle, frame);
            if (arms::IsReplayed(shooter))
            {
                LogBullet(shooter, ", its own: dropped", from, line, pellets, 0);
                return true;
            }

            const uint32_t seed = *reinterpret_cast<uint32_t*>(game::kRandomSeed);
            LogBullet(shooter, "", from, line, pellets, seed);
            SendShot(shooter, from, line, power, pellets, seed);
            return g_newShoot(game, edx, shooter, from, line, power, muzzle, frame, pellets);
        }

        // Somebody riding in a wagon fires: the engine asks the wagon first (its glass, everybody in it), and only makes a
        // bullet when that hit nothing. So a shot that ends in the wagon goes out and is replayed here.
        using RailwayHitFn = bool(__fastcall*)(void* rail, void* edx, int type, const S_vector* line, const S_vector* from, const S_vector* normal,
            float damage, void* attacker, uint32_t part, void* frame);
        RailwayHitFn g_railwayHit = nullptr;

        void LogWagonShot(const void* attacker, const char* how, const void* rail, const S_vector& from, const S_vector& line, bool hit)
        {
            if (!log::Enabled(log::Category::Rails))
                return;
            const net::RideRef ride = railways::RideOf(attacker);
            const S_vector start = railways::ToWagon(ride, from), way = game::Normalized(railways::DirectionToWagon(ride, line));
            LOG("%s fires in a wagon%s: %s %X, from (%.2f, %.2f, %.2f) dir (%.3f, %.3f, %.3f) of it", NameOf(attacker).text, how,
                hit ? "ends in" : "a bullet flies, not", Field<int>(rail, game::kRailHitMaterial), start.x, start.y, start.z, way.x, way.y, way.z);
        }

        // Whoever is in the engine's Shooting now. A bullet already in the air may hit its shooter's wagon too: that is no new shot
        const void* g_shooting = nullptr;
        using ShootingFn = void(__fastcall*)(void*, void*);
        ShootingFn g_shootingOriginal = nullptr;

        void __fastcall ShootingHook(void* human, void* edx)
        {
            const void* const before = g_shooting;
            g_shooting = human;
            g_shootingOriginal(human, edx);
            g_shooting = before;
        }

        bool __fastcall RailwayHitHook(void* rail, void* edx, int type, const S_vector* line, const S_vector* from, const S_vector* normal,
            float damage, void* attacker, uint32_t part, void* frame)
        {
            constexpr int kHitShot = 0;
            if (type != kHitShot || !attacker || attacker != g_shooting || game::RailwayOf(attacker) != rail)
                return g_railwayHit(rail, edx, type, line, from, normal, damage, attacker, part, frame);
            if (attacker == g_replay.human)
            {
                const net::ShotMsg& shot = *g_replay.shot;
                const S_vector theirFrom = railways::ToWorld(shot.ride, game::ToVector(shot.from));
                const S_vector theirLine = railways::DirectionToWorld(shot.ride, game::ToVector(shot.line));
                const S_vector back = {-theirLine.x, -theirLine.y, -theirLine.z};
                const bool hit = g_railwayHit(rail, edx, type, &theirLine, &theirFrom, &back, shot.power, attacker, part, frame);
                g_replay.made = g_replay.made || hit;
                LogWagonShot(attacker, ", replayed", rail, theirFrom, theirLine, hit);
                return hit;
            }
            if (arms::IsReplayed(attacker))
                return true;
            const S_vector itsFrom = *from, itsLine = *line;
            const uint32_t seed = *reinterpret_cast<uint32_t*>(game::kRandomSeed);
            const bool hit = g_railwayHit(rail, edx, type, line, from, normal, damage, attacker, part, frame);
            LogWagonShot(attacker, "", rail, itsFrom, itsLine, hit);
            if (hit)
                SendShot(attacker, itsFrom, itsLine, damage, 1, seed);
            return hit;
        }

        // The engine's own Shooting, with everything it could refuse or put off the shot for out of its way: the sound,
        // the flash, the cartridge and the hands' animation come from it, the bullet from the hook above
        void Fire(MafiaSDK::C_Human* human, const net::ShotMsg& shot)
        {
            if (Field<uint16_t>(human, game::kHumanItemInHand) != shot.weapon)
                arms::Equip(human, shot.weapon);
            if (arms::IsReloading(human) || arms::Reloads(human))
                arms::EndReload(human);  // its owner is done with it already

            constexpr int kRounds = 50;  // never the last one: that would start a reload its owner may not do
            Field<int32_t>(human, game::kHumanAmmoInHand) = kRounds;
            Field<uint8_t>(human, game::kHumanAiming) = 1;
            Field<uintptr_t>(human, game::kHumanFireSteps) = game::kFireStepsReady;
            Field<int32_t>(human, game::kHumanFireStep) = 0;
            Field<int32_t>(human, game::kHumanFireTime) = 0;
            Field<S_vector>(human, game::kHumanShotTarget) = {shot.from.x + shot.line.x, shot.from.y + shot.line.y, shot.from.z + shot.line.z};

            uint8_t& behind = Field<uint8_t>(human, game::kHumanFiresBehind);
            int32_t& action = Field<int32_t>(human, game::kHumanAction);
            int32_t& stance = Field<int32_t>(human, game::kHumanCarStance);
            int32_t& stanceTime = Field<int32_t>(human, game::kHumanCarStanceTime);
            const uint8_t behindBefore = behind;
            const int32_t actionBefore = action, stanceBefore = stance, stanceTimeBefore = stanceTime;
            behind = 1;
            if ((action & 0x1FF) >= game::kActionBreathFirst && (action & 0x1FF) <= game::kActionBreathLast)
                action = (action & ~0x1FF) | game::kAnimIdle;
            stance = game::kCarStanceAims;
            stanceTime = -1;

            g_replay = {human, &shot, false};
            reinterpret_cast<void(__fastcall*)(void*, void*)>(game::kHumanShooting)(human, nullptr);
            behind = behindBefore;
            action = actionBefore;
            stance = stanceBefore;
            stanceTime = stanceTimeBefore;

            // Refused all the same (out of the other window of a car...): the bullet at least
            void* frame = Field<void*>(human, game::kHumanMuzzleFrame);
            if (!g_replay.made)
            {
                LOG_IF(Shots, "%s does not fire (weapon %u in hand, muzzle %p): only the bullet", NameOf(human).text,
                    Field<uint16_t>(human, game::kHumanItemInHand), frame);
                if (frame)
                    MakeReplayed(game::Game(), nullptr, human, game::ToVector(shot.from), Field<int32_t>(human, game::kHumanMuzzle), frame);
            }
            g_replay = {};
        }

        void OnShot(const net::ShotMsg& shot)
        {
            MafiaSDK::C_Human* human = shot.shooter.kind == net::EntityKind::None
                ? static_cast<MafiaSDK::C_Human*>(players::PuppetOf(shot.id)) : traffic::HumanOf(shot.shooter);
            // Too far to have a replica here, dead already, or in the middle of a car door
            if (!human || human->GetInterface()->health <= 0.0f || human->GetInterface()->carLeavingOrEntering)
                return;
            if (!shot.melee)
                return Fire(human, shot);
            if (Field<uint16_t>(human, game::kHumanItemInHand) != shot.weapon)
                arms::Equip(human, shot.weapon);
            arms::Strike(human);
        }

        // --- what the AI humans hold and do with it: on the host the real ones, on a client their replicas ---

        struct Armed
        {
            uint16_t weapon = 0;
            uint8_t aimed = 0, held = 0, reloading = 0, changing = 0, crouching = 0;
            int32_t kind = 0;
            void* fireTarget = nullptr;
            bool dead = false;

            bool operator==(const Armed& o) const
            {
                return weapon == o.weapon && aimed == o.aimed && held == o.held && reloading == o.reloading && changing == o.changing
                    && crouching == o.crouching && kind == o.kind && fireTarget == o.fireTarget && dead == o.dead;
            }
        };
        struct ArmedLog
        {
            Armed last;
            DWORD loggedAt = 0;
        };
        std::unordered_map<uintptr_t, ArmedLog> g_armed;
        constexpr DWORD kAimLogInterval = 1000;

        void LogArmed(uintptr_t actor, DWORD now)
        {
            const void* object = reinterpret_cast<void*>(actor);
            const auto* human = reinterpret_cast<MafiaSDK::C_Human*>(actor)->GetInterface();
            Armed armed;
            armed.weapon = Field<uint16_t>(object, game::kHumanItemInHand);
            armed.aimed = Field<uint8_t>(object, game::kHumanAiming);
            armed.held = Field<uint8_t>(object, game::kHumanTriggerHeld);
            armed.reloading = Field<uint8_t>(object, game::kHumanReloading);
            armed.changing = Field<uint8_t>(object, game::kHumanChangingWeapon);
            armed.crouching = human->isDucking;
            armed.kind = Field<int32_t>(object, game::kHumanWeaponClass);
            armed.fireTarget = Field<void*>(object, game::kHumanFireTarget);
            armed.dead = human->health <= 0.0f;

            const auto known = g_armed.find(actor);
            if (known == g_armed.end() ? armed == Armed{}
                                       : armed == known->second.last && (!armed.aimed || now - known->second.loggedAt < kAimLogInterval))
                return;
            g_armed[actor] = {armed, now};
            const S_vector& pose = Field<S_vector>(object, game::kHumanPose);
            const S_vector& target = Field<S_vector>(object, game::kHumanShotTarget);
            LOG("armed %s %p: weapon %u kind %d rounds %d+%d aimed %u held %u reloading %u changing %u crouch %u dead %d type %X | "
                "pose (%.1f, %.1f, %.1f) flags %X target (%.1f, %.1f, %.1f) fireTarget %p | at (%.1f, %.1f, %.1f) facing (%.2f, %.2f) "
                "anim %u/%u action %X car %p aim %.2f",
                NameOf(object).text, object, armed.weapon, armed.kind, Field<int32_t>(object, game::kHumanAmmoInHand),
                Field<int32_t>(object, game::kHumanReserveInHand), armed.aimed, armed.held, armed.reloading, armed.changing,
                armed.crouching, armed.dead, Field<uint32_t>(object, game::kHumanType), pose.x, pose.y, pose.z,
                Field<int32_t>(object, game::kHumanPoseFlags), target.x, target.y, target.z, armed.fireTarget,
                human->entity.position.x, human->entity.position.y, human->entity.position.z, human->entity.rotation.x,
                human->entity.rotation.z, human->animState, human->animStateLocal, Field<int32_t>(object, game::kHumanAction),
                human->playersCar, Field<float>(object, game::kHumanCarAim));
        }

        void LogEveryArmed()
        {
            uintptr_t* actors = nullptr;
            const size_t count = game::TemporaryActors(actors);
            const DWORD now = GetTickCount();
            for (size_t i = 0; i < count; ++i)
                if (game::IsActorOfType(actors[i], game::kActorEnemy))
                    LogArmed(actors[i], now);
        }

        bool Init()
        {
            net::On<net::ShotMsg>(OnShot);
            return game::Hook(game::kGameNewShoot, &NewShootHook, &g_newShoot) && game::Hook(game::kRailHit, &RailwayHitHook, &g_railwayHit)
                && game::Hook(game::kHumanShooting, &ShootingHook, &g_shootingOriginal);
        }

        void Tick(float)
        {
            if (log::Enabled(log::Category::Shots) && game::LocalPlayer())
                LogEveryArmed();
        }

        void OnMissionLoaded()
        {
            g_armed.clear();
        }
    }

    Name NameOf(const void* actor)
    {
        Name name = {};
        entities::EntityId id = 0;
        int seat = 0;
        const uint8_t player = players::PuppetOwner(actor);
        if (!actor)
            sprintf(name.text, "nobody");
        else if (actor == static_cast<void*>(game::LocalPlayer()))
            sprintf(name.text, "me");
        else if (player != players::kNoPlayer)
            sprintf(name.text, "puppet %u", player);
        else if (entities::IdOf(net::EntityKind::AiHuman, reinterpret_cast<uintptr_t>(actor), id))
            sprintf(name.text, "npc %u", id);
        else if (traffic::SeatOf(actor, id, seat))
            sprintf(name.text, "car %u seat %d", id, seat);
        else
            sprintf(name.text, "actor %p type %X", actor, Field<int32_t>(actor, game::kActorType));
        return name;
    }

    void LogHit(const void* attacker, const void* human, int hitType, float damage, unsigned long bodyPart)
    {
        LOG_IF(Shots, "hit: %s hits %s, type %d, part %lu, damage %.1f", NameOf(attacker).text, NameOf(human).text, hitType, bodyPart,
            damage);
    }

    const Module kModule = {"gunfire", Init, Tick, OnMissionLoaded, nullptr};
}
