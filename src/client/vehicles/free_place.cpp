#include "free_place.h"

#include "../net/session.h"
#include "../players/remote_players.h"

namespace coop::vehicles
{
    namespace
    {
        constexpr float kOccupied = 3.0f;  // m
    }

    S_vector Along(const S_vector& from, const S_vector& direction, float distance)
    {
        return {from.x + direction.x * distance, from.y + direction.y * distance, from.z + direction.z * distance};
    }

    bool WallBetween(const S_vector& from, const S_vector& direction, float distance)
    {
        const S_vector line = {direction.x * distance, direction.y * distance, direction.z * distance};
        S_vector position, normal;
        return reinterpret_cast<int(__fastcall*)(void*, void*, const S_vector*, const S_vector*, S_vector*, S_vector*, uint32_t)>(
            game::kTestLineHStatic)(reinterpret_cast<void*>(game::kCollisions), nullptr, &from, &line, &position, &normal, 0) != 0;
    }

    bool Ground(const S_vector& at, float& height)
    {
        const S_vector from = {at.x, at.y + 1.0f, at.z}, line = {0.0f, -3.0f, 0.0f};
        S_vector position, normal;
        const bool found = reinterpret_cast<int(__fastcall*)(void*, void*, const S_vector*, const S_vector*, S_vector*, S_vector*,
            uint32_t, uint32_t)>(game::kTestLineV)(reinterpret_cast<void*>(game::kCollisions), nullptr, &from, &line, &position,
            &normal, game::kTestLineGround, game::kTestLineGround2) != 0;
        height = position.y;
        return found;
    }

    bool Occupied(const S_vector& place, const MafiaSDK::C_Car* ours)
    {
        for (uint8_t id = 0; id < net::kMaxPlayers; ++id)
        {
            S_vector at;
            if (id != net::LocalId() && players::RemotePosition(id, at) && game::Distance(at, place) < kOccupied)
                return true;
        }
        for (const uintptr_t actor : game::ActorsOfType(game::kActorCar))
        {
            auto* car = reinterpret_cast<MafiaSDK::C_Car*>(actor);
            if (car != ours && game::Distance(car->GetInterface()->vehicle_interface.position, place) < kOccupied)
                return true;
        }
        return false;
    }
}
