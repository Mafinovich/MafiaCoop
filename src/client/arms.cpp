#include "arms.h"

#include <bitset>
#include <unordered_map>

#include "game/engine.h"
#include "gunfire.h"
#include "log.h"
#include "net/session.h"
#include "players/remote_players.h"
#include "traffic/ai_humans.h"
#include "vehicles/railways.h"

namespace coop::arms
{
    namespace
    {
        using game::Field;

        // Letting go of a strike this soon makes it a quick one
        constexpr DWORD kStrikeHoldMs = 60;
        constexpr DWORD kSwitchTimeoutMs = 1500;
        // A shot or a strike tells the weapon at once, the states around it may still be older
        constexpr DWORD kStatesBehindMs = 250;
        constexpr int kLoadedRounds = 50;  // a replayed weapon never runs dry: its owner decides when to reload

        struct Hands
        {
            bool known = false;         // told what to hold at least once
            uint8_t weapon = 0;
            std::bitset<256> carried;   // in its inventory
            DWORD switchStartedAt = 0;
            DWORD equippedAt = 0;
            bool reloading = false;
            bool striking = false;      // the trigger is held for a strike
            DWORD strikeReleaseAt = 0;
        };

        std::unordered_map<const void*, Hands> g_hands;

        void DoShoot(MafiaSDK::C_Human* human, BOOL shooting)
        {
            reinterpret_cast<void(__fastcall*)(void*, void*, BOOL, const S_vector*)>(game::kHumanDoShoot)(human, nullptr, shooting, nullptr);
        }

        // With the native animation, like the player's own switch: the new weapon is selected in the inventory and
        // Do_ChangeWeapon(0, 0) plays the change, swapping the model at its own moment. The old weapon stays in the
        // inventory, or there would be nothing to put away.
        void Switch(MafiaSDK::C_Human* human, Hands& hands, uint8_t weapon)
        {
            if (weapon == 0)
            {
                human->Do_Holster();
            }
            else
            {
                if (!hands.carried[weapon])
                {
                    S_GameItem item = {weapon, kLoadedRounds, kLoadedRounds, 0};
                    human->G_Inventory_Insert(item, FALSE);
                    hands.carried.set(weapon);
                }
                human->G_Inventory_SelectByID(weapon);
                human->Do_ChangeWeapon(0, 0);
            }
            LOG_IF(Puppets, "%s switches to weapon %u", gunfire::NameOf(human).text, weapon);
            hands.weapon = weapon;
            hands.switchStartedAt = GetTickCount();
        }

        // bool __thiscall C_Human::PoseSetPoseAimed / PoseSetPoseNormal(S_vector pose)
        using SetPoseFn = bool(__fastcall*)(MafiaSDK::C_Human*, void*, S_vector);
        SetPoseFn g_setPoseAimed = nullptr;
        SetPoseFn g_setPoseNormal = nullptr;

        S_vector g_localPose = {};
        bool g_settingPose = false;

        // The engine lets nobody look behind their back, but in a tram or a train it takes the way they face in the wagon's space
        // for one in the world's: in a wagon that goes the other way it turned the heads to what is behind, and never ahead
        bool Turn(SetPoseFn setPose, MafiaSDK::C_Human* human, void* edx, const S_vector& pose)
        {
            const net::RideRef ride = railways::RideOf(human);
            if (ride.rail < 0)
                return setPose(human, edx, pose);
            S_vector& facing = human->GetInterface()->entity.rotation;
            const S_vector inWagon = facing;
            facing = railways::DirectionToWorld(ride, inWagon);
            const bool done = setPose(human, edx, pose);
            facing = inWagon;
            return done;
        }

        bool __fastcall SetPoseAimedHook(MafiaSDK::C_Human* human, void* edx, S_vector pose)
        {
            if (!g_settingPose && IsReplayed(human))
                return false;  // its own AI must not move its aim
            if (human == static_cast<void*>(game::LocalPlayer()))
                g_localPose = pose;
            return Turn(g_setPoseAimed, human, edx, pose);
        }

        bool __fastcall SetPoseNormalHook(MafiaSDK::C_Human* human, void* edx, S_vector pose)
        {
            if (!g_settingPose && IsReplayed(human))
                return false;
            if (human == static_cast<void*>(game::LocalPlayer()))
                g_localPose = pose;
            return Turn(g_setPoseNormal, human, edx, pose);
        }

        bool Init()
        {
            return game::Hook(game::kHumanPoseSetAimed, &SetPoseAimedHook, &g_setPoseAimed)
                && game::Hook(game::kHumanPoseSetNormal, &SetPoseNormalHook, &g_setPoseNormal);
        }

        void Tick(float)
        {
            const DWORD now = GetTickCount();
            for (auto& [human, hands] : g_hands)
            {
                if (!hands.striking || static_cast<LONG>(now - hands.strikeReleaseAt) < 0)
                    continue;
                hands.striking = false;
                DoShoot(static_cast<MafiaSDK::C_Human*>(const_cast<void*>(human)), FALSE);
            }
        }

        void OnMissionLoaded()
        {
            g_hands.clear();
        }
    }

    bool IsReplayed(const void* human)
    {
        if (!human)
            return false;
        if (players::PuppetOwner(human) != players::kNoPlayer)
            return true;
        net::HumanRef ref;
        return net::GetMode() == net::Mode::Client && traffic::RefOf(human, ref);
    }

    uint8_t HeldBy(const void* human)
    {
        const auto it = g_hands.find(human);
        return it != g_hands.end() ? it->second.weapon : 0;
    }

    void Equip(MafiaSDK::C_Human* human, uint8_t weapon)
    {
        Hands& hands = g_hands[human];
        if (hands.weapon != 0)
        {
            human->G_Inventory_RemoveWeapon(hands.weapon);
            hands.carried.reset(hands.weapon);
        }
        if (weapon != 0)
        {
            S_GameItem item = {weapon, kLoadedRounds, kLoadedRounds, 0};
            human->G_Inventory_AddItem(item);
            human->G_Inventory_SelectByID(weapon);
            hands.carried.set(weapon);
        }
        human->Do_ChangeWeapon(0, 0);
        human->ChangeWeaponModel();
        if (weapon == 0)
            human->Do_Holster();

        LOG_IF(Puppets, "%s now holds weapon %u", gunfire::NameOf(human).text, weapon);
        hands.weapon = weapon;
        hands.known = true;
        hands.switchStartedAt = GetTickCount();
        hands.equippedAt = hands.switchStartedAt;
    }

    void Follow(MafiaSDK::C_Human* human, uint8_t weapon)
    {
        Hands& hands = g_hands[human];
        if (!hands.known)
        {
            hands.known = true;
            if (hands.weapon != weapon)
                Equip(human, weapon);
            return;
        }
        if (hands.weapon != weapon)
        {
            if (GetTickCount() - hands.equippedAt >= kStatesBehindMs)
                Switch(human, hands, weapon);
            return;
        }
        // The engine may refuse a switch (in the middle of another action): then do it at once
        if (Field<uint16_t>(human, game::kHumanItemInHand) != weapon && GetTickCount() - hands.switchStartedAt > kSwitchTimeoutMs)
        {
            LOG_IF(Puppets, "%s: animated switch did not happen, equipping at once", gunfire::NameOf(human).text);
            Equip(human, weapon);
        }
    }

    void StartOver(const void* human)
    {
        const auto it = g_hands.find(human);
        if (it != g_hands.end())
            it->second.known = false;
    }

    void OnDropped(const void* human, uint8_t weapon)
    {
        Hands& hands = g_hands[human];
        hands.carried.reset(weapon);
        if (hands.weapon == weapon)
            hands.weapon = 0;
        hands.switchStartedAt = GetTickCount();
    }

    void StartReload(MafiaSDK::C_Human* human)
    {
        // An empty magazine, rounds to spare and the last shot over make the game agree to reload
        Field<int32_t>(human, game::kHumanAmmoInHand) = 0;
        Field<int32_t>(human, game::kHumanReserveInHand) = 200;
        Field<uintptr_t>(human, game::kHumanFireSteps) = game::kFireStepsReady;
        Field<int32_t>(human, game::kHumanFireStep) = 0;
        human->Do_Reload();
        g_hands[human].reloading = true;
        LOG_IF(Puppets, "%s reloads", gunfire::NameOf(human).text);
    }

    bool Reloads(const void* human)
    {
        return Field<uint8_t>(human, game::kHumanReloading) || Field<uint8_t>(human, game::kHumanLoadingShells);
    }

    // However its owner's ended: played out, rolled away or cut by the crouch+jump trick. The animation is the hands'
    // own over the walk, and ends the way the engine ends it for a shot.
    void EndReload(MafiaSDK::C_Human* human)
    {
        Field<uint8_t>(human, game::kHumanReloading) = 0;
        Field<uint8_t>(human, game::kHumanLoadingShells) = 0;
        Field<uintptr_t>(human, game::kHumanFireSteps) = game::kFireStepsReady;
        Field<int32_t>(human, game::kHumanFireStep) = 0;
        reinterpret_cast<void(__fastcall*)(void*, void*, float)>(game::kAnimEndExtended)(
            &Field<uint8_t>(human, game::kHumanAnimMachine), nullptr, 4.0f);
        Field<int32_t>(human, game::kHumanAmmoInHand) = kLoadedRounds;
        g_hands[human].reloading = false;
    }

    bool IsReloading(const void* human)
    {
        const auto it = g_hands.find(human);
        return it != g_hands.end() && it->second.reloading;
    }

    void Strike(MafiaSDK::C_Human* human)
    {
        DoShoot(human, TRUE);
        Hands& hands = g_hands[human];
        hands.striking = true;
        hands.strikeReleaseAt = GetTickCount() + kStrikeHoldMs;
    }

    void Aim(MafiaSDK::C_Human* human, bool aims)
    {
        if (aims)
            Field<uint8_t>(human, game::kHumanAiming) = 1;
        else
            reinterpret_cast<void(__thiscall*)(void*, bool)>(game::kHumanDoAimed)(human, false);
    }

    void SetPose(MafiaSDK::C_Human* human, bool aimed, const S_vector& pose)
    {
        if (!g_setPoseAimed || !g_setPoseNormal)
            return;
        g_settingPose = true;
        Turn(aimed ? g_setPoseAimed : g_setPoseNormal, human, nullptr, pose);
        g_settingPose = false;
    }

    const S_vector& LocalPose() { return g_localPose; }

    void Forget(const void* human) { g_hands.erase(human); }

    const Module kModule = {"arms", Init, Tick, OnMissionLoaded, nullptr};
}
