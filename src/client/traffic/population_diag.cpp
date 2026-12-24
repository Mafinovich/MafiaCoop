#include "population_diag.h"

#include <cmath>
#include <cstring>
#include <unordered_map>
#include <unordered_set>

#include "../dev_tools.h"
#include "../game/engine.h"
#include "../log.h"

namespace coop::traffic
{
    namespace
    {
        using namespace game;  // the traffic layout constants (engine.h)

        constexpr int kTrafficSetupType = MafiaSDK::C_Mission_Enum::ObjectTypes::TrafficSetup;
        constexpr int kPedestrianSetupType = MafiaSDK::C_Mission_Enum::ObjectTypes::PedestrianSetup;
        constexpr int kCarType = MafiaSDK::C_Mission_Enum::ObjectTypes::Car;
        constexpr size_t kMaxListed = 2048;  // anything longer is not the list we think it is
        constexpr DWORD kSummaryInterval = 5000;  // ms

        struct Tracked
        {
            std::string name;
            std::string model;
            S_vector position{};
            void* car = nullptr;  // traffic: the slot's car
            bool active = false;
            bool driven = false;  // traffic: in the AI's list
        };

        std::unordered_map<uintptr_t, Tracked> g_slots;
        std::unordered_map<uintptr_t, Tracked> g_pedestrians;
        void* g_localCar = nullptr;
        DWORD g_lastSummary = 0;
        bool g_f6WasDown = false;
        float g_farthestSeen = 0.0f;

        template <typename T>
        T Read(uintptr_t address)
        {
            return *reinterpret_cast<const T*>(address);
        }

        bool Readable(uintptr_t address, size_t size)
        {
            return address >= 0x10000 && !IsBadReadPtr(reinterpret_cast<const void*>(address), size);
        }

        // Pointers of a std::vector<T*> (MSVC 6 layout: begin, end, capacity)
        size_t ListPointers(uintptr_t vector, uintptr_t*& items)
        {
            if (!Readable(vector, 8))
                return 0;
            const uintptr_t begin = Read<uintptr_t>(vector);
            const uintptr_t end = Read<uintptr_t>(vector + 4);
            if (!begin || end < begin || (end - begin) / 4 > kMaxListed || !Readable(begin, end - begin))
                return 0;
            items = reinterpret_cast<uintptr_t*>(begin);
            return (end - begin) / 4;
        }

        std::string FrameString(uintptr_t frame, uintptr_t offset)
        {
            if (!Readable(frame, 0x160))
                return "?";
            const uintptr_t text = Read<uintptr_t>(frame + offset);
            if (!Readable(text, 1))
                return "";
            char buffer[96];
            strncpy(buffer, reinterpret_cast<const char*>(text), sizeof(buffer) - 1);
            buffer[sizeof(buffer) - 1] = 0;
            return buffer;
        }

        S_vector FramePosition(uintptr_t frame)
        {
            return Readable(frame, 0x160) ? reinterpret_cast<MafiaSDK::I3D_Frame*>(frame)->GetInterface()->position : S_vector{};
        }

        uintptr_t ActorFrame(uintptr_t actor)
        {
            return Readable(actor, 0x6C) ? reinterpret_cast<uintptr_t>(reinterpret_cast<MafiaSDK::C_Actor*>(actor)->GetInterface()->entity.frame) : 0;
        }

        int ActorType(uintptr_t actor)
        {
            return Readable(actor, 0x14) ? static_cast<int>(reinterpret_cast<MafiaSDK::C_Actor*>(actor)->GetInterface()->entity.objectType) : -1;
        }

        bool LocalPosition(S_vector& position)
        {
            MafiaSDK::C_Game* game = Game();
            MafiaSDK::C_Player* player = game ? game->GetLocalPlayer() : nullptr;
            if (!player)
                return false;
            MafiaSDK::I3D_Frame* frame = player->GetInterface()->humanObject.entity.frame;
            position = frame ? frame->GetInterface()->position : player->GetInterface()->humanObject.entity.position;
            return true;
        }

        size_t ListActors(uintptr_t*& items, uintptr_t owner, uintptr_t offset)
        {
            return owner ? ListPointers(owner + offset, items) : 0;
        }

        bool Contains(uintptr_t* items, size_t count, uintptr_t value)
        {
            for (size_t i = 0; i < count; ++i)
                if (items[i] == value)
                    return true;
            return false;
        }

        uintptr_t CarDriver(uintptr_t car)
        {
            return car ? reinterpret_cast<MafiaSDK::C_Car*>(car)->GetOwner(0) : 0;
        }

        Tracked DescribeSlot(uintptr_t slot, bool driven)
        {
            Tracked t;
            t.active = Read<uint8_t>(slot + kTrafficSlotActive) != 0;
            t.driven = driven;
            t.car = reinterpret_cast<void*>(Read<uintptr_t>(slot + kTrafficSlotCar));
            const uintptr_t frame = ActorFrame(reinterpret_cast<uintptr_t>(t.car));
            t.name = FrameString(frame, kFrameName);
            t.model = FrameString(frame, kFrameModel);
            t.position = FramePosition(frame);
            return t;
        }

        Tracked DescribePedestrian(uintptr_t element)
        {
            Tracked t;
            t.active = Read<uint8_t>(element + kElementActive) != 0;
            t.car = reinterpret_cast<void*>(Read<uintptr_t>(element + kElementGenerator));
            const uintptr_t frame = Read<uintptr_t>(element + kElementModel);
            t.name = FrameString(frame, kFrameName);
            t.model = FrameString(frame, kFrameModel);
            t.position = FramePosition(frame);
            return t;
        }

        // Every traffic slot of every traffic setup in the mission
        template <typename Visit>
        void ForEachSlot(Visit visit)
        {
            uintptr_t* actors = nullptr;
            const size_t count = ListActors(actors, reinterpret_cast<uintptr_t>(Mission()), kMissionActors);
            for (size_t i = 0; i < count; ++i)
            {
                const uintptr_t setup = actors[i];
                if (ActorType(setup) != kTrafficSetupType || !Readable(setup, kTrafficSetupSlotCount + 4))
                    continue;
                const int slotCount = Read<int>(setup + kTrafficSetupSlotCount);
                const uintptr_t slots = Read<uintptr_t>(setup + kTrafficSetupSlots);
                if (slotCount <= 0 || slotCount > 512 || !Readable(slots, slotCount * 4))
                    continue;
                for (int s = 0; s < slotCount; ++s)
                {
                    const uintptr_t slot = reinterpret_cast<uintptr_t*>(slots)[s];
                    if (Readable(slot, 0x160))
                        visit(setup, s, slot);
                }
            }
        }

        void LogSetups()
        {
            uintptr_t* actors = nullptr;
            const size_t count = ListActors(actors, reinterpret_cast<uintptr_t>(Mission()), kMissionActors);
            for (size_t i = 0; i < count; ++i)
            {
                const int type = ActorType(actors[i]);
                if (type != kTrafficSetupType && type != kPedestrianSetupType)
                    continue;
                const uintptr_t frame = ActorFrame(actors[i]);
                if (type == kTrafficSetupType)
                    LOG("traffic: setup %p \"%s\": %d slots, %d active", reinterpret_cast<void*>(actors[i]),
                        FrameString(frame, kFrameName).c_str(), Read<int>(actors[i] + kTrafficSetupSlotCount),
                        Read<int>(actors[i] + kTrafficSetupActiveCount));
                else
                    LOG("traffic: pedestrian generator %p \"%s\"", reinterpret_cast<void*>(actors[i]),
                        FrameString(frame, kFrameName).c_str());
            }
        }

        void TrackTrafficCars(const S_vector& me, bool haveMe)
        {
            uintptr_t* driven = nullptr;
            const size_t drivenCount = ListPointers(kTrafficCars, driven);

            std::unordered_set<uintptr_t> seen;
            ForEachSlot([&](uintptr_t, int index, uintptr_t slot) {
                seen.insert(slot);
                const Tracked now = DescribeSlot(slot, Contains(driven, drivenCount, slot));
                auto it = g_slots.find(slot);
                const bool known = it != g_slots.end();
                if (known && it->second.active == now.active && it->second.driven == now.driven && it->second.car == now.car)
                {
                    it->second.position = now.position;
                    return;
                }
                const float distance = haveMe ? Distance2D(me, now.position) : -1.0f;
                if (!known || it->second.active != now.active || it->second.car != now.car)
                    LOG("traffic car %s: slot#%d %p car=%p \"%s\" (%s) at (%.1f, %.1f, %.1f) dist=%.0f driver=%p ai=%d",
                        now.active ? "ON " : "OFF", index, reinterpret_cast<void*>(slot), now.car, now.name.c_str(),
                        now.model.c_str(), now.position.x, now.position.y, now.position.z, distance,
                        reinterpret_cast<void*>(CarDriver(reinterpret_cast<uintptr_t>(now.car))), now.driven);
                else
                    LOG("traffic car ai %s: slot#%d %p \"%s\" dist=%.0f", now.driven ? "on " : "off", index,
                        reinterpret_cast<void*>(slot), now.name.c_str(), distance);
                if (now.active && distance > g_farthestSeen)
                    g_farthestSeen = distance;
                g_slots[slot] = now;
            });

            for (auto it = g_slots.begin(); it != g_slots.end();)
            {
                if (seen.count(it->first))
                {
                    ++it;
                    continue;
                }
                LOG("traffic car slot gone: %p \"%s\"", reinterpret_cast<void*>(it->first), it->second.name.c_str());
                it = g_slots.erase(it);
            }
        }

        void TrackPedestrians(const S_vector& me, bool haveMe)
        {
            uintptr_t* elements = nullptr;
            const size_t count = ListPointers(kPedestrians, elements);

            std::unordered_set<uintptr_t> seen;
            for (size_t i = 0; i < count; ++i)
            {
                const uintptr_t element = elements[i];
                if (!Readable(element, 0x200))
                    continue;
                seen.insert(element);
                const Tracked now = DescribePedestrian(element);
                auto it = g_pedestrians.find(element);
                if (it != g_pedestrians.end())
                {
                    it->second.position = now.position;
                    continue;
                }
                const float distance = haveMe ? Distance2D(me, now.position) : -1.0f;
                LOG("pedestrian +: %p %s \"%s\" (%s) at (%.1f, %.1f, %.1f) dist=%.0f active=%d",
                    reinterpret_cast<void*>(element), now.car ? "generated" : "free", now.name.c_str(), now.model.c_str(),
                    now.position.x, now.position.y, now.position.z, distance, now.active);
                if (distance > g_farthestSeen)
                    g_farthestSeen = distance;
                g_pedestrians[element] = now;
            }

            // Gone elements may already be deleted: only what we copied is used
            for (auto it = g_pedestrians.begin(); it != g_pedestrians.end();)
            {
                if (seen.count(it->first))
                {
                    ++it;
                    continue;
                }
                const Tracked& last = it->second;
                LOG("pedestrian -: %p \"%s\" (%s) last at (%.1f, %.1f, %.1f) dist=%.0f", reinterpret_cast<void*>(it->first),
                    last.name.c_str(), last.model.c_str(), last.position.x, last.position.y, last.position.z,
                    haveMe ? Distance2D(me, last.position) : -1.0f);
                it = g_pedestrians.erase(it);
            }
        }

        // Scene cars (mission actors) that move with no player at the wheel: who drives them?
        std::unordered_map<uintptr_t, bool> g_sceneCarMoving;
        constexpr uintptr_t kOtherTrafficVector = 0x0063D838;  // cleaned up along with kTrafficCars, unknown yet

        void TrackSceneCars(const S_vector& me, bool haveMe)
        {
            uintptr_t* actors = nullptr;
            const size_t count = ListActors(actors, reinterpret_cast<uintptr_t>(Mission()), kMissionActors);
            MafiaSDK::C_Player* local = LocalPlayer();
            for (size_t i = 0; i < count; ++i)
            {
                if (ActorType(actors[i]) != kCarType)
                    continue;
                auto* car = reinterpret_cast<MafiaSDK::C_Car*>(actors[i]);
                const auto& vehicle = car->GetInterface()->vehicle_interface;
                const float speed = std::sqrt(vehicle.speed.x * vehicle.speed.x + vehicle.speed.z * vehicle.speed.z);
                const bool moving = speed > 1.0f;
                bool& wasMoving = g_sceneCarMoving[actors[i]];
                if (moving == wasMoving)
                    continue;
                wasMoving = moving;
                const uintptr_t driver = CarDriver(actors[i]);
                if (driver && driver == reinterpret_cast<uintptr_t>(local))
                    continue;
                uintptr_t* other = nullptr;
                const size_t otherCount = ListPointers(kOtherTrafficVector, other);
                int listed = -1;
                for (size_t j = 0; j < otherCount; ++j)
                    if (Readable(other[j], 0x10) && Read<uintptr_t>(other[j] + kTrafficSlotCar) == actors[i])
                        listed = static_cast<int>(j);
                const uintptr_t frame = ActorFrame(actors[i]);
                LOG("scene car %s: %p \"%s\" (%s) at (%.1f, %.1f, %.1f) dist=%.0f speed=%.1f driver=%p in 0x63D838: %d (of %d)",
                    moving ? "MOVES" : "stops", reinterpret_cast<void*>(actors[i]), FrameString(frame, kFrameName).c_str(),
                    FrameString(frame, kFrameModel).c_str(), vehicle.position.x, vehicle.position.y, vehicle.position.z,
                    haveMe ? Distance2D(me, vehicle.position) : -1.0f, speed, reinterpret_cast<void*>(driver), listed,
                    static_cast<int>(otherCount));
            }
        }

        void TrackLocalCar()
        {
            MafiaSDK::C_Game* game = Game();
            MafiaSDK::C_Player* player = game ? game->GetLocalPlayer() : nullptr;
            void* car = player ? player->GetInterface()->humanObject.playersCar : nullptr;
            if (car == g_localCar)
                return;
            g_localCar = car;
            for (const auto& [slot, t] : g_slots)
                if (car && t.car == car)
                    LOG("traffic: local player is in traffic car slot %p \"%s\" (ai=%d)", reinterpret_cast<void*>(slot),
                        t.name.c_str(), t.driven);
        }

        void LogSummary()
        {
            int active = 0, driven = 0;
            for (const auto& [slot, t] : g_slots)
            {
                active += t.active;
                driven += t.driven;
            }
            int generated = 0;
            for (const auto& [element, t] : g_pedestrians)
                generated += t.car != nullptr;
            LOG("traffic summary: cars %d active / %d driven by AI / %d slots, pedestrians %d (%d generated, %d free), farthest seen at appearance %.0f",
                active, driven, static_cast<int>(g_slots.size()), static_cast<int>(g_pedestrians.size()), generated,
                static_cast<int>(g_pedestrians.size()) - generated, g_farthestSeen);
        }

        void Dump(const S_vector& me, bool haveMe)
        {
            LOG("=== population dump (me at %.1f, %.1f, %.1f) ===", me.x, me.y, me.z);
            LogSetups();

            uintptr_t* driven = nullptr;
            const size_t drivenCount = ListPointers(kTrafficCars, driven);
            uintptr_t* missionActors = nullptr;
            const size_t missionCount = ListActors(missionActors, reinterpret_cast<uintptr_t>(Mission()), kMissionActors);
            uintptr_t* gameActors = nullptr;
            const size_t gameCount = ListActors(gameActors, reinterpret_cast<uintptr_t>(Game()), kGameActors);

            std::unordered_set<uintptr_t> trafficCars;
            ForEachSlot([&](uintptr_t setup, int index, uintptr_t slot) {
                const Tracked t = DescribeSlot(slot, Contains(driven, drivenCount, slot));
                const uintptr_t car = reinterpret_cast<uintptr_t>(t.car);
                trafficCars.insert(car);
                LOG("  slot#%d %p active=%d ai=%d car=%p \"%s\" (%s) at (%.1f, %.1f, %.1f) dist=%.0f driver=%p inMission=%d inGame=%d carActive=%d",
                    index, reinterpret_cast<void*>(slot), t.active, t.driven, t.car, t.name.c_str(), t.model.c_str(),
                    t.position.x, t.position.y, t.position.z, haveMe ? Distance2D(me, t.position) : -1.0f,
                    reinterpret_cast<void*>(CarDriver(car)), Contains(missionActors, missionCount, car),
                    Contains(gameActors, gameCount, car),
                    Readable(car, 0x6C) ? reinterpret_cast<MafiaSDK::C_Actor*>(car)->GetInterface()->entity.isActive : -1);
                // The models the slot links into its car (unlinked when the car leaves traffic): the driver?
                for (uintptr_t offset : {uintptr_t{0x1C}, uintptr_t{0x20}})
                {
                    const uintptr_t frame = Read<uintptr_t>(slot + offset);
                    if (frame)
                        LOG("    slot+0x%02X frame %p \"%s\" (%s)", static_cast<unsigned>(offset), reinterpret_cast<void*>(frame),
                            FrameString(frame, kFrameName).c_str(), FrameString(frame, kFrameModel).c_str());
                }
            });

            uintptr_t* elements = nullptr;
            const size_t pedestrianCount = ListPointers(kPedestrians, elements);
            for (size_t i = 0; i < pedestrianCount; ++i)
            {
                if (!Readable(elements[i], 0x200))
                    continue;
                const Tracked t = DescribePedestrian(elements[i]);
                LOG("  pedestrian %p gen=%p active=%d \"%s\" (%s) at (%.1f, %.1f, %.1f) dist=%.0f",
                    reinterpret_cast<void*>(elements[i]), t.car, t.active, t.name.c_str(), t.model.c_str(), t.position.x,
                    t.position.y, t.position.z, haveMe ? Distance2D(me, t.position) : -1.0f);
            }

            // Cars the game ticks that no traffic slot owns: police, scripted, player and replica cars
            int types[64] = {};
            for (size_t i = 0; i < gameCount; ++i)
            {
                const int type = ActorType(gameActors[i]);
                if (type >= 0 && type < 64)
                    ++types[type];
                if (type != kCarType || trafficCars.count(gameActors[i]))
                    continue;
                const uintptr_t frame = ActorFrame(gameActors[i]);
                const S_vector at = FramePosition(frame);
                LOG("  other car %p \"%s\" (%s) at (%.1f, %.1f, %.1f) dist=%.0f inMission=%d",
                    reinterpret_cast<void*>(gameActors[i]), FrameString(frame, kFrameName).c_str(),
                    FrameString(frame, kFrameModel).c_str(), at.x, at.y, at.z, haveMe ? Distance2D(me, at) : -1.0f,
                    Contains(missionActors, missionCount, gameActors[i]));
            }
            char line[512] = "";
            for (int type = 0; type < 64; ++type)
                if (types[type])
                    sprintf(line + strlen(line), " %d:%d", type, types[type]);
            LOG("  game actors by type (type:count):%s; mission actors %d, game actors %d", line,
                static_cast<int>(missionCount), static_cast<int>(gameCount));
            LogSummary();
            LOG("=== end of dump ===");
        }

        bool OurWindowIsFocused()
        {
            DWORD pid = 0;
            GetWindowThreadProcessId(GetForegroundWindow(), &pid);
            return pid == GetCurrentProcessId();
        }

        void OnMissionLoaded()
        {
            // Every pointer of the previous mission is gone
            g_slots.clear();
            g_pedestrians.clear();
            g_localCar = nullptr;
            g_sceneCarMoving.clear();
            g_farthestSeen = 0.0f;
            if (log::Enabled(log::Category::Traffic))
                LogSetups();
        }

        void Tick(float)
        {
            if (!Mission() || !Game())
                return;

            S_vector me{};
            const bool haveMe = LocalPosition(me);
            if (log::Enabled(log::Category::Traffic))
            {
                TrackTrafficCars(me, haveMe);
                TrackPedestrians(me, haveMe);
                TrackLocalCar();
                TrackSceneCars(me, haveMe);

                const DWORD now = GetTickCount();
                if (now - g_lastSummary >= kSummaryInterval)
                {
                    g_lastSummary = now;
                    LogSummary();
                }
            }

            const bool f6Down = (GetAsyncKeyState(VK_F6) & 0x8000) != 0;
            if (dev::Enabled() && f6Down && !g_f6WasDown && OurWindowIsFocused())
                Dump(me, haveMe);
            g_f6WasDown = f6Down;
        }
    }

    const Module kDiagnosticsModule = {"traffic_diagnostics", nullptr, Tick, OnMissionLoaded, nullptr};
}
