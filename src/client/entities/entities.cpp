#include "entities.h"

#include <cmath>
#include <cstring>
#include <map>
#include <unordered_map>

#include "../log.h"
#include "../net/session.h"
#include "../players/remote_players.h"

namespace coop::entities
{
    namespace
    {
        constexpr float kSpawnDistance = 150.0f;    // relevant to a client within this (2D) distance of its player
        constexpr float kDespawnDistance = 180.0f;  // and no longer beyond this one
        constexpr float kNearDistance = 60.0f;
        constexpr DWORD kNearInterval = 50;         // ms between states, near the client (~20 Hz)
        constexpr DWORD kFarInterval = 200;         // ~5 Hz
        constexpr int kKindCount = 4;               // EntityKind values are 1..kKindCount-1

        struct Kind
        {
            bool registered = false;
            KindHandlers handlers{};
        };
        Kind g_kinds[kKindCount];

        Kind* KindOf(net::EntityKind kind)
        {
            const auto index = static_cast<size_t>(kind);
            return index < kKindCount && g_kinds[index].registered ? &g_kinds[index] : nullptr;
        }

        // --- host ---

        struct Tracked
        {
            EntityId id = 0;
            S_vector position{};
            bool seen = false;
            bool known[net::kMaxPlayers] = {};  // the client has its replica
            DWORD lastSent[net::kMaxPlayers] = {};
        };

        // Per kind: game object -> entity. A retired object that comes back later is a new entity.
        std::unordered_map<uintptr_t, Tracked> g_tracked[kKindCount];
        EntityId g_nextId = 1;
        std::vector<NativeObject> g_scratch;

        using game::Distance2D;

        EntityId NewId()
        {
            const EntityId id = g_nextId++;
            if (g_nextId == 0)
                g_nextId = 1;
            return id;
        }

        void SendDespawn(net::EntityKind kind, EntityId id, uint8_t to)
        {
            net::EntityDespawnMsg despawn;
            despawn.to = to;
            despawn.kind = kind;
            despawn.entity = id;
            net::Send(despawn);
        }

        bool SendSpawn(net::EntityKind kind, const Kind& handlers, uintptr_t object, EntityId id, uint8_t to)
        {
            net::EntitySpawnMsg spawn;
            if (!handlers.handlers.describe(object, spawn))
                return false;
            spawn.to = to;
            spawn.kind = kind;
            spawn.entity = id;
            if (const char* mission = MafiaSDK::GetCurrentMissionName())
                strncpy(spawn.mission, mission, net::kMissionLength - 1);
            net::Send(spawn);
            return true;
        }

        void TrackKind(net::EntityKind kind, Kind& handlers)
        {
            auto& tracked = g_tracked[static_cast<size_t>(kind)];
            for (auto& [object, entity] : tracked)
                entity.seen = false;

            g_scratch.clear();
            handlers.handlers.enumerate(g_scratch);
            for (const NativeObject& native : g_scratch)
            {
                auto [it, added] = tracked.try_emplace(native.object);
                if (added)
                    it->second.id = NewId();
                it->second.seen = true;
                it->second.position = native.position;
            }

            // Retired by the game: gone for everyone who had it
            for (auto it = tracked.begin(); it != tracked.end();)
            {
                if (it->second.seen)
                {
                    ++it;
                    continue;
                }
                for (uint8_t player = 0; player < net::kMaxPlayers; ++player)
                    if (it->second.known[player])
                        SendDespawn(kind, it->second.id, player);
                it = tracked.erase(it);
            }
        }

        void StreamKind(net::EntityKind kind, Kind& handlers, DWORD now)
        {
            auto& tracked = g_tracked[static_cast<size_t>(kind)];
            for (uint8_t player = 0; player < net::kMaxPlayers; ++player)
            {
                S_vector at;
                if (player == net::LocalId() || !players::RemotePosition(player, at))
                    continue;

                for (auto& [object, entity] : tracked)
                {
                    const float distance = Distance2D(at, entity.position);
                    if (!entity.known[player])
                    {
                        if (distance < kSpawnDistance && SendSpawn(kind, handlers, object, entity.id, player))
                        {
                            entity.known[player] = true;
                            entity.lastSent[player] = now;
                        }
                        continue;
                    }
                    if (distance > kDespawnDistance)
                    {
                        SendDespawn(kind, entity.id, player);
                        entity.known[player] = false;
                        continue;
                    }
                    const DWORD interval = distance < kNearDistance ? kNearInterval : kFarInterval;
                    if (now - entity.lastSent[player] >= interval)
                    {
                        handlers.handlers.sendState(object, entity.id, player);
                        entity.lastSent[player] = now;
                    }
                }
            }
        }

        DWORD g_lastPositionLog = 0;

        void LogPositions(net::EntityKind kind)
        {
            for (const auto& [object, entity] : g_tracked[static_cast<size_t>(kind)])
                LOG("entity %d/%u at (%.1f, %.1f, %.1f) known by %d%d%d%d", static_cast<int>(kind), entity.id,
                    entity.position.x, entity.position.y, entity.position.z, entity.known[0], entity.known[1],
                    entity.known[2], entity.known[3]);
        }

        void ForgetPlayer(uint8_t player)
        {
            for (auto& tracked : g_tracked)
                for (auto& [object, entity] : tracked)
                    entity.known[player] = false;
        }

        // --- client ---

        // Ordered by id so spawn order is kept when iterating
        std::map<EntityId, void*> g_replicas[kKindCount];

        void DestroyReplica(net::EntityKind kind, EntityId id, bool actorsAlive)
        {
            auto& replicas = g_replicas[static_cast<size_t>(kind)];
            const auto it = replicas.find(id);
            if (it == replicas.end())
                return;
            if (Kind* handlers = KindOf(kind))
                handlers->handlers.destroyReplica(it->second, actorsAlive);
            replicas.erase(it);
        }

        void DestroyAllReplicas(bool actorsAlive)
        {
            for (size_t i = 1; i < kKindCount; ++i)
            {
                for (auto& [id, replica] : g_replicas[i])
                    if (Kind* handlers = KindOf(static_cast<net::EntityKind>(i)))
                        handlers->handlers.destroyReplica(replica, actorsAlive);
                g_replicas[i].clear();
            }
        }

        void OnSpawn(const net::EntitySpawnMsg& spawn)
        {
            Kind* handlers = KindOf(spawn.kind);
            const char* mission = MafiaSDK::GetCurrentMissionName();
            if (!handlers || !game::LocalPlayer() || !mission || _strnicmp(mission, spawn.mission, net::kMissionLength) != 0)
                return;
            DestroyReplica(spawn.kind, spawn.entity, true);
            if (void* replica = handlers->handlers.spawnReplica(spawn.entity, spawn))
                g_replicas[static_cast<size_t>(spawn.kind)][spawn.entity] = replica;
        }

        void OnDespawn(const net::EntityDespawnMsg& despawn)
        {
            DestroyReplica(despawn.kind, despawn.entity, true);
        }

        // --- module ---

        bool IsHost()
        {
            return net::GetMode() == net::Mode::Host;
        }

        bool Init()
        {
            net::On<net::EntitySpawnMsg>(OnSpawn);
            net::On<net::EntityDespawnMsg>(OnDespawn);
            net::On<net::EntitiesResetMsg>([](const net::EntitiesResetMsg& reset) { ForgetPlayer(reset.id); });
            return true;
        }

        void Tick(float)
        {
            if (!IsHost() || !net::IsActive() || !game::LocalPlayer())
                return;
            const DWORD now = GetTickCount();
            for (size_t i = 1; i < kKindCount; ++i)
            {
                const auto kind = static_cast<net::EntityKind>(i);
                if (!g_kinds[i].registered)
                    continue;
                TrackKind(kind, g_kinds[i]);
                StreamKind(kind, g_kinds[i], now);
            }
            if (log::Enabled(log::Category::Traffic) && now - g_lastPositionLog >= 1000)
            {
                g_lastPositionLog = now;
                for (size_t i = 1; i < kKindCount; ++i)
                    LogPositions(static_cast<net::EntityKind>(i));
            }
        }

        void OnMissionLoaded()
        {
            // Host: every object is gone with the old mission, and so is every entity
            for (size_t i = 1; i < kKindCount; ++i)
            {
                for (auto& [object, entity] : g_tracked[i])
                    for (uint8_t player = 0; player < net::kMaxPlayers; ++player)
                        if (entity.known[player])
                            SendDespawn(static_cast<net::EntityKind>(i), entity.id, player);
                g_tracked[i].clear();
            }

            // Client: the replicas' actors went with the mission; the host must tell us everything again
            DestroyAllReplicas(false);
            if (!IsHost())
                net::Send(net::EntitiesResetMsg{});
        }

        void OnPlayerLeft(uint8_t id)
        {
            ForgetPlayer(id);
            // Client: without the host nobody moves the replicas or tells us they are gone, and the host we come
            // back to knows us as a newcomer (a restarted one even gives the same ids to other objects)
            if (!IsHost() && id == net::kHostId)
                DestroyAllReplicas(true);
        }
    }

    void RegisterKind(net::EntityKind kind, const KindHandlers& handlers)
    {
        const auto index = static_cast<size_t>(kind);
        if (index == 0 || index >= kKindCount)
            return;
        g_kinds[index].registered = true;
        g_kinds[index].handlers = handlers;
    }

    void* FindReplica(net::EntityKind kind, EntityId id)
    {
        const auto& replicas = g_replicas[static_cast<size_t>(kind)];
        const auto it = replicas.find(id);
        return it != replicas.end() ? it->second : nullptr;
    }

    uintptr_t ObjectOf(net::EntityKind kind, EntityId id)
    {
        Kind* handlers = KindOf(kind);
        if (!handlers)
            return 0;
        if (IsHost())
        {
            for (const auto& [object, entity] : g_tracked[static_cast<size_t>(kind)])
                if (entity.id == id)
                    return object;
            return 0;
        }
        void* replica = FindReplica(kind, id);
        return replica && handlers->handlers.replicaObject ? handlers->handlers.replicaObject(replica) : 0;
    }

    void ForEachObject(net::EntityKind kind, const std::function<void(EntityId, uintptr_t)>& visit)
    {
        if (IsHost())
            for (const auto& [object, entity] : g_tracked[static_cast<size_t>(kind)])
                visit(entity.id, object);
        else if (Kind* handlers = KindOf(kind); handlers && handlers->handlers.replicaObject)
            for (const auto& [id, replica] : g_replicas[static_cast<size_t>(kind)])
                if (const uintptr_t object = handlers->handlers.replicaObject(replica))
                    visit(id, object);
    }

    bool IdOf(net::EntityKind kind, uintptr_t object, EntityId& id)
    {
        Kind* handlers = KindOf(kind);
        if (!handlers || !object)
            return false;
        if (IsHost())
        {
            const auto& tracked = g_tracked[static_cast<size_t>(kind)];
            const auto it = tracked.find(object);
            if (it == tracked.end())
                return false;
            id = it->second.id;
            return true;
        }
        if (!handlers->handlers.replicaObject)
            return false;
        for (const auto& [replicaId, replica] : g_replicas[static_cast<size_t>(kind)])
        {
            if (handlers->handlers.replicaObject(replica) == object)
            {
                id = replicaId;
                return true;
            }
        }
        return false;
    }

    void Rebind(net::EntityKind kind, uintptr_t from, uintptr_t to)
    {
        if (!KindOf(kind) || !IsHost())
            return;
        auto& tracked = g_tracked[static_cast<size_t>(kind)];
        auto node = tracked.extract(from);
        if (node.empty())
            return;
        tracked.erase(to);
        node.key() = to;
        tracked.insert(std::move(node));
    }

    void Handover(net::EntityKind kind, uintptr_t object)
    {
        if (!KindOf(kind) || !IsHost())
            return;
        auto& tracked = g_tracked[static_cast<size_t>(kind)];
        const auto it = tracked.find(object);
        if (it == tracked.end())
            return;
        for (uint8_t player = 0; player < net::kMaxPlayers; ++player)
        {
            S_vector at;
            if (it->second.known[player] && (!players::RemotePosition(player, at) || Distance2D(at, it->second.position) >= kSpawnDistance))
                SendDespawn(kind, it->second.id, player);
        }
        tracked.erase(it);
    }

    void* ReleaseReplica(net::EntityKind kind, EntityId id)
    {
        auto& replicas = g_replicas[static_cast<size_t>(kind)];
        const auto it = replicas.find(id);
        if (it == replicas.end())
            return nullptr;
        void* replica = it->second;
        replicas.erase(it);
        return replica;
    }

    void ForEachReplica(net::EntityKind kind, const std::function<void(EntityId, void*)>& visit)
    {
        for (const auto& [id, replica] : g_replicas[static_cast<size_t>(kind)])
            visit(id, replica);
    }

    const Module kModule = {"entities", Init, Tick, OnMissionLoaded, OnPlayerLeft};
}
