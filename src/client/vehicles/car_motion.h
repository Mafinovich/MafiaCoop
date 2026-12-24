#pragma once

#include "../game/engine.h"
#include "../net/protocol.h"

// A car's motion on the wire, for every car one game simulates and the others follow (player cars,
// traffic cars)
namespace coop::vehicles
{
    void CaptureMotion(MafiaSDK::C_Car* car, net::CarMotion& motion);

    enum class Follow
    {
        // The engine updates the car every frame (someone sits in it): the pose goes to the physics, which
        // moves the model. Writing the model as well jerks the camera of whoever rides in it.
        Physics,
        // Nobody in it: the engine leaves such cars alone (far away, at rest) and their model would stay
        // behind, so the model is written directly; a car standing in place is left to settle
        Frame,
    };

    // Follows the stream: the last pose moved on by its velocity for `age` seconds (capped), eased in,
    // snapped when too far off; the rest (wheels, engine, pedals, horn) is taken as it is
    void ApplyMotion(MafiaSDK::C_Car* car, const net::CarMotion& motion, float age, float dt, Follow follow);

    // Puts a car exactly where the stream says it is, moving as it says
    void Teleport(MafiaSDK::C_Car* car, const net::CarMotion& motion);

    // Puts a car where the stream says it stands, at rest (a parked car)
    void PlaceAtRest(MafiaSDK::C_Car* car, const net::CarMotion& motion);

    // A car of ours standing for another game's car: made from the model file, no driver, ticked as a
    // temporary actor. Null when the model does not load.
    MafiaSDK::C_Car* CreateCar(const char* model, const char* name, const S_vector& position);
    void DeleteCar(MafiaSDK::C_Car* car);
}
