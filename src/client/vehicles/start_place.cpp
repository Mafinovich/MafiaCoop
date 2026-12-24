#include "start_place.h"

#include <cmath>

#include "../game/engine.h"
#include "../log.h"
#include "../net/session.h"
#include "car_motion.h"
#include "free_place.h"

namespace coop::start_place
{
    namespace
    {
        using vehicles::Along;
        using vehicles::Ground;
        using vehicles::Occupied;
        using vehicles::WallBetween;

        constexpr DWORD kLookAroundMs = 300;     // the others' states come ~20 times a second
        constexpr float kLane = 3.4f;            // m between the middles of two cars side by side
        constexpr float kLength = 2.8f;          // m, half a car and a little
        constexpr float kMostSlope = 0.6f;       // m up or down
        constexpr float kStillThere = 2.0f;      // m driven off: no longer our start place
        constexpr int kLanes[] = {1, -1, 2, -2, 3, -3};
        constexpr int kLaneCount = sizeof(kLanes) / sizeof(kLanes[0]);

        bool g_pending = false;
        DWORD g_since = 0;
        bool g_hasStart = false;
        bool g_beside = false;  // moved already in this mission: a new connection is no reason to move again
        S_vector g_start;

        void Settle(MafiaSDK::C_Car* car)
        {
            net::CarMotion motion;
            vehicles::CaptureMotion(car, motion);
            const S_vector start = game::ToVector(motion.position), forward = game::ToVector(motion.forward);
            const S_vector right = game::Normalized({forward.z, 0.0f, -forward.x});
            if ((g_beside || net::GetMode() == net::Mode::Host) && !Occupied(start, car))
                return;
            float ground = 0.0f;
            if (!Ground(start, ground))
                return;
            for (int i = 0; i < kLaneCount; ++i)
            {
                // A client's first choice is a lane of their own, for those who load at the same time
                const int lane = kLanes[(i + (net::LocalId() ? net::LocalId() - 1 : 0)) % kLaneCount];
                S_vector place = Along(start, right, lane * kLane);
                float height = 0.0f;
                if (!Ground(place, height) || std::fabs(height - ground) > kMostSlope || Occupied(place, car))
                    continue;
                place.y += height - ground;
                const S_vector middle = {start.x, start.y + 0.4f, start.z}, there = {place.x, place.y + 0.4f, place.z};
                const S_vector side = lane > 0 ? right : S_vector{-right.x, -right.y, -right.z};
                const S_vector back = {-forward.x, -forward.y, -forward.z};
                if (WallBetween(middle, side, std::fabs(lane * kLane) + kLane / 2) || WallBetween(there, forward, kLength)
                    || WallBetween(there, back, kLength))
                    continue;
                motion.position = game::ToNet(place);
                vehicles::Teleport(car, motion);
                g_start = place;
                g_beside = true;
                LOG("our car starts beside the others', lane %d: (%.1f, %.1f, %.1f)", lane, place.x, place.y, place.z);
                return;
            }
            LOG("no free place beside our car at (%.1f, %.1f, %.1f)", start.x, start.y, start.z);
        }

        void LookAround()
        {
            g_pending = true;
            g_since = GetTickCount();
        }

        bool Init()
        {
            net::OnPlayerJoined([](uint8_t id, const char*) {
                if (net::GetMode() == net::Mode::Client && id == net::kHostId)
                    LookAround();
            });
            return true;
        }

        void Tick(float)
        {
            MafiaSDK::C_Player* player = game::LocalPlayer();
            if (!player)
                return;
            MafiaSDK::C_Car* car = game::CarOf(player);
            const S_vector at = car ? car->GetInterface()->vehicle_interface.position : S_vector{};
            if (!g_hasStart)
            {
                g_hasStart = true;
                g_start = at;
            }
            if (!g_pending || !net::IsActive() || GetTickCount() - g_since < kLookAroundMs)
                return;
            g_pending = false;
            if (car && car->GetOwner(game::kDriverSeat) == reinterpret_cast<unsigned long>(player) && game::Distance(at, g_start) < kStillThere)
                Settle(car);
        }

        void OnMissionLoaded()
        {
            g_hasStart = g_beside = false;
            LookAround();
        }
    }

    bool Settled() { return !g_pending; }

    const Module kModule = {"start place", Init, Tick, OnMissionLoaded, nullptr};
}
