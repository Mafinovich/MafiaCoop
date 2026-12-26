#include "respawn.h"

#include <Windows.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <iterator>
#include <string>
#include <vector>

#include "combat.h"
#include "game/engine.h"
#include "language.h"
#include "log.h"
#include "menus.h"
#include "net/session.h"
#include "notices.h"
#include "police.h"
#include "vehicles/free_place.h"
#include "vehicles/railways.h"

namespace coop::respawn
{
    namespace
    {
        using game::Field;
        using language::Pick;

        constexpr DWORD kDeadMs = 5000;        // from the death to the dark screen: the original's scene is 7 s long
        constexpr DWORD kFadeMs = 800;
        constexpr DWORD kDarkMs = 500;         // the body is put there, the camera and the city follow
        constexpr DWORD kSceneMostMs = 12000;  // an arrest's scene goes on for longer, the original leaves it then too

        // --- the places we have been at: free, and known to be on the ground ---

        struct Place
        {
            S_vector position = {}, forward = {};
            bool inCar = false;  // the middle of a road
        };
        constexpr DWORD kNoteInterval = 500;
        constexpr float kNoteDistance = 5.0f;  // m, between two of them
        constexpr size_t kMostPlaces = 120;
        constexpr float kWantedDistance = 60.0f;  // m from where we died: out of that fight, and not across the city
        // Those who die in one car would all come back to one place, and none of them sees the others there yet: by the player's
        // number the distance is another, and the side of the road
        constexpr float kApart = 8.0f;
        constexpr float kNearest = 20.0f;         // m, or we look for a way from there first
        constexpr float kStep = 1.0f;             // the ground there is no higher or lower than this
        std::vector<Place> g_places;              // the newest last

        MafiaSDK::C_Human* Us() { return reinterpret_cast<MafiaSDK::C_Human*>(game::LocalPlayer()); }

        int OurNumber() { return net::LocalId() < net::kMaxPlayers ? net::LocalId() : 0; }  // none without a host

        S_vector OurPosition()
        {
            if (MafiaSDK::C_Car* car = game::CarOf(Us()))
                return car->GetInterface()->vehicle_interface.position;
            return Us()->GetInterface()->entity.position;
        }

        void NotePlace()
        {
            static DWORD next = 0;
            const DWORD now = GetTickCount();
            if (now < next)
                return;
            next = now + kNoteInterval;
            Place place;
            place.inCar = game::CarOf(Us()) != nullptr;
            const int action = Field<int32_t>(Us(), game::kHumanActionState);
            if (game::RailwayOf(Us()) || Field<void*>(Us(), game::kHumanUsingCar)
                || (!place.inCar && action != game::kHumanStands && action != game::kHumanWalks))
                return;
            place.position = OurPosition();
            if (!g_places.empty() && game::Distance(g_places.back().position, place.position) < kNoteDistance)
                return;
            float ground = 0.0f;
            if (!vehicles::Ground(place.position, ground) || std::fabs(ground - place.position.y) > kStep * 1.5f)
                return;
            const MafiaSDK::I3D_Frame* frame = Us()->GetInterface()->entity.frame;
            const S_vector forward = place.inCar && frame ? Field<S_vector>(frame, game::kFrameDirection) : Us()->GetInterface()->entity.rotation;
            place.forward = game::Normalized(S_vector{forward.x, 0.0f, forward.z});
            place.position.y = ground;
            g_places.push_back(place);
            if (g_places.size() > kMostPlaces)
                g_places.erase(g_places.begin());
        }

        bool TrafficAt(const S_vector& place)
        {
            constexpr float kAround = 5.0f;
            const auto* begin = *reinterpret_cast<uintptr_t* const*>(game::kTrafficCars);
            const auto* const end = *reinterpret_cast<uintptr_t* const*>(game::kTrafficCars + 4);
            for (; begin && begin < end; ++begin)
            {
                const auto* slot = reinterpret_cast<const void*>(*begin);
                auto* car = slot && Field<uint8_t>(slot, game::kTrafficSlotActive) ? Field<MafiaSDK::C_Car*>(slot, game::kTrafficSlotCar) : nullptr;
                if (car && game::Distance(car->GetInterface()->vehicle_interface.position, place) < kAround)
                    return true;
            }
            return false;
        }

        // Somebody can stand `aside` metres to the right of the place
        bool StandsFree(const Place& from, float aside, S_vector& position)
        {
            const S_vector right = {from.forward.z, 0.0f, -from.forward.x};
            position = vehicles::Along(from.position, right, aside);
            float ground = 0.0f;
            if (!vehicles::Ground(position, ground) || std::fabs(ground - from.position.y) > kStep)
                return false;
            position.y = ground;
            const S_vector chest = {from.position.x, from.position.y + 1.0f, from.position.z};
            if (aside != 0.0f && vehicles::WallBetween(chest, right, aside + (aside > 0.0f ? 0.7f : -0.7f)))
                return false;
            return !vehicles::Occupied(position, nullptr) && !TrafficAt(position);
        }

        // For one who has not gone anywhere yet: the farthest place in a straight walk from there, 40 m at most
        bool WalkAway(const S_vector& from, Place& found)
        {
            constexpr int kWays = 16;
            const int steps = 8 - OurNumber();  // there may be one way only, for all who died together
            constexpr float kPace = 5.0f;
            float best = kNearest - 0.1f;
            for (int way = 0; way < kWays; ++way)
            {
                const float angle = 6.2831853f * (way + OurNumber() * kWays / net::kMaxPlayers) / kWays;  // each their own way first
                Place place;
                place.position = from;
                place.forward = {std::sin(angle), 0.0f, std::cos(angle)};
                for (int step = 1; step <= steps; ++step)
                {
                    const S_vector chest = {place.position.x, place.position.y + 1.0f, place.position.z};
                    const S_vector next = vehicles::Along(place.position, place.forward, kPace);
                    float ground = 0.0f;
                    if (vehicles::WallBetween(chest, place.forward, kPace + 0.7f) || !vehicles::Ground(next, ground)
                        || std::fabs(ground - place.position.y) > kStep)
                        break;
                    place.position = {next.x, ground, next.z};
                    if (step * kPace > best && !vehicles::Occupied(place.position, nullptr) && !TrafficAt(place.position))
                    {
                        best = step * kPace;
                        found = place;
                    }
                }
            }
            return best >= kNearest;
        }

        bool FindPlace(const S_vector& from, float nearest, Place& found)
        {
            std::vector<Place> places;
            std::copy_if(g_places.begin(), g_places.end(), std::back_inserter(places),
                [&](const Place& place) { return game::Distance(place.position, from) >= nearest; });
            const float wanted = kWantedDistance + kApart * OurNumber();
            const auto rank = [&](const Place& place) { return std::fabs(game::Distance(place.position, from) - wanted); };
            std::sort(places.begin(), places.end(), [&](const Place& a, const Place& b) { return rank(a) < rank(b); });
            // Beside the road we drove on first
            constexpr float kHere[] = {0.0f, 2.0f, -2.0f, 4.0f}, kRoadside[] = {5.0f, -5.0f, 7.0f, -7.0f};
            static_assert(sizeof(kHere) == sizeof(kRoadside) && sizeof(kHere) / sizeof(kHere[0]) == net::kMaxPlayers);
            for (const bool onRoad : {false, true})
                for (const Place& place : places)
                    for (int i = 0; i < net::kMaxPlayers; ++i)
                    {
                        found = place;
                        if (StandsFree(place, (place.inCar && !onRoad ? kRoadside : kHere)[(i + OurNumber()) % net::kMaxPlayers], found.position))
                            return true;
                    }
            return false;
        }

        // --- what we are while alive ---

        std::string g_model;                                  // a car's explosion leaves the player in a burnt one
        float g_most[game::kHumanHealthValues] = {};          // the most of every value is the whole of it

        void NoteOurselves()
        {
            if (const char* model = game::FrameModel(Us()->GetInterface()->entity.frame))
                g_model = game::WithoutDirectory(model);
            for (int i = 0; i < game::kHumanHealthValues; ++i)
                g_most[i] = std::max(g_most[i], Field<float>(Us(), game::kHumanHealth + i * sizeof(float)));
            g_most[0] = std::max(g_most[0], Field<float>(Us(), game::kHumanHealthMax));
            NotePlace();
        }

        // --- the way back ---

        enum class Stage
        {
            Alive,
            Dead,      // the death is seen to its end
            Arrested,  // the scene is
            Dark,      // the screen gets dark, then we are put elsewhere
            Back,      // it is dark still
        };
        Stage g_stage = Stage::Alive;
        DWORD g_until = 0;       // of the stage
        bool g_jailed = false;   // what brought us here
        bool g_sceneKnown = false;
        S_vector g_lostAt = {};
        uint8_t g_count = 0;
        DWORD g_lightCheck = 0;  // the screen must be light by then

        bool OurRide()
        {
            const char* mission = MafiaSDK::GetCurrentMissionName();
            return net::GetMode() != net::Mode::Off && net::GetGameMode() == net::GameMode::Walk && mission && _strnicmp(mission, "free", 4) == 0;
        }

        bool IsDead()
        {
            return Field<float>(Us(), game::kHumanHealth) <= 0.0f || !Field<uint8_t>(Us(), game::kActorAlive)
                || Field<uint8_t>(Us(), game::kActorDead);
        }

        void Fade(bool dark)
        {
            reinterpret_cast<void(__thiscall*)(void*, bool, int, uint32_t)>(game::kHudFadeInOut)(reinterpret_cast<void*>(game::kHud), dark,
                kFadeMs, 0);
        }

        void Enter(Stage stage, DWORD ms)
        {
            g_stage = stage;
            g_until = GetTickCount() + ms;
        }

        bool Over() { return static_cast<LONG>(GetTickCount() - g_until) >= 0; }

        void GetOut()
        {
            if (auto* car = game::CarOf(Us()))
            {
                Us()->Intern_FromCar();
                Field<uint8_t>(car, game::kCarTrafficDriverDead) = 0;  // or it brakes for good, whoever drives it next
            }
            railways::LetGo(Us());
        }

        // The reverse of C_human::Death and of what led to it. The change of the model, as the missions' scripts do it, makes the
        // rest anew: poses, hands, collisions, shadow, the animation of one who stands; and everybody forgets the player.
        void Revive()
        {
            MafiaSDK::C_Human* const us = Us();
            Field<uint8_t>(us, game::kActorAlive) = 1;
            Field<uint8_t>(us, game::kActorDead) = 0;
            GetOut();
            for (int i = 0; i < game::kHumanHealthValues; ++i)
                Field<float>(us, game::kHumanHealth + i * sizeof(float)) = g_most[i];
            Field<uint8_t>(us, game::kHumanDrowned) = 0;
            Field<int32_t>(us, game::kHumanActionState) = game::kHumanStands;
            Field<int32_t>(us, game::kHumanVehicleAction) = 0;
            Field<void*>(us, game::kHumanUsingCar) = nullptr;
            for (int i = 0; i < game::kHumanMotionValues; ++i)
                Field<float>(us, game::kHumanFall + i * sizeof(float)) = 0.0f;
            Field<int32_t>(us, game::kHumanDeadTime) = game::kHumanDeadTimeWhole;
            Field<uint8_t>(us, game::kHumanKilledByShot) = 0;
            Field<int32_t>(us, game::kHumanAgony) = -1;
            Field<int32_t>(us, game::kHumanAgony + 4) = 0;
            Field<uint8_t>(us, game::kHumanTrackTest) = 0;
            Field<int32_t>(us, game::kHumanBleeding) = Field<int32_t>(us, game::kHumanBleeding + 4) = 0;
            Field<uint8_t>(us, game::kHumanBodySettled) = 0;
            Field<void*>(us, game::kHumanKiller) = nullptr;
            // The weapon in hand is left behind: on foot it fell there, out of a car it would be in the hand still, and the police
            // arrest for that
            if (const uint16_t held = Field<uint16_t>(us, game::kHumanItemInHand))
                us->G_Inventory_RemoveWeapon(static_cast<short>(held));
            if (g_jailed)
                reinterpret_cast<void(__fastcall*)(void*)>(game::kInventoryClear)(&Field<uint8_t>(us, game::kInventory));
            if (!g_model.empty())
                reinterpret_cast<void(__thiscall*)(void*, const char*, bool)>(game::kHumanChangeModel)(us, g_model.c_str(), false);
            const auto lock = reinterpret_cast<void(__thiscall*)(void*, int)>(game::kPlayerLockControls);
            lock(us, 1);  // locking ends whatever he was at
            lock(us, 0);
        }

        void LogCamera(const char* when)
        {
            const void* camera = &Field<uint8_t>(game::Game(), game::kGameCamera);
            auto* frame = Field<MafiaSDK::I3D_Frame*>(camera, game::kCameraFrame);
            if (!frame)
                return;
            const int pushed = (Field<int32_t>(camera, game::kCameraPushed + 4) - Field<int32_t>(camera, game::kCameraPushed)) / game::kCameraPushedSize;
            LOG_IF(Police, "respawn: the camera %s: mode %d, field of view %.3f, far %.0f, %d put aside, %.2f m from us", when,
                Field<int32_t>(camera, game::kCameraMode), Field<float>(frame, game::kFrameFov), Field<float>(frame, game::kCameraFar), pushed,
                game::Distance(frame->GetInterface()->position, OurPosition()));
        }

        void ComeBack()
        {
            Place place;
            if (!FindPlace(g_lostAt, kNearest, place) && !(!g_places.empty() && WalkAway(g_places.back().position, place))
                && !FindPlace(g_lostAt, 0.0f, place))
            {
                place.position = g_lostAt;
                place.forward = game::Normalized(S_vector{Us()->GetInterface()->entity.rotation.x, 0.0f, Us()->GetInterface()->entity.rotation.z});
                LOG("respawn: no free place among %u, the same one again", static_cast<unsigned>(g_places.size()));
            }
            LogCamera("in the dark");
            Revive();
            auto& entity = Us()->GetInterface()->entity;
            entity.position = place.position;
            entity.rotation = place.forward;
            // An arrest's scene has put the camera aside and nobody takes it back: its narrow view would stay, as if we stood closer
            void* const camera = &Field<uint8_t>(game::Game(), game::kGameCamera);
            reinterpret_cast<void(__fastcall*)(void*)>(game::kCameraPopAll)(camera);
            reinterpret_cast<void(__thiscall*)(void*, void*)>(game::kCameraLink)(camera, nullptr);
            LogCamera("linked again");
            police::StartAfresh();
            combat::ShowLocalHealth();
            ++g_count;
            LOG("respawn %u: %s, (%.1f, %.1f, %.1f), %.0f m from there, health %.0f, %s", g_count, g_jailed ? "let go" : "alive again",
                place.position.x, place.position.y, place.position.z, game::Distance(place.position, g_lostAt), g_most[0], g_model.c_str());
        }

        // The failure menu must not come (kGameFailed is looked at before the actors move, we run after them)
        void HoldTheMenu()
        {
            Field<int32_t>(game::Game(), game::kGameDeathTime) = game::kGameDeathTimeWhole;
            Field<uint8_t>(game::Game(), game::kGameFailed) = 0;
        }

        // The car we sit in went under, or we stepped where one dies: the mission is lost while we live
        void DieOfTheFall()
        {
            const S_vector at = OurPosition(), down = {0.0f, -1.0f, 0.0f}, up = {0.0f, 1.0f, 0.0f};
            LOG("respawn: the game says we are lost");
            combat::ApplyHit(Us(), game::kHumanHitShot, down, at, up, 10000.0f, nullptr, 0);
            Field<float>(Us(), game::kHumanHealth) = 0.0f;
            combat::ShowLocalHealth();
        }

        // The pause menu puts the HUD's flags back as it found them, the dark screen too if it was opened over one
        void KeepLight()
        {
            if (!g_lightCheck || menus::OverLiveWorld() || GetTickCount() < g_lightCheck)
                return;
            g_lightCheck = 0;
            Field<uint32_t>(reinterpret_cast<void*>(game::kHud), game::kHudShown) &= ~game::kHudFade;
        }

        void Tick(float)
        {
            if (!game::LocalPlayer() || !game::Game())
                return;
            KeepLight();
            if (!OurRide())
            {
                if (g_stage == Stage::Dark || g_stage == Stage::Back)
                    Fade(false);
                g_stage = Stage::Alive;
                return;
            }
            const bool failed = Field<uint8_t>(game::Game(), game::kGameFailed) != 0;
            HoldTheMenu();
            if (failed && !IsDead())
                DieOfTheFall();

            if ((g_stage == Stage::Alive || g_stage == Stage::Arrested) && IsDead())
            {
                g_jailed = false;
                g_lostAt = OurPosition();
                LOG("respawn: we are dead at (%.1f, %.1f, %.1f)%s", g_lostAt.x, g_lostAt.y, g_lostAt.z, game::CarOf(Us()) ? ", in a car" : "");
                Enter(Stage::Dead, kDeadMs - kFadeMs);
                notices::Show(Pick("Через несколько секунд вы вернётесь в город", "In a few seconds you will be back in the city"));
            }
            switch (g_stage)
            {
            case Stage::Alive:
                NoteOurselves();
                break;
            case Stage::Arrested:
                if (Over() || (!g_sceneKnown && !police::SceneIsOn()))
                {
                    g_lostAt = OurPosition();
                    Fade(true);
                    Enter(Stage::Dark, kFadeMs + 100);
                }
                break;
            case Stage::Dead:
                if (!Over())
                    break;
                Fade(true);
                Enter(Stage::Dark, kFadeMs + 100);
                break;
            case Stage::Dark:
                if (!Over())
                    break;
                ComeBack();
                Enter(Stage::Back, kDarkMs);
                break;
            case Stage::Back:
                if (!Over())
                    break;
                Fade(false);
                LogCamera("in the light");
                g_lightCheck = GetTickCount() + kFadeMs + 500;
                g_stage = Stage::Alive;
                if (g_jailed)
                    notices::Show(Pick("Вас отпустили, оружие осталось в участке", "You are let go, your weapons stay at the station"));
                g_jailed = false;
                break;
            }
        }

        // A corpse is taken out of the game's lists for good half a second after it has fallen. Ours will be needed.
        using SetStateFn = void(__fastcall*)(void*, void*, int);
        SetStateFn g_setState = nullptr;
        void __fastcall SetStateHook(void* actor, void* edx, int state)
        {
            if (state == game::kActorStateGone && actor && actor == game::LocalPlayer() && OurRide())
                return;
            g_setState(actor, edx, state);
        }

        // The free ride's own script ends it when our health is 0. It waits for the next time instead, from its beginning.
        using ProcessFn = void(__fastcall*)(void*, void*, uint32_t);
        ProcessFn g_process = nullptr;
        void __fastcall ProcessHook(void* program, void* edx, uint32_t ms)
        {
            const auto* const begin = Field<const game::ScriptCommand*>(program, game::kScriptCommands);
            const auto* const end = Field<const game::ScriptCommand*>(program, game::kScriptCommands + 4);
            uint32_t& current = Field<uint32_t>(program, game::kScriptCurrent);
            if (begin && current < static_cast<uint32_t>(end - begin) && begin[current].command == game::kScriptEndOfMission
                && begin[current].params && begin[current].params[0] == 0 && OurRide())
            {
                current = 0;
                Field<uint32_t>(program, game::kScriptCommandTime) = 0;
                return;
            }
            g_process(program, edx, ms);
        }

        void OnMissionLoaded()
        {
            g_stage = Stage::Alive;
            g_places.clear();
            g_model.clear();
            std::fill(std::begin(g_most), std::end(g_most), 0.0f);
            g_lightCheck = 0;
            g_jailed = false;
        }

        bool Init()
        {
            return game::Hook(game::kActorSetState, &SetStateHook, &g_setState) && game::Hook(game::kScriptProcess, &ProcessHook, &g_process);
        }
    }

    uint8_t Count() { return g_count; }

    bool OnArrest(int sceneMs)
    {
        if (!game::LocalPlayer() || !OurRide())
            return false;
        if (g_stage != Stage::Alive)
            return true;
        g_jailed = true;
        g_sceneKnown = sceneMs > 0;
        Enter(Stage::Arrested, g_sceneKnown ? std::min<DWORD>(sceneMs, kSceneMostMs) : kSceneMostMs);
        LOG("respawn: under arrest, %d ms", sceneMs);
        LogCamera("in the scene");
        return true;
    }

    const Module kModule = {"respawn", Init, Tick, OnMissionLoaded, nullptr};
}
