#include "remote_players.h"

#include <cmath>
#include <cstdio>
#include <cstring>

#include "../arms.h"
#include "../combat.h"
#include "../game/engine.h"
#include "../log.h"
#include "../net/session.h"
#include "../police.h"
#include "../respawn.h"
#include "../traffic/ai_humans.h"
#include "../vehicles/railways.h"
#include "../vehicles/remote_cars.h"
#include "../vehicles/start_place.h"
#include "skins.h"

namespace coop::players
{
    namespace
    {
        constexpr float kSnapDistance = 5.0f;  // farther than this we teleport instead of smoothing
        constexpr float kSmoothing = 15.0f;    // higher = follows the network state more tightly

        using game::Distance;
        using game::Field;
        using game::Lerp;
        using game::LocalPlayer;
        using game::ToNet;
        using game::ToVector;

        // Right after a mission load the scene is not ready for new actors yet
        constexpr DWORD kSpawnDelayAfterLoad = 2000;

        constexpr DWORD kStateSendInterval = 50;  // ms, ~20 Hz
        constexpr DWORD kStatusInterval = 5000;   // ms

        struct RemotePlayer
        {
            bool present = false;
            char nick[net::kNickLength] = {};
            bool hasState = false;
            net::PlayerStateMsg state;
            MafiaSDK::C_Human* puppet = nullptr;
            bool ownerWasReloading = false;
            uint16_t lastAmmo = 0;
            bool dead = false;  // the puppet played its death; the corpse stays until the owner lives again
            bool bornDead = false;  // dead already when the puppet was made
            DWORD deathSeenAt = 0;  // the owner's state said dead, the puppet still lives (waits for the fatal hit)
            DWORD killedAt = 0;     // a fatal hit killed the puppet, maybe before the owner's state says dead
            DWORD animLocalStuckSince = 0;
            uint8_t puppetLife = 0;  // the owner's life (LifeOf) the puppet was made in
            DWORD heldUntil = 0;  // plays a scene (HoldPuppet)
            uint8_t reactionAnim = 0;  // the hit reaction the puppet plays (combat::PlayHitReaction), 0 = none
            DWORD reactionUntil = 0;
            uint8_t dropsApplied = 0;  // the owner's drop count (PlayerStateMsg.drops) the puppet has played up to
            DWORD dropWaitSince = 0;   // the owner's state counts a drop whose message has not come yet
        };

        RemotePlayer g_remotes[net::kMaxPlayers];
        uint8_t g_localDrops = 0;  // our own player's drop count
        uint8_t g_missionLoads = 0;

        DWORD g_missionLoadedAt = 0;

        bool InLocalMission(const net::PlayerStateMsg& state)
        {
            const char* mission = MafiaSDK::GetCurrentMissionName();
            return mission && _stricmp(mission, state.mission) == 0;
        }

        MafiaSDK::C_Human* SpawnPuppet(uint8_t id, const net::PlayerStateMsg& state)
        {
            char frameName[32];
            sprintf(frameName, "coop_player_%u", id);
            const char* model = skins::ModelOf(id);
            MafiaSDK::C_Human* human = game::CreateHuman(model, frameName, ToVector(state.position));
            if (!human)
            {
                LOG("cannot load puppet model %s", model);
                return nullptr;
            }
            // Players have it set, Enemy actors clear: with it the idle timer (+0x590) plays the idle fidget the
            // owner plays too (the fists stance)
            Field<uint8_t>(human, game::kHumanStanceEnabled) = 1;
            // Enemy actors are the police's type from the start, and the police cannot hit the police
            Field<uint32_t>(human, game::kHumanType) = game::kHumanTypePlayer;

            // The engine leaves whatever was in the memory there, and ApplyPose eases on from it: a number out of nowhere
            // could turn the upper half anywhere, and not a number takes it off
            S_vector& pose = Field<S_vector>(human, game::kHumanPose);
            const S_vector left = pose, theirs = ToVector(state.pose);
            pose = game::IsFinite(theirs) ? theirs : ToVector(state.position);
            LOG_IF(Puppets, "a new puppet's pose: (%.1f, %.1f, %.1f), the game left (%g, %g, %g)", pose.x, pose.y, pose.z, left.x, left.y, left.z);

            auto& entity = human->GetInterface()->entity;
            entity.rotation = ToVector(state.rotation);
            return human;
        }

        // The puppet is gone, and with it all we noted about it
        void ResetPuppet(RemotePlayer& remote)
        {
            remote.puppet = nullptr;
            remote.dead = false;
            remote.deathSeenAt = remote.killedAt = 0;
            remote.heldUntil = 0;
            remote.reactionAnim = 0;
            remote.animLocalStuckSince = 0;
            remote.ownerWasReloading = false;
            remote.lastAmmo = 0;
        }

        void DespawnPuppet(RemotePlayer& remote)
        {
            if (!remote.puppet)
                return;
            if (const void* car = remote.dead ? game::CarOf(remote.puppet) : nullptr)
                Field<uint8_t>(car, game::kCarTrafficDriverDead) = 0;  // or it brakes for good, whoever drives it next
            vehicles::OnPuppetRemoved(static_cast<uint8_t>(&remote - g_remotes));
            police::Forget(remote.puppet);
            game::DeleteHuman(remote.puppet);
            ResetPuppet(remote);
        }

        constexpr DWORD kDropWaitMs = 1000;

        // A drop takes the weapon out of the hands with its own message and animation (weapon_drops, PuppetThrowWeapon),
        // which may come before or after the state saying the hands are empty. Until both agree the state's weapon waits.
        bool WaitsForDrop(RemotePlayer& remote)
        {
            const auto ahead = static_cast<int8_t>(remote.state.drops - remote.dropsApplied);
            if (ahead < 0)
                return true;  // a state from before the drop the puppet already played
            if (ahead == 0)
            {
                remote.dropWaitSince = 0;
                return false;
            }
            if (!remote.dropWaitSince)
                remote.dropWaitSince = GetTickCount();
            if (GetTickCount() - remote.dropWaitSince < kDropWaitMs)
                return true;
            remote.dropsApplied = remote.state.drops;  // the message never came (no puppet then...): follow the state
            remote.dropWaitSince = 0;
            return false;
        }

        // The owner's aim pose, eased in; aimed or relaxed as the owner is
        void ApplyPose(MafiaSDK::C_Human* puppet, const net::PlayerStateMsg& state, float dt)
        {
            S_vector current = Field<S_vector>(puppet, game::kHumanPose);
            const S_vector target = ToVector(state.pose);
            // One bad number would stay in the smoothing for good, and the puppet is seen without its upper half
            const bool ours = game::IsFinite(current), theirs = game::IsFinite(target);
            if (!ours || !theirs)
            {
                static DWORD told = 0;
                if (GetTickCount() - told > 1000)
                    LOG("the pose of player %u is not a number: %s", state.id, theirs ? "the puppet's" : "theirs");
                told = GetTickCount();
                if (!theirs)
                    return;
                current = target;
            }
            // In a wagon the point goes along with it, and one left on the way is soon behind; the engine turns the head gradually itself
            const bool rides = state.ride.rail >= 0;
            const S_vector pose = rides ? target : Lerp(current, target, 1.0f - std::exp(-kSmoothing * dt));
            arms::SetPose(puppet, state.aiming != 0, pose);
        }

        // In a car seat: the car moves the puppet; the owner's aim and drive-by pose still apply.
        // The weapon only comes out while the owner aims: an idle gun in hand reads as a drive-by.
        void ApplyCarSeatState(RemotePlayer& remote)
        {
            const net::PlayerStateMsg& state = remote.state;
            auto* human = remote.puppet->GetInterface();

            // Steering, raising the arm out of the window, turning it and putting it back are the engine's own, played on
            // the change of `isAiming`. Writing the owner's anim state here made it think they played already.
            arms::Aim(remote.puppet, state.aiming != 0);
            if (state.aiming)
            {
                if (arms::HeldBy(remote.puppet) != state.weapon)
                    arms::Equip(remote.puppet, state.weapon);
                Field<S_vector>(remote.puppet, game::kHumanShotTarget) = ToVector(state.aimTarget);
                return;
            }
            // The weapon goes once the arm is back in
            const bool armIn = Field<int32_t>(remote.puppet, game::kHumanCarStance) != game::kCarStanceAims
                && Field<int32_t>(remote.puppet, game::kHumanCarStanceTime) < 0;
            if (armIn && arms::HeldBy(remote.puppet) != 0)
                arms::Equip(remote.puppet, 0);
        }

        // On foot the engine moves animStateLocal towards animState by itself, and forcing it every frame
        // breaks its transitions. After some car exits it gets stuck though; then it is pulled along once.
        constexpr DWORD kAnimLocalStuckMs = 500;

        // How long a dead owner's puppet waits for the fatal hit before it just drops dead
        constexpr DWORD kFatalHitWaitMs = 500;
        // How long states from before the fatal hit may still say the owner lives
        constexpr DWORD kFatalHitAheadMs = 1000;

        // Up to this long a hit reaction keeps the owner's anim state off the puppet
        constexpr DWORD kMaxReactionMs = 1500;

        // A hit reaction is an anim state of its own: writing the owner's state cuts it in the same frame
        bool PlaysReaction(RemotePlayer& remote)
        {
            const auto* human = remote.puppet->GetInterface();
            if (remote.reactionAnim && GetTickCount() < remote.reactionUntil
                && (human->animState == remote.reactionAnim || human->animStateLocal == remote.reactionAnim))
                return true;
            remote.reactionAnim = 0;
            return false;
        }

        void ApplyState(MafiaSDK::C_Human* puppet, const net::PlayerStateMsg& state, float dt, DWORD& animLocalStuckSince,
            bool holdAnim)
        {
            auto* human = puppet->GetInterface();
            const S_vector target = ToVector(state.position);

            if (Distance(human->entity.position, target) > kSnapDistance)
            {
                human->entity.position = target;
                human->entity.rotation = ToVector(state.rotation);
            }
            else
            {
                const float t = 1.0f - std::exp(-kSmoothing * dt);
                human->entity.position = Lerp(human->entity.position, target, t);
                human->entity.rotation = Lerp(human->entity.rotation, ToVector(state.rotation), t);
            }

            if (holdAnim)
                return;

            // The anim mode byte (SDK: isInAnimWithCar) belongs to the anim state too; left unsynced, a puppet
            // keeps the value it had in a car seat and handles its weapon as if still sitting there.
            // Only the requested values are written; the engine moves the *Local ones along itself, playing
            // the transitions (standing up from a crouch...). If they get stuck, they are pulled along once.
            human->animState = state.animState;
            human->isInAnimWithCar = state.animMode;
            const bool settled = human->animStateLocal == state.animState && human->isInAnimWithCarLocal == state.animMode;
            if (settled)
                animLocalStuckSince = 0;
            else if (!animLocalStuckSince)
                animLocalStuckSince = GetTickCount();
            else if (GetTickCount() - animLocalStuckSince > kAnimLocalStuckMs)
            {
                human->animStateLocal = state.animState;
                human->isInAnimWithCarLocal = state.animMode;
                animLocalStuckSince = 0;
            }
            human->isDucking = state.ducking != 0;
            arms::Aim(puppet, state.aiming != 0);
        }

    }

    void OnPlayerJoined(uint8_t id, const char* nick)
    {
        RemotePlayer& remote = g_remotes[id];
        remote = {};
        remote.present = true;
        strncpy(remote.nick, nick, net::kNickLength - 1);
    }

    void OnPlayerLeft(uint8_t id)
    {
        RemotePlayer& remote = g_remotes[id];
        if (remote.puppet && LocalPlayer())
            DespawnPuppet(remote);
        remote = {};
    }

    void OnPlayerState(const net::PlayerStateMsg& state)
    {
        RemotePlayer& remote = g_remotes[state.id];
        if (!remote.present)
            return;
        if (!remote.hasState)
            remote.dropsApplied = state.drops;  // drops from before we met never come as messages
        remote.state = state;
        remote.state.mission[net::kMissionLength - 1] = 0;
        remote.hasState = true;
    }

    // The thrower's hands: charging, the throw, a charge broken off. The projectile itself comes from the thrower's
    // game (throwables); the one the puppet's throw would make is not made.
    void OnThrow(const net::ThrowMsg& msg)
    {
        RemotePlayer& remote = g_remotes[msg.id];
        MafiaSDK::C_Human* puppet = remote.puppet;
        if (!puppet || remote.dead || game::CarOf(puppet) || puppet->GetInterface()->carLeavingOrEntering)
            return;
        const auto doShoot = reinterpret_cast<void(__fastcall*)(void*, void*, BOOL, const S_vector*)>(game::kHumanDoShoot);
        // Somewhere ahead of the puppet: Do_Shoot gets a target for throwables (the projectile is not ours anyway)
        const auto& entity = puppet->GetInterface()->entity;
        const S_vector target = {entity.position.x + entity.rotation.x * 10.0f, entity.position.y + 1.0f,
            entity.position.z + entity.rotation.z * 10.0f};
        const bool charging = Field<uint8_t>(puppet, game::kHumanThrowCharging) != 0;
        switch (msg.phase)
        {
        case net::ThrowPhase::Charge:
            if (Field<uint16_t>(puppet, game::kHumanItemInHand) != msg.weapon)
                arms::Equip(puppet, msg.weapon);
            doShoot(puppet, nullptr, TRUE, &target);
            break;
        case net::ThrowPhase::Release:
            if (!charging)
                doShoot(puppet, nullptr, TRUE, &target);
            // Charged long enough for a throw (more than 400 ms), however long the puppet has been charging
            Field<int32_t>(puppet, game::kHumanThrowChargeStart) -= 2000;
            doShoot(puppet, nullptr, FALSE, &target);
            break;
        case net::ThrowPhase::Cancel:
            if (charging)
                arms::Equip(puppet, arms::HeldBy(puppet));  // ends the charge without a throw
            break;
        }
        LOG_IF(Weapons, "player \"%s\": throw phase %d, puppet charging %d -> %d, action %X", remote.nick, static_cast<int>(msg.phase),
            charging, Field<uint8_t>(puppet, game::kHumanThrowCharging), Field<int32_t>(puppet, game::kHumanActionWanted));
    }

    void OnMissionLoaded()
    {
        g_missionLoadedAt = GetTickCount();
        ++g_missionLoads;
        for (auto& remote : g_remotes)
            ResetPuppet(remote);
    }

    void Update(float dt)
    {
        if (!LocalPlayer())
            return;

        for (uint8_t id = 0; id < net::kMaxPlayers; ++id)
        {
            RemotePlayer& remote = g_remotes[id];
            if (!remote.present || !remote.hasState)
                continue;

            if (!remote.state.inWorld || !InLocalMission(remote.state))
            {
                DespawnPuppet(remote);
                continue;
            }

            // The owner's game started again, or they came back to life elsewhere, maybe too fast for any state to say they
            // left the world: the puppet still has the old one's weapon, pose, wounds and police record
            if (remote.puppet && LifeOf(id) != remote.puppetLife)
            {
                LOG("player %u \"%s\" starts again: a fresh puppet", id, remote.nick);
                DespawnPuppet(remote);
                continue;
            }

            if (!remote.puppet)
            {
                if (GetTickCount() - g_missionLoadedAt < kSpawnDelayAfterLoad)
                    continue;
                remote.puppet = SpawnPuppet(id, remote.state);
                LOG("spawned puppet for player %u \"%s\", %s: %s", id, remote.nick, skins::ModelOf(id), remote.puppet ? "ok" : "FAILED");
                if (!remote.puppet)
                {
                    remote.hasState = false;  // retry on the next state instead of every frame
                    continue;
                }
                remote.puppetLife = LifeOf(id);
                remote.bornDead = remote.state.health <= 0.0f && !remote.state.inCar;
            }

            // Deaths follow the owner's health. The fatal hit (combat::PlayHitReaction) usually kills the puppet
            // with the death animation that fits it; without one in time (it may come after the state) the puppet
            // just drops dead.
            if (remote.state.health <= 0.0f)
            {
                if (!remote.deathSeenAt)
                    remote.deathSeenAt = GetTickCount();
                // Dead before their puppet was made: no hit will follow
                if (!remote.dead && (remote.bornDead || GetTickCount() - remote.deathSeenAt > kFatalHitWaitMs))
                {
                    combat::KillPuppet(remote.puppet, remote.state.deathAnim);
                    remote.dead = true;
                    LOG("player \"%s\" died, no fatal hit came", remote.nick);
                }
                continue;
            }
            remote.deathSeenAt = 0;
            if (remote.dead && GetTickCount() - remote.killedAt > kFatalHitAheadMs)
            {
                DespawnPuppet(remote);  // the owner lives again: a fresh puppet spawns next frame
                continue;
            }
            if (remote.dead)
                continue;  // killed by the fatal hit, the owner's state saying so is on its way

            if (remote.heldUntil)
            {
                if (GetTickCount() < remote.heldUntil)
                    continue;
                remote.heldUntil = 0;
            }

            // In a car the puppet sits in the car's seat and the car moves it (vehicles module). The puppet's
            // own state counts too: it may start getting in before the owner's next state says so.
            const auto* human = remote.puppet->GetInterface();
            const railways::Ride ride = railways::FollowRide(id, remote.puppet, remote.state);
            if (ride == railways::Ride::Busy || human->carLeavingOrEntering)
                continue;  // a get in / get out animation runs: hands off
            skins::Follow(id, remote.puppet);
            if (ride == railways::Ride::No && (remote.state.inCar || vehicles::IsSeated(id) || human->playersCar))
            {
                if (human->playersCar)
                {
                    ApplyCarSeatState(remote);
                    ApplyPose(remote.puppet, remote.state, dt);
                }
                continue;
            }

            net::PlayerStateMsg state = remote.state;
            if (ride == railways::Ride::Yes)
            {
                // Its place is in the wagon's space; what it aims at is a point in our world
                state.position = state.ridePosition;
                state.rotation = state.rideFacing;
                state.pose = ToNet(railways::ToWorld(state.ride, ToVector(state.pose)));
            }
            ApplyState(remote.puppet, state, dt, remote.animLocalStuckSince, PlaysReaction(remote));
            ApplyPose(remote.puppet, state, dt);
            if (!WaitsForDrop(remote))
                arms::Follow(remote.puppet, remote.state.weapon);

            // Reloads follow the owner. The reload is over as soon as the owner's magazine refilled, however
            // that happened: the full animation, a roll, or the crouch+jump trick that plays no animation at all
            const bool ownerReloading = remote.state.reloading != 0;
            const bool magazineRefilled = remote.state.ammo > remote.lastAmmo && remote.state.weapon != game::kItemShotgun;
            if (ownerReloading && !remote.ownerWasReloading && !magazineRefilled && arms::HeldBy(remote.puppet) != 0)
                arms::StartReload(remote.puppet);
            else if (arms::IsReloading(remote.puppet) && (!ownerReloading || magazineRefilled))
                arms::EndReload(remote.puppet);
            remote.ownerWasReloading = ownerReloading;
            remote.lastAmmo = remote.state.ammo;
        }
    }

    bool CaptureLocalState(net::PlayerStateMsg& state)
    {
        MafiaSDK::C_Player* player = LocalPlayer();
        const char* mission = MafiaSDK::GetCurrentMissionName();
        if (!player || !mission)
            return false;

        const auto& human = player->GetInterface()->humanObject;
        strncpy(state.mission, mission, net::kMissionLength - 1);
        // The model frame is where the player is seen; the entity position lags behind during some
        // animations (stepping up a stair), and a puppet following it would jump and blink
        MafiaSDK::I3D_Frame* frame = human.entity.frame;
        state.position = ToNet(frame ? frame->GetInterface()->position : human.entity.position);
        state.rotation = ToNet(human.entity.rotation);
        state.health = human.health;
        if (human.health <= 0.0f)
            state.deathAnim = static_cast<int16_t>(Field<int32_t>(player, game::kHumanAction));
        state.animState = human.animStateLocal;
        state.animMode = human.isInAnimWithCarLocal;
        state.aimTarget = ToNet(Field<S_vector>(player, game::kHumanShotTarget));
        state.pose = ToNet(arms::LocalPose());
        state.ducking = human.isDucking ? 1 : 0;
        state.aiming = human.isAiming ? 1 : 0;
        state.inCar = game::CarOf(player) || (human.carLeavingOrEntering && !game::IsRailway(human.carLeavingOrEntering)) ? 1 : 0;
        railways::CaptureRide(state);
        state.reloading = arms::Reloads(player) ? 1 : 0;
        vehicles::CaptureLocalSeat(state);

        const int32_t ammo = Field<int32_t>(player, game::kHumanAmmoInHand);
        state.ammo = ammo > 0 ? static_cast<uint16_t>(ammo) : 0;
        state.drops = g_localDrops;
        state.missionLoads = g_missionLoads;
        state.respawns = respawn::Count();

        const uint16_t inHand = Field<uint16_t>(player, game::kHumanItemInHand);
        state.weapon = inHand < 256 ? static_cast<uint8_t>(inHand) : 0;
        return true;
    }

    uint8_t PuppetOwner(const void* actor)
    {
        if (!actor)
            return kNoPlayer;
        for (uint8_t id = 0; id < net::kMaxPlayers; ++id)
            if (g_remotes[id].puppet == actor)
                return id;
        return kNoPlayer;
    }

    void* PuppetOf(uint8_t id)
    {
        return id < net::kMaxPlayers ? g_remotes[id].puppet : nullptr;
    }

    const char* NickOf(uint8_t id)
    {
        return id < net::kMaxPlayers ? g_remotes[id].nick : "";
    }

    void OnHitReaction(uint8_t id)
    {
        RemotePlayer& remote = g_remotes[id];
        if (!remote.puppet)
            return;
        remote.reactionAnim = remote.puppet->GetInterface()->animState;
        remote.reactionUntil = GetTickCount() + kMaxReactionMs;
    }

    void OnPuppetKilled(uint8_t id)
    {
        RemotePlayer& remote = g_remotes[id];
        if (remote.puppet && !remote.dead)
        {
            remote.dead = true;
            remote.killedAt = GetTickCount();
            remote.reactionAnim = 0;
            LOG("player \"%s\" died", remote.nick);
        }
    }

    void HolsterPuppet(uint8_t id)
    {
        RemotePlayer& remote = g_remotes[id];
        if (remote.puppet && arms::HeldBy(remote.puppet) != 0)
            arms::Equip(remote.puppet, 0);
    }

    uint8_t CountLocalDrop()
    {
        return ++g_localDrops;
    }

    void OnRemoteDrop(uint8_t id, uint8_t drops)
    {
        if (id < net::kMaxPlayers)
        {
            g_remotes[id].dropsApplied = drops;
            g_remotes[id].dropWaitSince = 0;
        }
    }

    bool PuppetThrowWeapon(uint8_t id, uint8_t weapon)
    {
        if (id >= net::kMaxPlayers)
            return false;
        RemotePlayer& remote = g_remotes[id];
        MafiaSDK::C_Human* puppet = remote.puppet;
        if (!puppet || remote.dead || weapon == 0)
            return false;
        const auto* human = puppet->GetInterface();
        if (human->health <= 0.0f || game::CarOf(puppet) || human->carLeavingOrEntering)
            return false;

        // It throws away what it holds: the weapon goes into its hands at once if it is not there yet. A weapon
        // change still running would refuse the throw (Do_ChangeWeapon), the instant one ends it.
        if (Field<uint16_t>(puppet, game::kHumanItemInHand) != weapon || Field<uint8_t>(puppet, game::kHumanChangingWeapon))
            arms::Equip(puppet, weapon);
        if (arms::IsReloading(puppet))
            arms::EndReload(puppet);
        reinterpret_cast<void(__fastcall*)(void*, void*)>(game::kHumanDoWeaponDrop)(puppet, nullptr);
        arms::OnDropped(puppet, weapon);
        LOG_IF(Weapons, "player \"%s\": puppet throws weapon %u away", remote.nick, weapon);
        return true;
    }

    bool RemotePosition(uint8_t id, S_vector& position)
    {
        if (id >= net::kMaxPlayers)
            return false;
        const RemotePlayer& remote = g_remotes[id];
        if (!remote.present || !remote.hasState || !remote.state.inWorld || !InLocalMission(remote.state))
            return false;
        position = ToVector(remote.state.position);
        return true;
    }

    bool RemotePose(uint8_t id, S_vector& position, S_vector& facing)
    {
        if (!RemotePosition(id, position))
            return false;
        const net::Vec3& rotation = g_remotes[id].state.rotation;
        facing = game::Normalized(S_vector{rotation.x, 0.0f, rotation.z});
        return true;
    }

    void HoldPuppet(uint8_t id, uint32_t ms)
    {
        if (id >= net::kMaxPlayers || !g_remotes[id].puppet)
            return;
        g_remotes[id].heldUntil = ms ? GetTickCount() + ms : 0;
    }

    uint8_t LifeOf(uint8_t id)
    {
        return id < net::kMaxPlayers ? g_remotes[id].state.missionLoads + g_remotes[id].state.respawns : 0;
    }

    bool IsInCar(uint8_t id)
    {
        return id < net::kMaxPlayers && g_remotes[id].hasState && g_remotes[id].state.inCar;
    }

    void LogPuppets()
    {
        for (uint8_t id = 0; id < net::kMaxPlayers; ++id)
        {
            const RemotePlayer& remote = g_remotes[id];
            if (!remote.puppet)
                continue;
            const auto* human = remote.puppet->GetInterface();
            LOG("  puppet %u: car %p entering %p animWithCar %u/%u anim %u/%u id %d | owner anim %u/%u inCar %u weapon %u/%u | aim %u/%u stance %d (%d ms) carAim %.2f",
                id, human->playersCar, human->carLeavingOrEntering, human->isInAnimWithCar, human->isInAnimWithCarLocal,
                human->animState, human->animStateLocal, Field<int32_t>(remote.puppet, game::kHumanAction), remote.state.animState, remote.state.animMode,
                remote.state.inCar, arms::HeldBy(remote.puppet), remote.state.weapon, human->isAiming, remote.state.aiming,
                Field<int32_t>(remote.puppet, game::kHumanCarStance), Field<int32_t>(remote.puppet, game::kHumanCarStanceTime),
                Field<float>(remote.puppet, game::kHumanCarAim));
        }
    }

    int SpawnedCount()
    {
        int count = 0;
        for (const auto& remote : g_remotes)
            count += remote.puppet ? 1 : 0;
        return count;
    }

    namespace
    {
        DWORD g_lastStateSent = 0;
        DWORD g_lastStatus = 0;

        // bool __thiscall C_Human::Do_Shoot(BOOL shooting, const S_vector* target): one call per round,
        // on foot and from a car alike (a call site in the on-foot controls missed shots from cars).
        // Fists and melee weapons strike with no target at all.
        using DoShootFn = bool(__fastcall*)(MafiaSDK::C_Human*, void*, BOOL, const S_vector*);
        DoShootFn g_doShoot = nullptr;

        bool __fastcall DoShootHook(MafiaSDK::C_Human* human, void* edx, BOOL shooting, const S_vector* target)
        {
            // Empty-gun clicks are not shots; puppets firing on our side are not ours to send
            MafiaSDK::C_Player* player = LocalPlayer();
            if (player && human == static_cast<void*>(player) && Field<int32_t>(human, game::kHumanWeaponClass) == game::kItemTypeThrowable)
            {
                // A throwable: the button charges, letting go throws (or breaks the charge off)
                const bool chargingBefore = Field<uint8_t>(human, game::kHumanThrowCharging) != 0;
                const bool done = g_doShoot(human, edx, shooting, target);
                const bool charging = Field<uint8_t>(human, game::kHumanThrowCharging) != 0;
                if (charging != chargingBefore)
                {
                    net::ThrowMsg msg;
                    const uint16_t inHand = Field<uint16_t>(human, game::kHumanItemInHand);
                    msg.weapon = inHand < 256 ? static_cast<uint8_t>(inHand) : 0;
                    const bool throws = (Field<int32_t>(human, game::kHumanActionWanted) & 0x1FF) == game::kActionThrow
                        || (Field<int32_t>(human, game::kHumanAction) & 0x1FF) == game::kActionThrow;
                    msg.phase = charging ? net::ThrowPhase::Charge : throws ? net::ThrowPhase::Release : net::ThrowPhase::Cancel;
                    net::Send(msg);
                    LOG_IF(Weapons, "we throw: phase %d, weapon %u", static_cast<int>(msg.phase), msg.weapon);
                }
                return done;
            }
            // Bullets go out where they are made (gunfire), a strike here: our player's, and the host's AI humans'
            if (shooting)
            {
                net::ShotMsg shot;
                const int kind = Field<int32_t>(human, game::kHumanWeaponClass);
                const bool strikes = kind == 0 || kind > game::kItemTypeThrowable;
                const bool ours = player && human == static_cast<void*>(player) && !target;
                if (ours || (strikes && net::GetMode() == net::Mode::Host && !Field<uint8_t>(human, game::kHumanTriggerHeld)
                        && !arms::IsReplayed(human) && traffic::RefOf(human, shot.shooter)))
                {
                    const uint16_t inHand = Field<uint16_t>(human, game::kHumanItemInHand);
                    shot.weapon = inHand < 256 ? static_cast<uint8_t>(inHand) : 0;
                    shot.melee = 1;
                    net::Send(shot);
                }
            }
            return g_doShoot(human, edx, shooting, target);
        }

        // --- diagnostics: the fists stance, our player's and every puppet's ---

        struct StanceSample
        {
            uint8_t active, enabled, aiming, guarding;
            uintptr_t block;
            int32_t timer, timer2, action, wanted, weaponClass, d8, e0;

            bool SameBesidesTimers(const StanceSample& o) const
            {
                return active == o.active && enabled == o.enabled && aiming == o.aiming && guarding == o.guarding && block == o.block
                    && action == o.action && wanted == o.wanted && weaponClass == o.weaponClass && d8 == o.d8 && e0 == o.e0;
            }
        };

        constexpr DWORD kStanceLogInterval = 250;  // ms between lines while only the timers change

        struct StanceLog
        {
            bool valid = false;
            StanceSample last{};
            DWORD loggedAt = 0;
        };
        StanceLog g_stanceLogs[net::kMaxPlayers + 1];  // [kMaxPlayers]: our player

        StanceSample SampleStance(const void* human)
        {
            StanceSample sample;
            sample.active = Field<uint8_t>(human, 0x5D);
            sample.enabled = Field<uint8_t>(human, game::kHumanStanceEnabled);
            sample.aiming = Field<uint8_t>(human, game::kHumanAiming);
            sample.guarding = Field<uint8_t>(human, game::kHumanGuarding);
            sample.block = Field<uintptr_t>(human, game::kHumanStanceBlock);
            sample.timer = Field<int32_t>(human, game::kHumanStanceTimer);
            sample.timer2 = Field<int32_t>(human, game::kHumanStanceTimer + 4);
            sample.action = Field<int32_t>(human, game::kHumanAction);
            sample.wanted = Field<int32_t>(human, game::kHumanActionWanted);
            sample.weaponClass = Field<int32_t>(human, game::kHumanWeaponClass);
            sample.d8 = Field<int32_t>(human, 0xD8);
            sample.e0 = Field<int32_t>(human, 0xE0);
            return sample;
        }

        void LogStance(StanceLog& log, const char* who, const void* human)
        {
            if (!human)
            {
                log.valid = false;
                return;
            }
            const StanceSample sample = SampleStance(human);
            const DWORD now = GetTickCount();
            const bool changed = !log.valid || !sample.SameBesidesTimers(log.last);
            const bool timerRuns = sample.timer != log.last.timer && sample.timer > -1000 && now - log.loggedAt >= kStanceLogInterval;
            if (changed || timerRuns)
            {
                LOG("stance %s: active %u block %p timer %d/%d enabled %u action %X wanted %X aiming %u guard %u class %d d8 %X e0 %X",
                    who, sample.active, reinterpret_cast<void*>(sample.block), sample.timer, sample.timer2, sample.enabled,
                    sample.action, sample.wanted, sample.aiming, sample.guarding, sample.weaponClass, sample.d8, sample.e0);
                log.loggedAt = now;
            }
            log.last = sample;
            log.valid = true;
        }

        void LogStances()
        {
            if (!log::Enabled(log::Category::Weapons))
                return;
            LogStance(g_stanceLogs[net::kMaxPlayers], "me", LocalPlayer());
            for (uint8_t id = 0; id < net::kMaxPlayers; ++id)
            {
                char who[40];
                sprintf(who, "puppet %u", id);
                LogStance(g_stanceLogs[id], who, g_remotes[id].dead ? nullptr : g_remotes[id].puppet);
            }
        }

        void SendLocalState()
        {
            net::PlayerStateMsg state;
            if (start_place::Settled() && CaptureLocalState(state))
            {
                net::Send(state);
            }
            else if (const char* mission = MafiaSDK::GetCurrentMissionName())
            {
                // Say so, or the others keep our puppet standing where we were last seen
                state.inWorld = 0;
                strncpy(state.mission, mission, net::kMissionLength - 1);
                net::Send(state);
            }
        }

        void LogStatus()
        {
            net::PlayerStateMsg state;
            if (!CaptureLocalState(state))
                return;
            LOG_IF(Puppets, "status: mission=%s me=(%.1f, %.1f, %.1f) weapon=%u net=%s puppets=%d", state.mission,
                state.position.x, state.position.y, state.position.z, state.weapon, net::IsActive() ? "on" : "off",
                SpawnedCount());
            if (log::Enabled(log::Category::Puppets))
                LogPuppets();
        }

        bool Init()
        {
            net::OnPlayerJoined(OnPlayerJoined);
            net::On<net::PlayerStateMsg>(OnPlayerState);
            net::On<net::ThrowMsg>(OnThrow);
            return game::Hook(game::kHumanDoShoot, &DoShootHook, &g_doShoot);
        }

        void Tick(float dt)
        {
            Update(dt);
            LogStances();

            const DWORD now = GetTickCount();
            if (now - g_lastStateSent >= kStateSendInterval)
            {
                g_lastStateSent = now;
                SendLocalState();
            }
            if (now - g_lastStatus >= kStatusInterval)
            {
                g_lastStatus = now;
                LogStatus();
            }
        }
    }

    const Module kModule = {"players", Init, Tick, OnMissionLoaded, OnPlayerLeft};
}
