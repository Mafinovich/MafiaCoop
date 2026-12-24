#pragma once

#include <cstdint>
#include <vector>

#include "../game/engine.h"
#include "../module.h"
#include "../net/protocol.h"

// The damage of a car as a whole, the way the engine keeps it in a saved game (kVehicleSave): every dent, broken
// glass, lost doors and wheels. For a game that was not there when it happened: it makes a whole car, asks the game whose
// copy the car is, and puts the damage of the answer on. The wrecks of exploded cars are in no stream (they are cars of the
// engine's own making): a game that has just loaded the mission gets them with the weapons on the ground (LeftoversAskMsg).
namespace coop::vehicles
{
    struct DamageSummary
    {
        int movedVertices = 0;
        int partsGone = 0;
        int wheelsGone = 0;
        int flatTyres = 0;
        float health = 0.0f;
        int lightsBroken = 0;
        size_t bytes = 0;

        bool Any() const { return movedVertices || partsGone || wheelsGone || flatTyres || lightsBroken; }
    };

    std::vector<uint8_t> SaveCar(MafiaSDK::C_Car* car);
    DamageSummary Summarize(const std::vector<uint8_t>& saved);

    extern const Module kSnapshotModule;

    void AskForDamage(const net::CarRef& ref);

    // `car` has just exploded: its wreck is among the temporary actors from this index on
    void RememberWreck(MafiaSDK::C_Car* car, size_t firstNewActor);
}
