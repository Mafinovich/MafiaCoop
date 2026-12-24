#include "throwables.h"

#include <cstring>
#include <unordered_map>

#include "../game/engine.h"
#include "../log.h"
#include "../net/session.h"
#include "remote_players.h"

namespace coop::throwables
{
    namespace
    {
        using game::Field;

        constexpr float kThrowerReach = 3.0f;  // a new projectile this close to a human in the throw is theirs

        using NewGrenadeFn = void*(__fastcall*)(void* game, void* edx, int32_t type, S_vector* position, S_vector* impulse,
            bool activate, void* model);
        using GrenadeAIFn = void(__fastcall*)(void* grenade, void* edx, uint32_t frameMs);
        using NewExplosionFn = void(__fastcall*)(void* game, void* edx, void* source, S_vector* position, float radius, float damage,
            bool hurts, bool wide, bool smoky, int32_t sound);
        using NewFireFn = void(__fastcall*)(void* game, void* edx, S_vector* position, void* parent, int32_t life, float radius,
            float damage, bool damageActors);
        using NewSmallFiresFn = void(__fastcall*)(void* game, void* edx, S_vector* position, int32_t count);
        using DestructorFn = void*(__fastcall*)(void* grenade, void* edx, uint32_t flags);
        NewGrenadeFn g_newGrenade = nullptr;
        GrenadeAIFn g_grenadeAI = nullptr;
        NewExplosionFn g_newExplosion = nullptr;
        NewFireFn g_newFire = nullptr;
        DestructorFn g_destructor = nullptr;

        struct Ours
        {
            uint16_t grenade = 0;  // our number for it
            bool wentOff = false;
        };
        std::unordered_map<uintptr_t, Ours> g_ours;         // our projectiles
        std::unordered_map<uint32_t, uintptr_t> g_copies;    // (thrower << 16 | number) -> the copy we show
        uint16_t g_nextGrenade = 1;
        void* g_ticking = nullptr;  // the projectile whose AI runs
        int g_silent = 0;             // SilenceScope depth
        bool g_ourExplosion = false;  // our projectile's explosion hits whatever is around
        bool g_making = false;      // we make a projectile ourselves

        uint32_t Key(uint8_t thrower, uint16_t grenade) { return static_cast<uint32_t>(thrower) << 16 | grenade; }

        bool Throws(const void* human)
        {
            const auto action = [&](uintptr_t offset) { return Field<int32_t>(human, offset) & 0x1FF; };
            return action(game::kHumanAction) == game::kActionThrow || action(game::kHumanActionWanted) == game::kActionThrow;
        }

        // Who throws the projectile appearing here: our player, a puppet (its owner's id), or nobody of ours
        enum class Thrower
        {
            Nobody,
            Us,
            Puppet
        };

        Thrower WhoThrows(const S_vector& at)
        {
            Thrower who = Thrower::Nobody;
            float nearest = kThrowerReach;
            const auto consider = [&](const void* human, Thrower as) {
                if (!human || !Throws(human))
                    return;
                const auto* entity = static_cast<const MafiaSDK::C_Entity_Interface*>(human);
                const float distance = game::Distance(at, entity->position);
                if (distance < nearest)
                {
                    nearest = distance;
                    who = as;
                }
            };
            consider(game::LocalPlayer(), Thrower::Us);
            for (uint8_t id = 0; id < net::kMaxPlayers; ++id)
                consider(players::PuppetOf(id), Thrower::Puppet);
            return who;
        }

        S_vector PositionOf(void* actor)
        {
            auto* frame = Field<MafiaSDK::I3D_Frame*>(actor, game::kActorFrame);
            if (!frame)
                return reinterpret_cast<MafiaSDK::C_Actor*>(actor)->GetInterface()->entity.position;
            frame->UpdateWMatrixProc();
            return frame->GetInterface()->position;
        }

        void SendDetonation(void* grenade, net::DetonationKind kind, const S_vector& position, float radius, float damage, int32_t life)
        {
            const auto it = g_ours.find(reinterpret_cast<uintptr_t>(grenade));
            if (it == g_ours.end())
                return;
            it->second.wentOff = true;
            net::DetonationMsg detonation;
            detonation.grenade = it->second.grenade;
            detonation.kind = kind;
            detonation.position = game::ToNet(position);
            detonation.radius = radius;
            detonation.damage = damage;
            detonation.life = life;
            net::Send(detonation);
            LOG_IF(Weapons, "our grenade %u goes off (%d) at (%.2f, %.2f, %.2f)", it->second.grenade, static_cast<int>(kind), position.x,
                position.y, position.z);
        }

        // --- hooks ---

        void* __fastcall NewGrenadeHook(void* game, void* edx, int32_t type, S_vector* position, S_vector* impulse, bool activate, void* model)
        {
            if (g_making || !position || !net::IsActive())
                return g_newGrenade(game, edx, type, position, impulse, activate, model);

            switch (WhoThrows(*position))
            {
            case Thrower::Puppet:
            {
                // The thrower's own projectile comes over the network (GrenadeMsg) with its exact arguments
                LOG_IF(Weapons, "a puppet throws: no projectile of its own");
                if (model)
                {
                    auto* frame = static_cast<MafiaSDK::I3D_Frame*>(model);
                    frame->LinkTo(nullptr, 0);
                    reinterpret_cast<unsigned long(__stdcall*)(void*)>((*reinterpret_cast<void***>(frame))[0])(frame);
                }
                return nullptr;
            }
            case Thrower::Us:
            {
                void* grenade = g_newGrenade(game, edx, type, position, impulse, activate, model);
                if (!grenade || !impulse)
                    return grenade;
                net::GrenadeMsg msg;
                msg.grenade = g_nextGrenade++;
                if (g_nextGrenade == 0)
                    g_nextGrenade = 1;
                if (const char* mission = MafiaSDK::GetCurrentMissionName())
                    strncpy(msg.mission, mission, net::kMissionLength - 1);
                msg.projectile = type;
                msg.position = game::ToNet(*position);
                msg.impulse = game::ToNet(*impulse);
                net::Send(msg);
                g_ours[reinterpret_cast<uintptr_t>(grenade)] = {msg.grenade, false};
                LOG_IF(Weapons, "we throw grenade %u (type %d) from (%.2f, %.2f, %.2f), impulse (%.2f, %.2f, %.2f)", msg.grenade, type,
                    position->x, position->y, position->z, impulse->x, impulse->y, impulse->z);
                return grenade;
            }
            default:
                return g_newGrenade(game, edx, type, position, impulse, activate, model);
            }
        }

        void __fastcall GrenadeAIHook(void* grenade, void* edx, uint32_t frameMs)
        {
            void* const previous = g_ticking;
            g_ticking = grenade;
            g_grenadeAI(grenade, edx, frameMs);
            g_ticking = previous;
        }

        void __fastcall NewExplosionHook(void* game, void* edx, void* source, S_vector* position, float radius, float damage,
            bool hurts, bool wide, bool smoky, int32_t sound)
        {
            if (g_silent)
                return;
            const bool ours = g_ticking && source == g_ticking && g_ours.count(reinterpret_cast<uintptr_t>(source));
            if (ours && position)
                SendDetonation(g_ticking, net::DetonationKind::Explosion, *position, radius, damage, 0);
            const bool previous = g_ourExplosion;
            g_ourExplosion = ours;
            g_newExplosion(game, edx, source, position, radius, damage, hurts, wide, smoky, sound);
            g_ourExplosion = previous;
        }

        void __fastcall NewFireHook(void* game, void* edx, S_vector* position, void* parent, int32_t life, float radius, float damage,
            bool damageActors)
        {
            // The AI gives a position in the frame of whatever the Molotov hit: the world position is its own
            if (g_ticking)
                SendDetonation(g_ticking, net::DetonationKind::Fire, PositionOf(g_ticking), radius, damage, life);
            g_newFire(game, edx, position, parent, life, radius, damage, damageActors);
        }

        void* __fastcall DestructorHook(void* grenade, void* edx, uint32_t flags)
        {
            const auto key = reinterpret_cast<uintptr_t>(grenade);
            if (const auto it = g_ours.find(key); it != g_ours.end())
            {
                // Gone without going off (fell out of the world): the copies go too
                if (!it->second.wentOff)
                {
                    net::DetonationMsg gone;
                    gone.grenade = it->second.grenade;
                    gone.kind = net::DetonationKind::Gone;
                    net::Send(gone);
                }
                g_ours.erase(it);
            }
            for (auto it = g_copies.begin(); it != g_copies.end(); ++it)
                if (it->second == key)
                {
                    g_copies.erase(it);
                    break;
                }
            return g_destructor(grenade, edx, flags);
        }

        // --- the others' throws ---

        void OnGrenade(const net::GrenadeMsg& msg)
        {
            MafiaSDK::C_Game* game = game::Game();
            const char* mission = MafiaSDK::GetCurrentMissionName();
            if (!game || !game::LocalPlayer() || !mission || _strnicmp(mission, msg.mission, net::kMissionLength) != 0)
                return;
            S_vector position = game::ToVector(msg.position);
            S_vector impulse = game::ToVector(msg.impulse);
            g_making = true;
            void* copy = g_newGrenade(game, nullptr, msg.projectile, &position, &impulse, true, nullptr);
            g_making = false;
            if (!copy)
            {
                LOG("player %u threw grenade %u: could not make its copy", msg.id, msg.grenade);
                return;
            }
            // It flies the same way but never goes off by itself, and moving actors (our puppet of the thrower
            // among them) do not stop it
            Field<uint8_t>(copy, game::kGrenadeFuse) = 0;
            Field<uint8_t>(copy, game::kGrenadeOnImpact) = 0;
            Field<uint8_t>(copy, game::kGrenadeIgnoreDynamic) = 1;
            g_copies[Key(msg.id, msg.grenade)] = reinterpret_cast<uintptr_t>(copy);
            LOG_IF(Weapons, "player %u throws grenade %u (type %d)", msg.id, msg.grenade, msg.projectile);
        }

        void OnDetonation(const net::DetonationMsg& msg)
        {
            MafiaSDK::C_Game* game = game::Game();
            if (!game || !game::LocalPlayer())
                return;
            const auto it = g_copies.find(Key(msg.id, msg.grenade));
            S_vector position = game::ToVector(msg.position);
            if (it != g_copies.end())
            {
                const auto copy = reinterpret_cast<MafiaSDK::C_Actor*>(it->second);
                LOG_IF(Weapons, "player %u's grenade %u goes off (%d), our copy was %.2f m away", msg.id, msg.grenade,
                    static_cast<int>(msg.kind), game::Distance(position, PositionOf(copy)));
                g_copies.erase(it);
                game->RemoveTemporaryActor(copy);
            }

            switch (msg.kind)
            {
            case net::DetonationKind::Explosion:
                // Drawn only: the thrower's game decided whom it hurt
                g_newExplosion(game, nullptr, nullptr, &position, msg.radius, msg.damage, false, false, true, game::kExplosionSound);
                break;
            case net::DetonationKind::Fire:
                reinterpret_cast<NewSmallFiresFn>(game::kGameNewSmallFires)(game, nullptr, &position, game::kSmallFireCount);
                g_newFire(game, nullptr, &position, nullptr, msg.life, msg.radius, msg.damage, true);
                break;
            default:
                break;
            }
        }

        bool Init()
        {
            net::On<net::GrenadeMsg>(OnGrenade);
            net::On<net::DetonationMsg>(OnDetonation);
            return game::Hook(game::kGameNewGrenade, &NewGrenadeHook, &g_newGrenade)
                && game::Hook(game::kGrenadeAI, &GrenadeAIHook, &g_grenadeAI)
                && game::Hook(game::kGameNewExplosion, &NewExplosionHook, &g_newExplosion)
                && game::Hook(game::kGameNewFire, &NewFireHook, &g_newFire)
                && game::Hook(game::kGrenadeDestructor, &DestructorHook, &g_destructor);
        }

        // The copies of one who left would lie there for good, their thrower's game never says they went off
        void OnPlayerLeft(uint8_t id)
        {
            for (auto it = g_copies.begin(); it != g_copies.end();)
            {
                if (it->first >> 16 != id)
                {
                    ++it;
                    continue;
                }
                if (game::Game())
                    game::Game()->RemoveTemporaryActor(reinterpret_cast<MafiaSDK::C_Actor*>(it->second));
                it = g_copies.erase(it);
            }
        }

        void OnMissionLoaded()
        {
            g_ours.clear();
            g_copies.clear();
        }
    }

    bool IsOurHit(const void* attacker)
    {
        return g_ourExplosion && (!attacker || g_ours.count(reinterpret_cast<uintptr_t>(attacker)) != 0);
    }

    SilenceScope::SilenceScope() { ++g_silent; }
    SilenceScope::~SilenceScope() { --g_silent; }

    const Module kModule = {"throwables", Init, nullptr, OnMissionLoaded, OnPlayerLeft};
}
