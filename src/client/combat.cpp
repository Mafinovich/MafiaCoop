#include "combat.h"

#include <cstddef>
#include <cstring>
#include <utility>

#include "arms.h"
#include "game/engine.h"
#include "gunfire.h"
#include "log.h"
#include "net/session.h"
#include "players/remote_players.h"
#include "players/roster.h"
#include "players/throwables.h"
#include "traffic/ai_humans.h"
#include "traffic/pedestrians.h"
#include "traffic/traffic.h"
#include "vehicles/car_damage.h"

namespace coop::combat
{
    namespace
    {
        using game::LocalPlayer;
        using game::ToVector;

        static_assert(offsetof(MafiaSDK::C_Human_Interface, health) == game::kHumanHealth);

        // Any of the vectors may be null (melee, falls)
        using HitFn = int(__fastcall*)(MafiaSDK::C_Human*, void*, int, const S_vector*, const S_vector*, const S_vector*,
            float, MafiaSDK::C_Actor*, unsigned long, MafiaSDK::I3D_Frame*);
        using ForceDeathFn = void(__fastcall*)(void*, void*);

        HitFn g_hit = nullptr;
        bool g_killingPuppet = false;

        // ForceDeath picks one of nine death animations at random and asks for its file first of all
        using AnimIndexFn = int(__fastcall*)(int);
        AnimIndexFn g_animIndex = nullptr;
        int g_lying = -1;
        int __fastcall AnimIndexHook(int id)
        {
            if (g_lying >= 0)
                id = std::exchange(g_lying, -1);
            return g_animIndex(id);
        }
        int g_clientHits = 0;  // ClientHitScope depth

        // Puppets take no damage, so our player's hits reach the others' puppets only as a hit to replay
        // for its animation: a reaction, or the death the fatal one plays.
        net::Vec3 ToNet(const S_vector* v) { return v ? game::ToNet(*v) : net::Vec3{}; }

        void SendReaction(MafiaSDK::C_Player* player, int result, float healthBefore, int hitType, const S_vector* direction,
            const S_vector* position, const S_vector* normal, float damage, unsigned long bodyPart)
        {
            const float health = player->GetInterface()->humanObject.health;
            LOG_IF(Damage, "we took a hit: type %d, part %lu, damage %.1f, result %d, health %.1f -> %.1f", hitType, bodyPart, damage,
                result, healthBefore, health);
            if ((!result && health >= healthBefore) || healthBefore <= 0.0f)
                return;
            net::HitReactMsg react;
            react.fatal = health <= 0.0f;
            react.hitType = hitType;
            react.direction = ToNet(direction);
            react.position = ToNet(position);
            react.normal = ToNet(normal);
            react.damage = damage;
            react.bodyPart = bodyPart;
            net::Send(react);
        }

        // C_player::Hit (kPlayerHit) shows our health on the HUD after C_Human::Hit; a hit we apply ourselves does it here
        void UpdateHudHealth(MafiaSDK::C_Player* player)
        {
            const float health = game::Field<float>(player, game::kHumanHealth);
            const float max = game::Field<float>(player, game::kHumanHealthMax);
            if (max <= 0.0f)
                return;
            int percent = static_cast<int>(health / max * 100.0f);
            if (health > 0.0f && percent < 1)
                percent = 1;
            reinterpret_cast<void(__fastcall*)(void*, void*, int)>(game::kHudSetHealth)(reinterpret_cast<void*>(game::kHud), nullptr,
                percent < 0 ? 0 : percent);
        }

        Harm g_harm;

        // The one at the wheel of the car that ran us over, a player or nobody we know
        uint8_t DriverOf(MafiaSDK::C_Actor* attacker)
        {
            if (!attacker || attacker->GetInterface()->entity.objectType != MafiaSDK::C_Mission_Enum::ObjectTypes::Car)
                return players::kNoPlayer;
            return players::PuppetOwner(reinterpret_cast<void*>(reinterpret_cast<MafiaSDK::C_Car*>(attacker)->GetOwner(game::kDriverSeat)));
        }

        void Remember(int hitType, MafiaSDK::C_Actor* attacker, uint8_t player)
        {
            g_harm = {GetTickCount(), net::DeathCause::Unknown, player};
            if (hitType == game::kHumanHitCar)
            {
                g_harm.cause = net::DeathCause::Car;
                if (player == players::kNoPlayer)
                    g_harm.player = DriverOf(attacker);
            }
            else if (hitType == game::kHumanHitExplosion)
                g_harm.cause = net::DeathCause::Explosion;
            else if (player == players::kNoPlayer && attacker && attacker != static_cast<void*>(LocalPlayer())
                && attacker->GetInterface()->entity.objectType != MafiaSDK::C_Mission_Enum::ObjectTypes::Car)
            {
                // The policemen's models are pol01..., PoliceMan01...
                const char* model = game::FrameModel(attacker->GetInterface()->entity.frame);
                const bool police = model && _strnicmp(game::WithoutDirectory(model), "pol", 3) == 0;
                g_harm.cause = police ? net::DeathCause::Police : net::DeathCause::People;
            }
        }

        int __fastcall HitHook(MafiaSDK::C_Human* human, void* edx, int hitType, const S_vector* direction,
            const S_vector* position, const S_vector* normal, float damage, MafiaSDK::C_Actor* attacker,
            unsigned long bodyPart, MafiaSDK::I3D_Frame* frame)
        {
            gunfire::LogHit(attacker, human, hitType, damage, bodyPart);
            const uint8_t owner = players::PuppetOwner(human);
            if (owner != players::kNoPlayer && !g_killingPuppet)
            {
                // Our player's hits, our grenades' explosions, and on the host its AI humans' hits
                net::HitMsg hit;
                if ((attacker && attacker == static_cast<void*>(LocalPlayer())) || throwables::IsOurHit(attacker)
                    || (net::GetMode() == net::Mode::Host && attacker && !arms::IsReplayed(attacker) && traffic::RefOf(attacker, hit.attacker)))
                {
                    hit.to = owner;
                    hit.hitType = hitType;
                    hit.direction = ToNet(direction);
                    hit.position = ToNet(position);
                    hit.normal = ToNet(normal);
                    hit.damage = damage;
                    hit.bodyPart = bodyPart;
                    net::Send(hit);
                    LOG_IF(Damage, "%s hit player %u: type %d, part %lu, damage %.1f", gunfire::NameOf(attacker).text, owner, hitType, bodyPart, damage);
                }
                return 0;
            }

            const bool ours = (attacker && attacker == static_cast<void*>(LocalPlayer())) || throwables::IsOurHit(attacker);

            // A client's traffic drivers and passengers stand for frames of the host's cars: the host kills those
            if (traffic::SeatedReplicaHit(human, ours, hitType, direction, position, normal, damage, bodyPart))
                return 0;

            // The police and gangsters sitting in the host's cars: a puppet's bullets are its owner's to send
            if (attacker && !g_clientHits && players::PuppetOwner(attacker) != players::kNoPlayer && traffic::IsCarCrew(human))
                return 0;

            // A client's pedestrians are humans standing for the host's traffic elements: they take no hit of
            // their own game, our player's go to the host (run-overs happen there too, with our car's replica)
            int pedestrianResult = 0;
            if (traffic::PedestrianReplicaHit(human, attacker, ours, hitType, direction, position, normal, damage, bodyPart,
                    pedestrianResult))
                return pedestrianResult;

            // AI humans: the host's are real, hits on them go out to every replica; a client's replicas take
            // no hit of their own game (its physics would knock them off the host's path), only our player's
            // go to the host
            switch (traffic::AiHumanOf(human))
            {
            case traffic::AiHumanRole::Real:
            {
                // A puppet's replayed bullets: its owner's game decided them and sends the hit itself
                if (attacker && players::PuppetOwner(attacker) != players::kNoPlayer && !g_clientHits)
                {
                    LOG_IF(Traffic, "AI human %p hit by player %u's puppet (type %d, damage %.1f): left to their game", human,
                        players::PuppetOwner(attacker), hitType, damage);
                    return 0;
                }
                const float before = human->GetInterface()->health;
                const int result = g_hit(human, edx, hitType, direction, position, normal, damage, attacker, bodyPart, frame);
                traffic::OnAiHumanHit(human, attacker, before, result, hitType, direction, position, normal, damage, bodyPart);
                return result;
            }
            case traffic::AiHumanRole::Replica:
                if (ours)
                    traffic::SendAiHumanHit(human, hitType, direction, position, normal, damage, bodyPart);
                return 0;
            default:
                break;
            }

            // A replayed bullet or blow: whose it is decides
            if (arms::IsReplayed(attacker))
                return 0;

            MafiaSDK::C_Player* player = LocalPlayer();
            if (!player || human != static_cast<void*>(player))
                return g_hit(human, edx, hitType, direction, position, normal, damage, attacker, bodyPart, frame);

            if (!roster::PlayersHurtEachOther() && hitType == game::kHumanHitCar && DriverOf(attacker) != players::kNoPlayer)
                return 0;
            Remember(hitType, attacker, players::kNoPlayer);

            // NPCs and the world (falls, cars, fire) hurting our player
            const float healthBefore = player->GetInterface()->humanObject.health;
            const int result = g_hit(human, edx, hitType, direction, position, normal, damage, attacker, bodyPart, frame);
            SendReaction(player, result, healthBefore, hitType, direction, position, normal, damage, bodyPart);
            return result;
        }
    }

    void ApplyRemoteHit(const net::HitMsg& hit)
    {
        MafiaSDK::C_Player* player = LocalPlayer();
        if (!player)
            return;

        // The attacker shows up as their puppet, or as our replica of the host's AI human; our own model frame stands in for the bone that was hit
        auto* attacker = hit.attacker.kind == net::EntityKind::None ? static_cast<MafiaSDK::C_Actor*>(players::PuppetOf(hit.id))
            : reinterpret_cast<MafiaSDK::C_Actor*>(traffic::HumanOf(hit.attacker));
        const bool byPlayer = hit.attacker.kind == net::EntityKind::None;
        if (byPlayer && !roster::PlayersHurtEachOther())
            return;
        Remember(hit.hitType, attacker, byPlayer ? hit.id : players::kNoPlayer);
        MafiaSDK::I3D_Frame* frame = player->GetInterface()->humanObject.entity.frame;
        const float healthBefore = player->GetInterface()->humanObject.health;
        const S_vector direction = ToVector(hit.direction), position = ToVector(hit.position), normal = ToVector(hit.normal);
        const int result = g_hit(player, nullptr, hit.hitType, &direction, &position, &normal, hit.damage, attacker, hit.bodyPart, frame);
        UpdateHudHealth(player);
        LOG_IF(Damage, "%s of player %u's game hit us: type %d, part %lu, damage %.1f, health now %.1f",
            gunfire::NameOf(attacker).text, hit.id, hit.hitType,
            static_cast<unsigned long>(hit.bodyPart), hit.damage, player->GetInterface()->humanObject.health);
        SendReaction(player, result, healthBefore, hit.hitType, &direction, &position, &normal, hit.damage, hit.bodyPart);
    }

    int ReplayHit(void* target, bool fatal, int hitType, const S_vector& direction, const S_vector& position,
        const S_vector& normal, float damage, unsigned long bodyPart, void* attacker)
    {
        auto* human = static_cast<MafiaSDK::C_Human*>(target);
        float* healthBlock = &game::Field<float>(human, game::kHumanHealth);
        float saved[game::kHumanHealthValues];
        memcpy(saved, healthBlock, sizeof(saved));
        healthBlock[0] = fatal ? 0.01f : 1000.0f;
        const float applied = fatal && damage < 1.0f ? 1.0f : damage;
        car_damage::MuteScope mute;  // a run-over's car is the attacker: what the hit does to it is not ours
        const int result = g_hit(human, nullptr, hitType, &direction, &position, &normal, applied,
            static_cast<MafiaSDK::C_Actor*>(attacker), bodyPart, human->GetInterface()->entity.frame);
        if (!fatal)
            memcpy(healthBlock, saved, sizeof(saved));
        return result;
    }

    ClientHitScope::ClientHitScope() { ++g_clientHits; }
    ClientHitScope::~ClientHitScope() { --g_clientHits; }
    bool ApplyingClientHit() { return g_clientHits > 0; }

    int ApplyHit(void* target, int hitType, const S_vector& direction, const S_vector& position, const S_vector& normal,
        float damage, void* attacker, unsigned long bodyPart)
    {
        auto* human = static_cast<MafiaSDK::C_Human*>(target);
        return g_hit(human, nullptr, hitType, &direction, &position, &normal, damage, static_cast<MafiaSDK::C_Actor*>(attacker),
            bodyPart, human->GetInterface()->entity.frame);
    }

    void PlayHitReaction(const net::HitReactMsg& react)
    {
        auto* puppet = static_cast<MafiaSDK::C_Human*>(players::PuppetOf(react.id));
        if (!puppet)
            return;
        MafiaSDK::C_Human_Interface* human = puppet->GetInterface();
        // A dead puppet stays dead; a seated one is left alone, a hit could make its AI leave the car
        if (human->health <= 0.0f || !human->entity.isActive || game::CarOf(puppet) || human->carLeavingOrEntering)
        {
            LOG_IF(Damage, "player %u took a hit, puppet not reacting (health %.1f, in car %d)", react.id, human->health,
                game::CarOf(puppet) || human->carLeavingOrEntering);
            return;
        }

        // The original Hit (not the hook, which keeps puppets immune), no attacker so its AI has nobody to
        // turn on. A reaction gets health to spare and every health value back afterwards (Hit also takes
        // health off the limbs, which would add up hit after hit). The fatal hit gets health it cannot
        // survive, so the engine plays the death that fits the hit.
        const int result = ReplayHit(puppet, react.fatal != 0, react.hitType, ToVector(react.direction), ToVector(react.position),
            ToVector(react.normal), react.damage, react.bodyPart);

        if (react.fatal)
        {
            players::OnPuppetKilled(react.id);
            LOG("player %u took a fatal hit: puppet dies (type %d, part %lu, result %d, health %.1f)", react.id,
                react.hitType, static_cast<unsigned long>(react.bodyPart), result, human->health);
            return;
        }
        players::OnHitReaction(react.id);
        LOG_IF(Damage, "player %u took a hit: puppet reacts (type %d, part %lu, result %d)", react.id, react.hitType,
            static_cast<unsigned long>(react.bodyPart), result);
    }

    const Harm& LastHarm() { return g_harm; }

    void ShowLocalHealth()
    {
        if (MafiaSDK::C_Player* player = LocalPlayer())
            UpdateHudHealth(player);
    }

    void KillPuppet(void* puppet, int lying)
    {
        g_killingPuppet = true;
        g_lying = lying >= 0 && g_animIndex(lying) >= 0 ? lying : -1;
        const bool chosen = g_lying >= 0;
        reinterpret_cast<ForceDeathFn>(game::kHumanForceDeath)(puppet, nullptr);
        g_lying = -1;
        g_killingPuppet = false;
        if (chosen)
            game::Field<int32_t>(puppet, game::kHumanAction) = game::Field<int32_t>(puppet, game::kHumanActionWanted) = lying;
    }

    namespace
    {
        bool Init()
        {
            net::On<net::HitMsg>(ApplyRemoteHit);
            net::On<net::HitReactMsg>(PlayHitReaction);
            return game::Hook(game::kHumanHit, &HitHook, &g_hit) && game::Hook(game::kPedestrianAnimIndex, &AnimIndexHook, &g_animIndex);
        }
    }

    const Module kModule = {"combat", Init, nullptr, nullptr, nullptr};
}
