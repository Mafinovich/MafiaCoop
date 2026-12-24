#pragma once

#include <cstdint>

#include "../game/engine.h"
#include "../module.h"
#include "../net/protocol.h"

// Cars driven by other players. The driver's game simulates its car and streams CarState; here
// the same car is found by name (scene cars exist in both games) or spawned from its model,
// the driver's puppet is seated behind the wheel, and the car follows the stream. Getting in and out
// (C_Human::Use_Actor) and pulling someone out of a car (Do_ThrowCocotFromCar) are replayed on puppets.
namespace coop::vehicles
{
    extern const Module kModule;

    // For other modules: how to name a car (C_Car*) on the wire, and which car a reference means here
    void DescribeCarRef(void* car, net::CarRef& ref);
    void* FindCar(const net::CarRef& ref);

    // Forget where the puppet sat before it is deleted
    void OnPuppetRemoved(uint8_t id);

    // A replica stands for no car any more: puppets get out of it, and it is deleted once our player is out
    void LeaveBehind(MafiaSDK::C_Car* car);

    // A car another player made (commands.cpp) stands there with nobody at the wheel: a replica of it, made if need be
    void PlaceMadeCar(const net::CarRef& ref, const net::CarMotion& motion);
    void DropMadeCar(const net::CarRef& ref);

    // Is this remote player's puppet sitting in a car we drive for them? Then the car moves it
    bool IsSeated(uint8_t id);

    // Which car and seat the local player is in (seat -1 when on foot)
    void CaptureLocalSeat(net::PlayerStateMsg& state);
}
