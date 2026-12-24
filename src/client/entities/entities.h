#pragma once

#include <cstdint>
#include <functional>
#include <vector>

#include "../game/engine.h"
#include "../module.h"
#include "../net/protocol.h"

// Network entities (docs/TRAFFIC_SPEC.md section 9): objects the host's game simulates and every client
// shows as a replica. The host numbers them, decides per client which ones are relevant (by distance to
// that client's player) and tells it when one appears or goes; what an entity is and how its state is sent
// and shown is up to the module owning its kind.
namespace coop::entities
{
    extern const Module kModule;

    using EntityId = uint16_t;

    struct NativeObject
    {
        uintptr_t object;  // the game object; one per live entity, a new life may reuse the address
        S_vector position;
    };

    struct KindHandlers
    {
        // Host: every live object of this kind right now
        void (*enumerate)(std::vector<NativeObject>& out);
        // Host: the spawn baseline (model, motion); false while it cannot be described yet
        bool (*describe)(uintptr_t object, net::EntitySpawnMsg& spawn);
        // Host: send its current state to one player
        void (*sendState)(uintptr_t object, EntityId id, uint8_t to);
        // Client: make the replica; returns a handle the kind owns, null when it failed
        void* (*spawnReplica)(EntityId id, const net::EntitySpawnMsg& spawn);
        // Client: remove it; with actorsAlive false a mission load already deleted its game objects
        void (*destroyReplica)(void* replica, bool actorsAlive);
        // Client: the game object standing for it (traffic car: its C_car); optional
        uintptr_t (*replicaObject)(void* replica) = nullptr;
    };

    // Before the network starts (a module's init)
    void RegisterKind(net::EntityKind kind, const KindHandlers& handlers);

    // Client: the replica handle of an entity, or null
    void* FindReplica(net::EntityKind kind, EntityId id);

    // The game object an entity is in this game (host: the native object; client: its replica's), or 0;
    // and the other way round, for naming objects on the wire (CarRef)
    uintptr_t ObjectOf(net::EntityKind kind, EntityId id);
    void ForEachObject(net::EntityKind kind, const std::function<void(EntityId, uintptr_t)>& visit);
    bool IdOf(net::EntityKind kind, uintptr_t object, EntityId& id);

    // Host: the entity is another game object from now on (the engine replaced it), same id for everyone
    void Rebind(net::EntityKind kind, uintptr_t from, uintptr_t to);
    // Host: the object became another entity (of another kind) that takes its replica over, e.g. a pedestrian
    // the engine made an AI human of: it is forgotten now, and only clients too far to get the new entity at
    // once are told it is gone (the others' replica waits for the new entity's spawn, which names it)
    void Handover(net::EntityKind kind, uintptr_t object);
    // Client: the replica leaves the entity layer without being destroyed (the caller owns the handle now)
    void* ReleaseReplica(net::EntityKind kind, EntityId id);
    void ForEachReplica(net::EntityKind kind, const std::function<void(EntityId, void*)>& visit);
}
