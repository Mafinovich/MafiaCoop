#include "traffic.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <intrin.h>
#include <unordered_map>
#include <unordered_set>

#include "../arms.h"
#include "../combat.h"
#include "../entities/entities.h"
#include "../game/engine.h"
#include "../log.h"
#include "../net/session.h"
#include "../players/remote_players.h"
#include "../vehicles/car_motion.h"
#include "../vehicles/car_snapshot.h"
#include "../vehicles/remote_cars.h"
#include "ai_humans.h"
#include "pedestrians.h"

namespace coop::traffic
{
    namespace
    {
        using AIFn = void(__fastcall*)(void*, void*, unsigned int);
        AIFn g_trafficCarAI = nullptr;
        AIFn g_pedestrianGeneratorAI = nullptr;

        constexpr size_t kMaxTrafficCars = 64;  // a longer list is not the list we think it is

        // Both AIs do all of their population's work: activating cars and pedestrians where the
        // local camera is, and driving the cars. Muted, a client's population stays empty.
        bool IsClient()
        {
            return net::GetMode() == net::Mode::Client;
        }

        // --- traffic around every player (host): stage 5 in docs/TRAFFIC_SPEC.md ---

        constexpr float kCentreDistance = 120.0f;  // a client this far from the camera gets traffic of its own
        constexpr float kKeepDistance = 150.0f;    // a car this close to such a client is not retired

        struct Centre
        {
            S_vector position;
            S_vector facing;
            MafiaSDK::I3D_Frame* frame = nullptr;  // the client's puppet's model, where it stands and faces
        };

        using game::Distance2D;

        // The clients far from the camera: the stock traffic only knows the camera
        std::vector<Centre> ClientCentres()
        {
            std::vector<Centre> centres;
            S_vector camera;
            if (net::GetMode() != net::Mode::Host || !game::CameraPosition(camera))
                return centres;
            for (uint8_t id = 0; id < net::kMaxPlayers; ++id)
            {
                Centre centre;
                if (id != net::LocalId() && players::RemotePose(id, centre.position, centre.facing)
                    && Distance2D(centre.position, camera) > kCentreDistance)
                {
                    if (auto* puppet = static_cast<MafiaSDK::C_Human*>(players::PuppetOf(id)))
                        centre.frame = puppet->GetInterface()->entity.frame;
                    centres.push_back(centre);
                }
            }
            return centres;
        }

        using PlaceCarFn = int(__fastcall*)(void*, void*, int, int);
        using RetireCarFn = void(__fastcall*)(void*, void*, int, int);
        PlaceCarFn g_placeCar = nullptr;
        RetireCarFn g_retireCar = nullptr;
        size_t g_nextCentre = 0;

        constexpr DWORD kHandOverInterval = 1000;  // ms between cars the camera gives up for a client
        constexpr float kHandOverDistance = 60.0f; // only cars at least this far from the camera
        DWORD g_lastHandOver = 0;

        // The active cars of a traffic setup, with their slot index
        template <typename Visit>
        void ForEachActiveCar(void* setup, Visit visit)
        {
            const auto slots = game::Field<uintptr_t*>(setup, game::kTrafficSetupSlots);
            const int count = game::Field<int>(setup, game::kTrafficSetupSlotCount);
            for (int i = 0; slots && i < count && i < static_cast<int>(kMaxTrafficCars); ++i)
            {
                if (!slots[i] || !game::Field<uint8_t>(reinterpret_cast<void*>(slots[i]), game::kTrafficSlotActive))
                    continue;
                if (auto* car = game::Field<MafiaSDK::C_Car*>(reinterpret_cast<void*>(slots[i]), game::kTrafficSlotCar))
                    visit(i, car->GetInterface()->vehicle_interface.position);
            }
        }

        // How many cars each centre is short of its share of the pool; [0] is the camera
        std::vector<int> Shortfalls(void* setup, const std::vector<Centre>& centres)
        {
            std::vector<int> counts(centres.size() + 1, 0);
            S_vector camera;
            game::CameraPosition(camera);
            ForEachActiveCar(setup, [&](int, const S_vector& at) {
                if (Distance2D(at, camera) < kKeepDistance)
                    ++counts[0];
                for (size_t c = 0; c < centres.size(); ++c)
                    if (Distance2D(at, centres[c].position) < kKeepDistance)
                        ++counts[c + 1];
            });
            const int share = game::Field<int>(setup, game::kTrafficSetupSlotCount) / static_cast<int>(counts.size());
            for (int& n : counts)
                n = share - n;
            return counts;
        }

        // Each new car goes around the centre most short of cars, the camera or a far client (the AI places it
        // around the camera position and direction it copied into the setup this tick)
        int __fastcall PlaceCarHook(void* setup, void* edx, int a, int b)
        {
            const std::vector<Centre> centres = ClientCentres();
            size_t turn = 0;
            if (!centres.empty())
            {
                const std::vector<int> shortfalls = Shortfalls(setup, centres);
                turn = g_nextCentre++ % shortfalls.size();
                for (size_t c = 0; c < shortfalls.size(); ++c)
                    if (shortfalls[c] > shortfalls[turn])
                        turn = c;
            }
            if (turn == 0)
                return g_placeCar(setup, edx, a, b);

            S_vector& position = game::Field<S_vector>(setup, game::kTrafficSetupCameraPos);
            S_vector& direction = game::Field<S_vector>(setup, game::kTrafficSetupCameraDir);
            const S_vector cameraPosition = position, cameraDirection = direction;
            position = centres[turn - 1].position;
            direction = centres[turn - 1].facing;
            const int result = g_placeCar(setup, edx, a, b);
            position = cameraPosition;
            direction = cameraDirection;
            LOG_IF(Traffic, "traffic: a car placed around a client at (%.0f, %.0f)", centres[turn - 1].position.x,
                centres[turn - 1].position.z);
            return result;
        }

        // A car far from the camera may still be next to a client: it stays
        void __fastcall RetireCarHook(void* setup, void* edx, int index, int flag)
        {
            const auto from = reinterpret_cast<uintptr_t>(_ReturnAddress());
            if (from == game::kRetireFarCarReturn || from == game::kRetireForNewCarReturn)
            {
                const auto slots = game::Field<uintptr_t*>(setup, game::kTrafficSetupSlots);
                const auto slot = slots && index >= 0 && index < game::Field<int>(setup, game::kTrafficSetupSlotCount) ? slots[index] : 0;
                auto* car = slot ? game::Field<MafiaSDK::C_Car*>(reinterpret_cast<void*>(slot), game::kTrafficSlotCar) : nullptr;
                // A jacked car is retired to leave traffic for good: held back, it would stay a traffic car
                if (car && !game::Field<uint8_t>(reinterpret_cast<void*>(slot), game::kTrafficSlotJacked))
                {
                    const S_vector& at = car->GetInterface()->vehicle_interface.position;
                    for (const Centre& centre : ClientCentres())
                        if (Distance2D(at, centre.position) < kKeepDistance)
                            return;
                }
            }
            g_retireCar(setup, edx, index, flag);
        }

        // The pool full of cars around the camera while a client has none: the camera gives up its farthest car
        // (not one by a client, never closer than kHandOverDistance) so the next one goes to the client
        void HandOverCars(void* setup)
        {
            const DWORD now = GetTickCount();
            const std::vector<Centre> centres = ClientCentres();
            if (centres.empty() || now - g_lastHandOver < kHandOverInterval
                || game::Field<int>(setup, game::kTrafficSetupActiveCount) < game::Field<int>(setup, game::kTrafficSetupSlotCount))
                return;
            const std::vector<int> shortfalls = Shortfalls(setup, centres);
            bool clientShort = false;
            for (size_t c = 1; c < shortfalls.size(); ++c)
                clientShort |= shortfalls[c] > 0;
            if (!clientShort || shortfalls[0] >= 0)
                return;

            S_vector camera;
            game::CameraPosition(camera);
            int farthest = -1;
            float farthestDistance = kHandOverDistance;
            ForEachActiveCar(setup, [&](int index, const S_vector& at) {
                for (const Centre& centre : centres)
                    if (Distance2D(at, centre.position) < kKeepDistance)
                        return;
                const float distance = Distance2D(at, camera);
                if (distance > farthestDistance)
                {
                    farthest = index;
                    farthestDistance = distance;
                }
            });
            if (farthest < 0)
                return;
            g_lastHandOver = now;
            g_retireCar(setup, nullptr, farthest, 0);
            LOG_IF(Traffic, "traffic: the camera gives up a car %.0f m away for a client", farthestDistance);
        }

        void __fastcall TrafficCarAIHook(void* setup, void* edx, unsigned int frameMs)
        {
            if (IsClient())
                return;
            g_trafficCarAI(setup, edx, frameMs);
            HandOverCars(setup);
        }

        // Pedestrians: the generator and Activate place them around the camera frame itself. Every other frame
        // the camera is a far client's puppet for the generators (each client in turn); TickElements then
        // retires by the camera distance, which the element tick sees as the distance to the nearest player.
        DWORD g_gameFrame = 0;  // counted by the module tick
        DWORD g_turnFrame = ~0u;
        size_t g_generatorTurn = 0;
        DWORD g_lastGeneratorLog = 0;

        void __fastcall PedestrianGeneratorAIHook(void* generator, void* edx, unsigned int frameMs)
        {
            if (IsClient())
                return;

            const std::vector<Centre> centres = ClientCentres();
            MafiaSDK::I3D_Frame** camera = game::CameraSlot();
            if (centres.empty() || !camera || (g_gameFrame & 1) == 0)
            {
                g_pedestrianGeneratorAI(generator, edx, frameMs);
                return;
            }
            // Every generator of this frame works for the same client
            if (g_turnFrame != g_gameFrame)
            {
                g_turnFrame = g_gameFrame;
                ++g_generatorTurn;
            }
            const Centre& centre = centres[g_generatorTurn % centres.size()];
            const DWORD now = GetTickCount();
            if (log::Enabled(log::Category::Traffic) && now - g_lastGeneratorLog > 5000)
            {
                g_lastGeneratorLog = now;
                LOG("traffic: pedestrian generator %p (\"%s\") works around a client at (%.0f, %.0f), active %d", generator,
                    game::FrameName(reinterpret_cast<MafiaSDK::C_Actor*>(generator)->GetInterface()->entity.frame),
                    centre.position.x, centre.position.z, game::Field<uint8_t>(generator, game::kGeneratorActive));
            }
            if (!centre.frame)
            {
                g_pedestrianGeneratorAI(generator, edx, frameMs);
                return;
            }

            MafiaSDK::I3D_Frame* own = *camera;
            *camera = centre.frame;
            g_pedestrianGeneratorAI(generator, edx, frameMs);
            *camera = own;
        }

        using CollisionFn = int(__fastcall*)(void*, void*, void*, void*, void*, void*, void*, void*);
        CollisionFn g_pedestrianCollision = nullptr;

        // A car hitting a pedestrian far from our camera makes it vanish instead (an engine shortcut for unseen ones):
        // near a client's puppet that pedestrian is seen, so the client's puppet stands in for the camera
        int __fastcall PedestrianCollisionHook(void* proxy, void* edx, void* car, void* a2, void* a3, void* a4, void* a5, void* frame)
        {
            MafiaSDK::I3D_Frame** camera = game::CameraSlot();
            S_vector at, own;
            if (IsClient() || !frame || !camera || !*camera || !game::CameraPosition(own))
                return g_pedestrianCollision(proxy, edx, car, a2, a3, a4, a5, frame);
            at = reinterpret_cast<MafiaSDK::I3D_Frame*>(frame)->GetInterface()->position;
            MafiaSDK::I3D_Frame* nearest = nullptr;
            float best = game::Distance(at, own);
            for (uint8_t id = 0; id < net::kMaxPlayers; ++id)
            {
                auto* puppet = id != net::LocalId() ? static_cast<MafiaSDK::C_Human*>(players::PuppetOf(id)) : nullptr;
                if (!puppet || !puppet->GetInterface()->entity.frame)
                    continue;
                const float distance = game::Distance(at, puppet->GetInterface()->entity.position);
                if (distance < best)
                    best = distance, nearest = puppet->GetInterface()->entity.frame;
            }
            if (!nearest)
                return g_pedestrianCollision(proxy, edx, car, a2, a3, a4, a5, frame);
            MafiaSDK::I3D_Frame* saved = *camera;
            *camera = nearest;
            const int result = g_pedestrianCollision(proxy, edx, car, a2, a3, a4, a5, frame);
            *camera = saved;
            return result;
        }

        using PedestrianTickFn = void(__fastcall*)(void*, void*, unsigned int);
        PedestrianTickFn g_pedestrianTick = nullptr;

        void __fastcall PedestrianTickHook(void* element, void* edx, unsigned int frameMs)
        {
            float& distance2 = game::Field<float>(element, game::kElementCameraDistance2);
            const S_vector& at = game::Field<S_vector>(element, game::kElementPosition);
            for (const Centre& centre : ClientCentres())
            {
                const float dx = at.x - centre.position.x, dz = at.z - centre.position.z;
                const float d2 = dx * dx + dz * dz;
                if (d2 < distance2)
                    distance2 = d2;
            }
            g_pedestrianTick(element, edx, frameMs);
        }

        // --- denser population (host): the pools are built from the mission data at GameInit ---

        float g_carDensity = 1.0f;
        float g_pedestrianDensity = 1.0f;

        using GameInitFn = void(__fastcall*)(void*, void*);
        GameInitFn g_trafficCarGameInit = nullptr;
        GameInitFn g_pedestrianGameInit = nullptr;

        bool Densify(float density)
        {
            return net::GetMode() == net::Mode::Host && density > 0.0f && density != 1.0f;
        }

        // The mission's most cars at once decides both how many may drive and how many of each model are kept:
        // scaled for the build, put back afterwards
        void __fastcall TrafficCarGameInitHook(void* setup, void* edx)
        {
            if (!Densify(g_carDensity))
                return g_trafficCarGameInit(setup, edx);
            int& maxCars = game::Field<int>(setup, game::kTrafficSetupMaxCars);
            const int stock = maxCars;
            maxCars = static_cast<int>(std::lround(stock * g_carDensity));
            if (maxCars > static_cast<int>(kMaxTrafficCars))
                maxCars = static_cast<int>(kMaxTrafficCars);
            g_trafficCarGameInit(setup, edx);
            maxCars = stock;
            LOG("traffic: up to %d traffic cars (x%.1f)", game::Field<int>(setup, game::kTrafficSetupSlotCount), g_carDensity);
        }

        // GameInit can run again on a generator in the middle of a mission; its most active is the one the
        // previous run made then, already scaled: the stock one is remembered
        struct GeneratorStock
        {
            int maxActive;   // as the mission data had it
            int afterInit;   // what our last GameInit left
        };
        std::unordered_map<void*, GeneratorStock> g_generatorStock;

        void __fastcall PedestrianGameInitHook(void* generator, void* edx)
        {
            const int count = game::Field<int>(generator, game::kGeneratorModelCount);
            auto* counts = game::Field<int*>(generator, game::kGeneratorModelCounts);
            if (!Densify(g_pedestrianDensity) || !counts || count <= 0 || count > 256)
            {
                g_pedestrianGameInit(generator, edx);
                return;
            }

            std::vector<int> stock(counts, counts + count);
            for (int i = 0; i < count; ++i)
                counts[i] = static_cast<int>(std::lround(counts[i] * g_pedestrianDensity));
            int& maxActive = game::Field<int>(generator, game::kGeneratorMaxActive);
            const auto known = g_generatorStock.find(generator);
            const int stockMax = known != g_generatorStock.end() && known->second.afterInit == maxActive ? known->second.maxActive : maxActive;
            maxActive = static_cast<int>(std::lround(stockMax * g_pedestrianDensity));
            g_pedestrianGameInit(generator, edx);
            std::copy(stock.begin(), stock.end(), counts);
            g_generatorStock[generator] = {stockMax, maxActive};
            LOG("traffic: pedestrian generator %p: up to %d pedestrians (x%.1f)", generator, maxActive, g_pedestrianDensity);
        }

        // --- saved state of a generator (the restart after death) ---

        using LoadStateFn = bool(__fastcall*)(void*, void*, const uint8_t**);
        LoadStateFn g_generatorLoadState = nullptr;

        // A client's generators are muted: putting back and activating the elements a save names would make
        // pedestrians of its own (and the restart after death crashed in there on a freed model frame). Only the
        // cursor is moved on past the generator's data, exactly as the original reads it.
        bool __fastcall GeneratorLoadStateHook(void* generator, void* edx, const uint8_t** cursor)
        {
            if (!IsClient() || !cursor || !*cursor)
                return g_generatorLoadState(generator, edx, cursor);

            // The generator's own data starts after the actor's
            const uint8_t* own = *cursor;
            const bool actorOk = reinterpret_cast<bool(__fastcall*)(void*, void*, const uint8_t**)>(game::kActorLoadState)(
                generator, nullptr, &own);
            const int count = actorOk && own[0] == 1 ? *reinterpret_cast<const int*>(own + 2) : -1;
            if (count < 0)
                return g_generatorLoadState(generator, edx, cursor);
            *cursor = own + game::kGeneratorStateHeader + count * game::kGeneratorStateEntry;
            LOG("pedestrian generator %p: %d saved elements skipped (client)", generator, count);
            return true;
        }

        // --- traffic cars as network entities ---

        constexpr int kSeatedCount = 2;  // driver, passenger
        constexpr uint8_t kGettingOut = 1 << 2;  // TrafficCarStateMsg::seated
        constexpr uint8_t kTaken = 1 << 3;
        constexpr int kDeadShift = 4;            // bits 4/5: seat 0/1 shot dead
        constexpr int kHitTypeBullet = 0;        // C_Human::Hit
        constexpr unsigned long kSeatedBodyPart = 5;
        constexpr uint8_t kPassengerGettingOut = 1 << 6;
        constexpr uint8_t kAiCar = 1 << 7;
        constexpr uintptr_t kSeatedFrames[kSeatedCount] = {game::kTrafficSlotDriver, game::kTrafficSlotPassenger};

        // Host: which slot drives which car, refreshed with every enumeration
        std::unordered_map<uintptr_t, uintptr_t> g_slotOfCar;

        // Host: slots whose driver got out (and walks as a pedestrian now); their driver frames stay put
        std::unordered_set<uintptr_t> g_leftSlots;

        void CollectLeftSlots()
        {
            g_leftSlots.clear();
            const auto* vector = reinterpret_cast<uintptr_t* const*>(game::kTrafficLeftCars);  // begin, end
            const uintptr_t* begin = vector[0];
            const uintptr_t* end = vector[1];
            if (!begin || end < begin || static_cast<size_t>(end - begin) > kMaxTrafficCars)
                return;
            g_leftSlots.insert(begin, end);
        }

        bool Jacked(uintptr_t slot)
        {
            return game::Field<uint8_t>(reinterpret_cast<void*>(slot), game::kTrafficSlotJacked) != 0;
        }

        // The model sitting there. A pedestrian who got into a car left by its driver sits at the wheel, but the slot
        // keeps it where the passenger was
        void* SeatFrame(uintptr_t slot, int i)
        {
            if (game::Field<uint8_t>(reinterpret_cast<void*>(slot), game::kTrafficSlotNewDriver))
                return i == 0 ? game::Field<void*>(reinterpret_cast<void*>(slot), game::kTrafficSlotPassenger) : nullptr;
            return game::Field<void*>(reinterpret_cast<void*>(slot), kSeatedFrames[i]);
        }

        bool Seated(uintptr_t slot, int i)
        {
            return SeatFrame(slot, i) && !g_leftSlots.count(slot) && !Jacked(slot);
        }

        // Host: traffic cars a player took (jacked, or got into once the driver had left). The car leaves traffic
        // and lives on as an ordinary car; it keeps its entity, so every game goes on naming it the same way
        // (CarRef by entity) and the clients keep its replica. Its state is still streamed from here; whoever
        // drives it streams CarState as for any car, and replicas leave a driven car to that.
        std::unordered_set<uintptr_t> g_takenCars;

        // Host: cars the police or gangsters took from traffic, likewise: the engine makes them a new car, which carries
        // on the entity. Real AI humans sit in these.
        std::unordered_set<uintptr_t> g_aiCars;

        // Host: who sits in each car: a model of the slot's, or an AI human. Somebody new goes out as TrafficCrewMsg.
        struct Crew
        {
            void* who[kSeatedCount] = {};
            uint8_t seq = 0;
        };
        std::unordered_map<uintptr_t, Crew> g_crews;

        // Host: the pedestrian entity that got into this car a moment ago
        std::unordered_map<uintptr_t, uint16_t> g_gotBackIn;

        // Host: seats of traffic cars whose driver / passenger was shot dead (bit per seat), by car
        std::unordered_map<uintptr_t, uint8_t> g_deadSeats;

        uintptr_t SlotOfCar(const void* car)
        {
            const auto* vector = reinterpret_cast<uintptr_t* const*>(game::kTrafficCars);  // begin, end
            const uintptr_t* begin = vector[0];
            const uintptr_t* end = vector[1];
            if (!begin || end < begin || static_cast<size_t>(end - begin) > kMaxTrafficCars)
                return 0;
            for (const uintptr_t* slot = begin; slot != end; ++slot)
                if (*slot && game::Field<const void*>(reinterpret_cast<void*>(*slot), game::kTrafficSlotCar) == car)
                    return *slot;
            return 0;
        }

        using SeatDeathFn = void(__fastcall*)(void*, void*);
        SeatDeathFn g_seatDeath = nullptr;

        // A traffic driver or passenger shot dead (a frame of the car, no human): once per seat, every replica's
        // human of that seat dies in it (TrafficCarStateMsg)
        void __fastcall SeatDeathHook(void* car, void* frame)
        {
            const uintptr_t slot = IsClient() ? 0 : SlotOfCar(car);
            int seat = -1;
            for (int i = 0; slot && i < kSeatedCount; ++i)
                if (frame && SeatFrame(slot, i) == frame)
                    seat = i;
            if (seat < 0)
                return g_seatDeath(car, frame);
            uint8_t& dead = g_deadSeats[reinterpret_cast<uintptr_t>(car)];
            if (dead & (1 << seat))
                return;  // its death would play again
            g_seatDeath(car, frame);
            dead |= 1 << seat;
            entities::EntityId id = 0;
            entities::IdOf(net::EntityKind::TrafficCar, reinterpret_cast<uintptr_t>(car), id);
            LOG_IF(Traffic, "traffic car %u (%p): seat %d shot dead, car stopped %u", id, car, seat,
                game::Field<uint8_t>(car, game::kCarTrafficDriverDead));
        }

        // A client's player shot one sitting in a traffic car replica: ours dies the way a bullet would kill it
        void OnSeatHit(const net::TrafficSeatHitMsg& msg)
        {
            void* car = reinterpret_cast<void*>(entities::ObjectOf(net::EntityKind::TrafficCar, msg.entity));
            const uintptr_t slot = car ? SlotOfCar(car) : 0;
            void* frame = slot && msg.seat < kSeatedCount ? SeatFrame(slot, msg.seat) : nullptr;
            LOG_IF(Traffic, "player %u shot seat %u of traffic car %u: car %p, slot %p, frame %p", msg.id, msg.seat, msg.entity, car,
                reinterpret_cast<void*>(slot), frame);
            if (frame && Seated(slot, msg.seat))
                return SeatDeathHook(car, frame);

            // One of the police or gangsters is a human: takes the hit as such
            const auto crew = g_crews.find(reinterpret_cast<uintptr_t>(car));
            void* human = !slot && crew != g_crews.end() && msg.seat < kSeatedCount ? crew->second.who[msg.seat] : nullptr;
            if (!human || !IsTemporaryActor(human) || static_cast<MafiaSDK::C_Human*>(human)->GetInterface()->health <= 0.0f)
                return;
            combat::ApplyHit(human, msg.hit.hitType, game::ToVector(msg.hit.direction), game::ToVector(msg.hit.position),
                game::ToVector(msg.hit.normal), msg.hit.damage, players::PuppetOf(msg.id), msg.hit.bodyPart);
            LOG_IF(Traffic, "traffic car %u: seat %u hit, health %.1f", msg.entity, msg.seat,
                static_cast<MafiaSDK::C_Human*>(human)->GetInterface()->health);
        }

        bool IsPlayer(const void* human)
        {
            return human && (human == static_cast<void*>(game::LocalPlayer()) || players::PuppetOwner(human) != players::kNoPlayer);
        }

        // A player (ours, or a puppet) sits in it or is getting in or out (traffic drivers are never seat owners)
        bool PlayerAt(MafiaSDK::C_Car* car)
        {
            for (int seat = 0; seat < 4; ++seat)
                if (IsPlayer(reinterpret_cast<void*>(car->GetOwner(seat))))
                    return true;
            if (game::LocalPlayer()->GetInterface()->humanObject.carLeavingOrEntering == static_cast<void*>(car))
                return true;
            for (uint8_t id = 0; id < net::kMaxPlayers; ++id)
            {
                auto* puppet = static_cast<MafiaSDK::C_Human*>(players::PuppetOf(id));
                if (puppet && puppet->GetInterface()->carLeavingOrEntering == static_cast<void*>(car))
                    return true;
            }
            return false;
        }

        MafiaSDK::C_Car* SwapReplicaCar(MafiaSDK::C_Car* car);

        // Host: getting into a traffic car (players and puppets alike) swaps it for a full-detail copy. The copy
        // carries on the entity: the clients keep their replica and everyone keeps naming the car the same way.
        // Clients do the same to their replica: the traffic model has no passenger seats to get into.
        using SwapCarFn = MafiaSDK::C_Car*(__fastcall*)(MafiaSDK::C_Car*);
        SwapCarFn g_swapCar = nullptr;

        MafiaSDK::C_Car* __fastcall SwapCarHook(MafiaSDK::C_Car* car)
        {
            MafiaSDK::C_Car* result = g_swapCar(car);
            if (result == car && net::GetMode() == net::Mode::Client)
                return SwapReplicaCar(car);
            if (!result || result == car || net::GetMode() != net::Mode::Host)
                return result;
            const auto from = reinterpret_cast<uintptr_t>(car), to = reinterpret_cast<uintptr_t>(result);
            entities::Rebind(net::EntityKind::TrafficCar, from, to);
            g_takenCars.erase(from);
            g_takenCars.insert(to);
            g_slotOfCar.erase(from);
            LOG("traffic car %p swapped for \"%s\" %p (%s)", car, game::FrameName(result->GetInterface()->entity.frame), result,
                game::FrameModel(result->GetInterface()->entity.frame));
            return result;
        }

        // --- cars the host's AI takes from traffic: the police, gangsters; and pedestrians driving off ---

        // Every traffic slot driving a car the engine has not swapped yet
        std::vector<uintptr_t> UnswappedSlots()
        {
            std::vector<uintptr_t> slots;
            const auto* vector = reinterpret_cast<uintptr_t* const*>(game::kTrafficCars);  // begin, end
            const uintptr_t* begin = vector[0];
            const uintptr_t* end = vector[1];
            if (!begin || end < begin || static_cast<size_t>(end - begin) > kMaxTrafficCars)
                return slots;
            for (const uintptr_t* slot = begin; slot != end; ++slot)
                if (*slot && !game::Field<uint8_t>(reinterpret_cast<void*>(*slot), game::kTrafficSlotSwapped))
                    slots.push_back(*slot);
            return slots;
        }

        void AiTookCar(const char* who, uintptr_t slot, MafiaSDK::C_Car* to)
        {
            auto* from = game::Field<MafiaSDK::C_Car*>(reinterpret_cast<void*>(slot), game::kTrafficSlotCar);
            entities::EntityId id = 0;
            entities::IdOf(net::EntityKind::TrafficCar, reinterpret_cast<uintptr_t>(from), id);
            LOG("traffic car %u (%p, %s) taken by %s: goes on as \"%s\" %p (%s)", id, from,
                game::FrameModel(from->GetInterface()->entity.frame), who, game::FrameName(to->GetInterface()->entity.frame), to,
                game::FrameModel(to->GetInterface()->entity.frame));

            const auto old = reinterpret_cast<uintptr_t>(from), now = reinterpret_cast<uintptr_t>(to);
            entities::Rebind(net::EntityKind::TrafficCar, old, now);
            g_slotOfCar.erase(old);
            g_takenCars.erase(old);
            g_deadSeats.erase(old);
            // Whom it had: the police or gangsters in it are seen as new ones
            const auto crew = g_crews.find(old);
            if (crew != g_crews.end())
            {
                g_crews[now] = crew->second;
                g_crews.erase(old);
            }
            g_aiCars.insert(now);
        }

        using TakePoliceFn = void(__fastcall*)(void*, void*, int, int, void*, float);
        TakePoliceFn g_takePolice = nullptr;

        void __fastcall TakePoliceHook(void* around, void* out, int count, int ahead, void* only, float distance2)
        {
            const auto taken = [out] {
                const auto begin = game::Field<uintptr_t*>(out, 4);
                return begin ? static_cast<size_t>(game::Field<uintptr_t*>(out, 8) - begin) : 0;
            };
            const std::vector<uintptr_t> slots = UnswappedSlots();
            size_t next = taken();
            g_takePolice(around, out, count, ahead, only, distance2);
            // It goes through the slots from the last one, and adds a car for each it takes
            for (auto slot = slots.rbegin(); slot != slots.rend() && next < taken(); ++slot)
                if (game::Field<uint8_t>(reinterpret_cast<void*>(*slot), game::kTrafficSlotSwapped))
                    AiTookCar("the police", *slot, reinterpret_cast<MafiaSDK::C_Car*>(game::Field<uintptr_t*>(out, 4)[next++]));
        }

        using TakeGangstersFn = void(__fastcall*)(void*, void*);
        TakeGangstersFn g_takeGangsters = nullptr;

        void __fastcall TakeGangstersHook(void* car, void* attacker)
        {
            const size_t before = game::TemporaryActorCount();
            const uintptr_t slot = SlotOfCar(car);
            g_takeGangsters(car, attacker);
            if (!slot || !game::Field<uint8_t>(reinterpret_cast<void*>(slot), game::kTrafficSlotSwapped))
                return;
            // The car it became is among the actors made meanwhile
            uintptr_t* actors = nullptr;
            const size_t after = game::TemporaryActors(actors);
            for (size_t i = before; i < after; ++i)
                if (game::IsActorOfType(actors[i], game::kActorCar))
                    return AiTookCar("gangsters", slot, reinterpret_cast<MafiaSDK::C_Car*>(actors[i]));
            LOG("traffic car %p taken by gangsters: the new car was not found", car);
        }

        using ProvokeGangstersFn = void(__fastcall*)(void*, void*, float);
        ProvokeGangstersFn g_provokeGangsters = nullptr;

        // The engine only lets its own player anger them; the other players do as well
        void __fastcall ProvokeGangstersHook(void* car, void* attacker, float force)
        {
            g_provokeGangsters(car, attacker, force);
            if (IsClient() || !attacker || force <= game::kProvokeForce)
                return;
            const void* human = game::Field<int32_t>(attacker, game::kActorType) == game::kActorCar
                ? reinterpret_cast<void*>(static_cast<MafiaSDK::C_Car*>(attacker)->GetOwner(game::kDriverSeat)) : attacker;
            const uint8_t player = players::PuppetOwner(human);
            auto* slot = reinterpret_cast<void*>(SlotOfCar(car));
            if (player == players::kNoPlayer || !slot || !game::Field<uint8_t>(slot, game::kTrafficSlotGangsters)
                || game::Field<uint8_t>(slot, game::kTrafficSlotSwapped))
                return;
            LOG_IF(Traffic, "player %u angers the gangsters in car %p", player, car);
            TakeGangstersHook(car, attacker);
        }

        using GetBackInFn = int(__fastcall*)(void*, void*);
        GetBackInFn g_getBackIn = nullptr;

        int __fastcall GetBackInHook(void* model, void* car)
        {
            const int result = g_getBackIn(model, car);
            entities::EntityId id = 0;
            entities::IdOf(net::EntityKind::TrafficCar, reinterpret_cast<uintptr_t>(car), id);
            const uint16_t pedestrian = (result & 0xFF) && !IsClient() ? PedestrianGettingInto(car) : 0;
            if (pedestrian)
                g_gotBackIn[reinterpret_cast<uintptr_t>(car)] = pedestrian;
            LOG("traffic car %u (%p): pedestrian %u (%s) gets in to drive off: %d", id, car, pedestrian, game::FrameModel(model),
                result & 0xFF);
            return result;
        }

        // The AI human in that seat, or getting in or out there
        MafiaSDK::C_Human* CrewHuman(MafiaSDK::C_Car* car, int seat)
        {
            auto* human = reinterpret_cast<MafiaSDK::C_Human*>(car->GetOwner(seat));
            if (!human || IsPlayer(human) || game::Field<int32_t>(human, game::kActorType) != game::kActorEnemy)
                return nullptr;
            const auto* data = human->GetInterface();
            return data->playersCar == static_cast<void*>(car) || data->carLeavingOrEntering == static_cast<void*>(car) ? human : nullptr;
        }

        const char* CrewModel(uintptr_t object, void* who)
        {
            if (!who)
                return nullptr;
            const void* frame = g_slotOfCar.count(object) ? who : static_cast<MafiaSDK::C_Human*>(who)->GetInterface()->entity.frame;
            const char* model = frame ? game::FrameModel(frame) : nullptr;
            return model ? game::WithoutDirectory(model) : nullptr;
        }

        // Who sits in the car now, against the last tick: somebody new is announced, an AI human who got out
        // goes on as an entity of its own
        void TrackCrew(uintptr_t object)
        {
            auto* car = reinterpret_cast<MafiaSDK::C_Car*>(object);
            const auto [it, added] = g_crews.try_emplace(object);
            Crew& crew = it->second;
            const auto slot = g_slotOfCar.find(object);
            entities::EntityId id = 0;
            const bool known = entities::IdOf(net::EntityKind::TrafficCar, object, id);

            net::TrafficCrewMsg msg;
            for (int i = 0; i < kSeatedCount; ++i)
            {
                void* who = nullptr;
                if (slot != g_slotOfCar.end())
                    who = Seated(slot->second, i) ? SeatFrame(slot->second, i) : nullptr;
                else if (g_aiCars.count(object))
                    who = CrewHuman(car, i);
                void* before = crew.who[i];
                // Getting out frees the seat at once, but the human is the car's until its animation ends
                if (!who && before && slot == g_slotOfCar.end() && IsTemporaryActor(before)
                    && static_cast<MafiaSDK::C_Human*>(before)->GetInterface()->carLeavingOrEntering == static_cast<void*>(car))
                    who = before;
                crew.who[i] = who;
                if (who && who != before)
                    msg.changed |= 1 << i;
                if (!who && before && known && IsTemporaryActor(before))
                {
                    const auto* human = static_cast<MafiaSDK::C_Human*>(before)->GetInterface();
                    LOG_IF(Traffic, "traffic car %u: seat %d empty, its human's car %p/%p of %p", id, i, human->playersCar,
                        human->carLeavingOrEntering, car);
                    if (human->playersCar != static_cast<void*>(car))  // else over to another seat
                        AdoptCrewHuman(before, id, i);
                }
            }
            if (!msg.changed)
                return;

            const auto pedestrian = g_gotBackIn.find(object);
            if (pedestrian != g_gotBackIn.end())
            {
                msg.fromKind = net::EntityKind::Pedestrian;
                msg.from = pedestrian->second;
                msg.getsIn = 1;
                g_gotBackIn.erase(pedestrian);
            }
            for (int i = 0; i < kSeatedCount; ++i)
            {
                if (const char* model = CrewModel(object, crew.who[i]))
                    strncpy(msg.seated[i], model, net::kCarNameLength - 1);
                entities::EntityId from = 0;
                if (!(msg.changed & (1 << i)) || slot != g_slotOfCar.end()
                    || !entities::IdOf(net::EntityKind::AiHuman, reinterpret_cast<uintptr_t>(crew.who[i]), from))
                    continue;
                // One message names one; a second one getting in this very tick appears in its seat
                if (!msg.from)
                {
                    msg.fromKind = net::EntityKind::AiHuman;
                    msg.from = from;
                    msg.fromSeat = static_cast<uint8_t>(i);
                    msg.getsIn = !static_cast<MafiaSDK::C_Human*>(crew.who[i])->GetInterface()->playersCar;
                }
                ForgetAiHuman(crew.who[i]);
            }
            const auto dead = g_deadSeats.find(object);
            if (dead != g_deadSeats.end())
                dead->second &= ~msg.changed;
            if (added)
                return;  // the spawn tells
            msg.crew = ++crew.seq;
            if (!known)
                return;
            msg.entity = id;
            strncpy(msg.model, game::WithoutDirectory(game::FrameModel(car->GetInterface()->entity.frame)), net::kCarNameLength - 1);
            net::Send(msg);
            LOG("traffic car %u (%s): crew %u, new seats %u: \"%s\", \"%s\", from %d/%u, gets in %u", id, msg.model, msg.crew,
                msg.changed, msg.seated[0], msg.seated[1], static_cast<int>(msg.fromKind), msg.from, msg.getsIn);
        }

        // Still there: a car out of traffic is deleted by the engine in its own time (far from the camera, nobody in it)
        bool IsAlive(uintptr_t object)
        {
            return reinterpret_cast<bool(__fastcall*)(uintptr_t)>(game::kIsGlobalActor)(object);
        }

        bool FrameOn(uintptr_t object)
        {
            const void* frame = reinterpret_cast<MafiaSDK::C_Car*>(object)->GetInterface()->entity.frame;
            return frame && (game::Field<uint32_t>(frame, game::kFrameFlags) & 1);
        }

        // Host: the cars of the slots the traffic AI drives right now, and those players or the AI took from it
        void EnumerateCars(std::vector<entities::NativeObject>& out)
        {
            g_slotOfCar.clear();
            CollectLeftSlots();
            const auto* vector = reinterpret_cast<uintptr_t* const*>(game::kTrafficCars);  // begin, end
            const uintptr_t* begin = vector[0];
            const uintptr_t* end = vector[1];
            if (!begin || end < begin || static_cast<size_t>(end - begin) > kMaxTrafficCars)
                begin = end = nullptr;
            for (const uintptr_t* slot = begin; slot != end; ++slot)
            {
                // A swapped car stands hidden until its slot is retired: the car a player got into is its entity now
                if (!*slot || !game::Field<uint8_t>(reinterpret_cast<void*>(*slot), game::kTrafficSlotActive)
                    || game::Field<uint8_t>(reinterpret_cast<void*>(*slot), game::kTrafficSlotSwapped))
                    continue;
                auto* car = game::Field<MafiaSDK::C_Car*>(reinterpret_cast<void*>(*slot), game::kTrafficSlotCar);
                if (!car)
                    continue;
                const auto object = reinterpret_cast<uintptr_t>(car);
                out.push_back({object, car->GetInterface()->vehicle_interface.position});
                g_slotOfCar[object] = *slot;

                // The slot record is freed once the car leaves traffic: the hand-over is seen while it is still here
                const bool taken = Jacked(*slot) || PlayerAt(car);
                if (taken && g_takenCars.insert(object).second)
                    LOG("traffic car %p (%s) taken by a player%s", car, game::FrameModel(car->GetInterface()->entity.frame),
                        Jacked(*slot) ? ", jacked" : "");
                else if (!taken && g_takenCars.erase(object))
                    LOG("traffic car %p is traffic again", car);  // a new traffic car where a taken one was
            }
            std::unordered_set<uintptr_t> outside = g_takenCars;
            outside.insert(g_aiCars.begin(), g_aiCars.end());
            for (const uintptr_t object : outside)
            {
                if (g_slotOfCar.count(object))
                    continue;  // the police's goes back into traffic after a chase
                // The police's road-block cars are hidden and used again instead of deleted
                if (!IsAlive(object) || (g_aiCars.count(object) && !FrameOn(object)))
                {
                    LOG("traffic car %p, out of traffic, is gone", reinterpret_cast<void*>(object));
                    g_takenCars.erase(object);
                    g_aiCars.erase(object);
                    continue;
                }
                auto* car = reinterpret_cast<MafiaSDK::C_Car*>(object);
                if (g_aiCars.count(object) && PlayerAt(car) && g_takenCars.insert(object).second)
                    LOG("traffic car %p taken by a player from the AI", car);
                out.push_back({object, car->GetInterface()->vehicle_interface.position});
            }

            std::unordered_set<uintptr_t> present;
            for (const entities::NativeObject& native : out)
            {
                present.insert(native.object);
                TrackCrew(native.object);
            }
            for (auto it = g_crews.begin(); it != g_crews.end();)
                it = present.count(it->first) ? std::next(it) : g_crews.erase(it);
            g_gotBackIn.clear();
            // A pooled car back in traffic later has a new crew
            for (auto it = g_deadSeats.begin(); it != g_deadSeats.end();)
                it = g_slotOfCar.count(it->first) || g_takenCars.count(it->first) ? std::next(it) : g_deadSeats.erase(it);
        }

        bool DescribeCar(uintptr_t object, net::EntitySpawnMsg& spawn)
        {
            auto* car = reinterpret_cast<MafiaSDK::C_Car*>(object);
            const char* model = game::FrameModel(car->GetInterface()->entity.frame);
            if (!model)
                return false;
            strncpy(spawn.model, game::WithoutDirectory(model), net::kCarNameLength - 1);
            vehicles::CaptureMotion(car, spawn.motion);

            // Its driver and passenger are models the slot links into the car, not seated humans (the AI's cars: humans)
            const auto crew = g_crews.find(object);
            if (crew == g_crews.end())
                return true;
            spawn.crew = crew->second.seq;
            for (int i = 0; i < kSeatedCount; ++i)
                if (const char* seated = CrewModel(object, crew->second.who[i]))
                    strncpy(spawn.seated[i], seated, net::kCarNameLength - 1);
            return true;
        }

        // The police and gangsters may shoot out of their car
        void SendCrewArms(const Crew* crew, entities::EntityId id, uint8_t to)
        {
            if (!crew)
                return;
            net::TrafficCrewArmsMsg msg;
            msg.to = to;
            msg.entity = id;
            msg.crew = crew->seq;
            for (int i = 0; i < kSeatedCount; ++i)
            {
                const void* human = crew->who[i];
                if (!human)
                    continue;
                const uint16_t inHand = game::Field<uint16_t>(human, game::kHumanItemInHand);
                msg.seats[i].weapon = inHand < 256 ? static_cast<uint8_t>(inHand) : 0;
                msg.seats[i].aiming = game::Field<uint8_t>(human, game::kHumanAiming);
                msg.seats[i].target = game::ToNet(game::Field<S_vector>(human, game::kHumanShotTarget));
            }
            net::Send(msg);
        }

        void SendCarState(uintptr_t object, entities::EntityId id, uint8_t to)
        {
            net::TrafficCarStateMsg state;
            state.to = to;
            state.entity = id;
            vehicles::CaptureMotion(reinterpret_cast<MafiaSDK::C_Car*>(object), state.motion);
            const auto slot = g_slotOfCar.find(object);
            const auto crew = g_crews.find(object);
            for (int i = 0; i < kSeatedCount && crew != g_crews.end(); ++i)
            {
                state.crew = crew->second.seq;
                if (!crew->second.who[i])
                    continue;
                state.seated |= 1 << i;
                if (slot != g_slotOfCar.end())
                    continue;
                auto* car = reinterpret_cast<MafiaSDK::C_Car*>(object);
                const auto* human = static_cast<MafiaSDK::C_Human*>(crew->second.who[i])->GetInterface();
                if (human->health <= 0.0f)
                    state.seated |= 1 << (kDeadShift + i);
                // Getting out it has left the seat already (getting in, it has it). One a player pulls out is thrown by
                // that player's puppet there.
                else if (human->carLeavingOrEntering && reinterpret_cast<void*>(car->GetOwner(i)) != crew->second.who[i] && !PlayerAt(car))
                    state.seated |= i == 0 ? kGettingOut : kPassengerGettingOut;
            }
            if (g_aiCars.count(object) && slot == g_slotOfCar.end())
                state.seated |= kAiCar;
            if (slot != g_slotOfCar.end() && game::Field<uint8_t>(reinterpret_cast<void*>(slot->second), game::kTrafficSlotGettingOut))
                state.seated |= kGettingOut;
            if (g_takenCars.count(object))
                state.seated |= kTaken;
            const auto dead = g_deadSeats.find(object);
            if (dead != g_deadSeats.end())
                state.seated |= dead->second << kDeadShift;
            net::Send(state);
            if (state.seated & kAiCar)
                SendCrewArms(crew != g_crews.end() ? &crew->second : nullptr, id, to);
        }

        // Client: drivers of ours who got out of a replica: deleted once they are out (deleting one still getting out
        // would leave it registered in the seat)
        struct Leaving
        {
            MafiaSDK::C_Human* human;
            DWORD since;
            DWORD keepMs;  // a thrown driver stays a while, until the host's AI human it stands for is spawned
            uint16_t car;  // the replica it left
            int seat;
        };
        std::vector<Leaving> g_leaving;
        constexpr DWORD kMaxLeavingMs = 5000;
        constexpr DWORD kThrownKeepMs = 30000;

        void DeleteWhenOut(MafiaSDK::C_Human* human, DWORD keepMs = 0, uint16_t car = 0, int seat = -1)
        {
            g_leaving.push_back({human, GetTickCount(), keepMs, car, seat});
        }

        void DeleteThoseOut()
        {
            const DWORD now = GetTickCount();
            for (auto it = g_leaving.begin(); it != g_leaving.end();)
            {
                const auto* human = it->human->GetInterface();
                if (((human->playersCar || human->carLeavingOrEntering) && now - it->since < kMaxLeavingMs)
                    || now - it->since < it->keepMs)
                {
                    ++it;
                    continue;
                }
                game::DeleteHuman(it->human);
                it = g_leaving.erase(it);
            }
        }

        struct CarReplica
        {
            MafiaSDK::C_Car* car = nullptr;
            net::CarMotion motion;
            DWORD receivedAt = 0;
            MafiaSDK::C_Human* seated[kSeatedCount] = {};  // humans of ours in its seats 0 and 1
            bool dead[kSeatedCount] = {};                   // ...that died there with the host's
            DWORD deadAt[kSeatedCount] = {};                // diagnostics: what it plays after
            int deadLogs[kSeatedCount] = {};
            DWORD getInBy[kSeatedCount] = {};  // plays getting in: by then it sits there, 0: does not
            uint8_t crew = 0;                  // TrafficCrewMsg::crew of the ones seated
            net::TrafficCrewArmsMsg arms;      // what they hold, once hasArms
            bool hasArms = false;
        };
        constexpr DWORD kMaxGetInMs = 5000;

        // The host's driver / passenger was shot dead in its seat: ours dies there by a bullet, the engine's death
        // in a car (C_Human::Hit goes to 0x578290 for one seated)
        void KillSeated(CarReplica& replica, int seat, uint16_t entity)
        {
            MafiaSDK::C_Human* human = replica.seated[seat];
            replica.dead[seat] = true;
            replica.deadAt[seat] = GetTickCount();
            const S_vector forward = game::Normalized(game::ToVector(replica.motion.forward));
            S_vector position = human->GetInterface()->entity.position;
            position.y += 1.0f;
            const S_vector direction = {-forward.x, -forward.y, -forward.z};  // from the front, through the windscreen
            const int result = combat::ReplayHit(human, true, kHitTypeBullet, direction, position, forward, 100.0f, kSeatedBodyPart);
            // ...and plays the host's death anim over the one the engine picked
            reinterpret_cast<int(__fastcall*)(void*, void*, const char*, int, int)>(game::kHumanPlayAnim)(
                human, nullptr, reinterpret_cast<const char*>(game::kTrafficSeatDeathAnim), 0, 0);
            LOG_IF(Traffic, "traffic car %u: our seat %d dies with the host's (result %d, health %.1f, anim %u, in car %d)", entity,
                seat, result, human->GetInterface()->health, human->GetInterface()->animState, human->GetInterface()->playersCar != nullptr);
        }

        void* SpawnCarReplica(entities::EntityId id, const net::EntitySpawnMsg& spawn)
        {
            char name[32];
            sprintf(name, "traffic#%u", id);
            MafiaSDK::C_Car* car = vehicles::CreateCar(spawn.model, name, game::ToVector(spawn.motion.position));
            if (!car)
                return nullptr;
            auto* replica = new CarReplica{car, spawn.motion, GetTickCount()};
            replica->crew = spawn.crew;
            vehicles::Teleport(car, spawn.motion);

            // Here the driver is a human sitting at the wheel, the way puppets drive
            for (int i = 0; i < kSeatedCount; ++i)
            {
                if (!spawn.seated[i][0])
                    continue;
                char humanName[40];
                sprintf(humanName, "traffic#%u.%d", id, i);
                if (MafiaSDK::C_Human* human = game::CreateHuman(spawn.seated[i], humanName, game::ToVector(spawn.motion.position)))
                {
                    human->Intern_UseCar(car, i);
                    replica->seated[i] = human;
                }
                else
                    LOG("cannot load traffic driver model %s", spawn.seated[i]);
            }
            net::CarRef ref;
            ref.owner = net::kHostId;
            ref.kind = net::EntityKind::TrafficCar;
            ref.entity = id;
            strncpy(ref.model, spawn.model, net::kCarNameLength - 1);
            vehicles::AskForDamage(ref);
            LOG_IF(Traffic, "traffic car %u appears: %s", id, spawn.model);
            return replica;
        }

        // Someone else than our own traffic driver and passenger sits in it
        bool Occupied(const CarReplica& replica)
        {
            for (int seat = 0; seat < 4; ++seat)
            {
                const auto occupant = reinterpret_cast<void*>(replica.car->GetOwner(seat));
                if (occupant && (seat >= kSeatedCount || occupant != replica.seated[seat]))
                    return true;
            }
            return false;
        }

        void DestroyCarReplica(void* handle, bool actorsAlive)
        {
            auto* replica = static_cast<CarReplica*>(handle);
            if (actorsAlive)
            {
                LOG_IF(Traffic, "%s disappears (%s)", game::FrameName(replica->car->GetInterface()->entity.frame),
                    game::FrameModel(replica->car->GetInterface()->entity.frame));
                for (MafiaSDK::C_Human* human : replica->seated)
                    if (human)
                        game::DeleteHuman(human);
                // Someone sitting in it here: puppets get out, our player keeps it until they do
                if (Occupied(*replica))
                {
                    LOG("traffic car replica \"%s\" left behind, someone sits in it", game::FrameName(replica->car->GetInterface()->entity.frame));
                    vehicles::LeaveBehind(replica->car);
                }
                else
                    vehicles::DeleteCar(replica->car);
            }
            delete replica;
        }

        std::vector<MafiaSDK::C_Car*> g_swappedOut;

        // The full-detail model of a traffic one: "chev12.i3d" -> "chev02.i3d" (the engine builds "%s0%d.i3d"
        // from the car's base name and variant, 0x4BA300)
        bool FullDetailModel(const char* model, char (&out)[net::kCarNameLength])
        {
            const char* dot = model ? strrchr(model, '.') : nullptr;
            if (!dot || dot - model < 3 || dot[-2] != '1' || !isdigit(static_cast<unsigned char>(dot[-1]))
                || strlen(model) >= sizeof(out))
                return false;
            strcpy(out, model);
            out[dot - model - 2] = '0';
            return true;
        }

        MafiaSDK::C_Car* ReplaceCar(CarReplica& replica, entities::EntityId id, const char* model);

        // Client: the first one getting into a replica gets into a full-detail copy instead, as on the host
        MafiaSDK::C_Car* SwapReplicaCar(MafiaSDK::C_Car* car)
        {
            CarReplica* replica = nullptr;
            entities::EntityId id = 0;
            entities::ForEachReplica(net::EntityKind::TrafficCar, [&](entities::EntityId each, void* handle) {
                if (static_cast<CarReplica*>(handle)->car == car)
                    replica = static_cast<CarReplica*>(handle), id = each;
            });
            char model[net::kCarNameLength];
            if (!replica || Occupied(*replica)
                || !FullDetailModel(game::WithoutDirectory(game::FrameModel(car->GetInterface()->entity.frame)), model))
                return car;
            return ReplaceCar(*replica, id, model);
        }

        // Another model for a replica nobody but our traffic driver and passenger sits in; those two are gone with
        // the old one. Returns the replica's car, the old one when the model does not load.
        MafiaSDK::C_Car* ReplaceCar(CarReplica& replica, entities::EntityId id, const char* model)
        {
            MafiaSDK::C_Car* car = replica.car;
            char name[32];
            sprintf(name, "traffic#%u", id);
            MafiaSDK::C_Car* swapped = vehicles::CreateCar(model, name, car->GetInterface()->vehicle_interface.position);
            if (!swapped)
            {
                LOG("traffic car %u: cannot load %s", id, model);
                return car;
            }
            net::CarMotion motion;
            vehicles::CaptureMotion(car, motion);
            vehicles::Teleport(swapped, motion);
            for (MafiaSDK::C_Human*& human : replica.seated)  // gone from the host's car as well
                if (human)
                    game::DeleteHuman(human), human = nullptr;
            // Use_Actor may still hold the old one: out of the way now, deleted next frame
            motion.position.y -= 500.0f;
            vehicles::Teleport(car, motion);
            g_swappedOut.push_back(car);
            replica.car = swapped;
            LOG("traffic car %u swapped for %s", id, model);
            return swapped;
        }

        uintptr_t CarOfReplica(void* handle)
        {
            return reinterpret_cast<uintptr_t>(static_cast<CarReplica*>(handle)->car);
        }

        // A player drives it here (us, or a puppet following its owner's CarState): the host's stream is not for it
        bool DrivenByPlayer(const CarReplica& replica)
        {
            const auto driver = reinterpret_cast<void*>(replica.car->GetOwner(game::kDriverSeat));
            return driver && driver != replica.seated[0];
        }

        void UseCar(MafiaSDK::C_Human* human, MafiaSDK::C_Car* car, int action, int seat)
        {
            reinterpret_cast<bool(__fastcall*)(void*, void*, void*, int, int, int)>(game::kHumanUseActor)(
                human, nullptr, car, action, seat, 0);
        }

        // Somebody new sits in the host's car: here as well, before the states that count them arrive
        void OnCrew(const net::TrafficCrewMsg& msg)
        {
            auto* replica = static_cast<CarReplica*>(entities::FindReplica(net::EntityKind::TrafficCar, msg.entity));
            if (!replica)
                return;
            replica->crew = msg.crew;
            uint8_t changed = msg.changed;
            char model[net::kCarNameLength];
            // The police and gangsters drive the full-detail one
            if (!Occupied(*replica)
                && FullDetailModel(game::WithoutDirectory(game::FrameModel(replica->car->GetInterface()->entity.frame)), model)
                && _strnicmp(model, msg.model, net::kCarNameLength) == 0)
            {
                MafiaSDK::C_Car* old = replica->car;
                if (ReplaceCar(*replica, msg.entity, model) != old)
                    changed = (1 << kSeatedCount) - 1;
            }

            for (int i = 0; i < kSeatedCount; ++i)
            {
                if (!(changed & (1 << i)))
                    continue;
                if (MafiaSDK::C_Human* before = replica->seated[i])
                {
                    if (before->GetInterface()->carLeavingOrEntering)
                        DeleteWhenOut(before);
                    else
                        game::DeleteHuman(before);
                }
                replica->seated[i] = nullptr;
                replica->dead[i] = false;
                replica->deadAt[i] = 0;
                replica->deadLogs[i] = 0;
                replica->getInBy[i] = 0;
                if (!msg.seated[i][0] || replica->car->GetOwner(i))
                    continue;  // a player here was faster: the host's state puts it right

                MafiaSDK::C_Human* human = nullptr;
                const bool wasEntity = msg.from && msg.fromSeat == i;
                if (wasEntity)
                    human = msg.fromKind == net::EntityKind::Pedestrian ? TakePedestrianHuman(msg.from) : TakeAiHuman(msg.from);
                const bool ours = human != nullptr;
                char name[40];
                sprintf(name, "traffic#%u.%d", msg.entity, i);
                if (!human)
                    human = game::CreateHuman(msg.seated[i], name, replica->car->GetInterface()->vehicle_interface.position);
                if (!human)
                {
                    LOG("cannot load traffic driver model %s", msg.seated[i]);
                    continue;
                }
                // Walks in from where it stands, as on the host; that may swap the car for its full-detail one
                if (ours && msg.getsIn)
                    UseCar(human, replica->car, game::kActionGetIn, i);
                if (human->GetInterface()->carLeavingOrEntering)
                    replica->getInBy[i] = GetTickCount() + kMaxGetInMs;
                else
                    human->Intern_UseCar(replica->car, i);
                replica->seated[i] = human;
                LOG_IF(Traffic, "traffic car %u: seat %d has %s now (crew %u, was entity %d/%u: %s, %s)", msg.entity, i, msg.seated[i],
                    msg.crew, static_cast<int>(msg.fromKind), wasEntity ? msg.from : 0, ours ? "ours" : "new",
                    replica->getInBy[i] ? "gets in" : "sits");
            }
        }

        // Those getting in who have not made it in time are put into the seat
        void FinishGettingIn(CarReplica& replica, entities::EntityId id, DWORD now)
        {
            for (int i = 0; i < kSeatedCount; ++i)
            {
                MafiaSDK::C_Human* human = replica.seated[i];
                if (!replica.getInBy[i])
                    continue;
                if (!human || human->GetInterface()->playersCar)
                {
                    replica.getInBy[i] = 0;
                    continue;
                }
                if (now < replica.getInBy[i] && human->GetInterface()->carLeavingOrEntering)
                    continue;
                replica.getInBy[i] = 0;
                human->GetInterface()->carLeavingOrEntering = nullptr;
                human->Intern_UseCar(replica.car, i);
                LOG_IF(Traffic, "traffic car %u: seat %d did not get in by itself, put there", id, i);
            }
        }

        void OnCarState(const net::TrafficCarStateMsg& state)
        {
            auto* replica = static_cast<CarReplica*>(entities::FindReplica(net::EntityKind::TrafficCar, state.entity));
            if (!replica)
                return;
            replica->motion = state.motion;
            replica->receivedAt = GetTickCount();

            if (state.crew != replica->crew)
                return;  // about others than the ones sitting here

            // The host's driver gets out: ours does as well, with the native get-out of a car seat (the host's
            // plays the traffic driver's own one). The police and gangsters are out by the time their seat is empty.
            const bool aiCar = (state.seated & kAiCar) != 0;
            const auto sits = [](const MafiaSDK::C_Human_Interface* human) { return human->playersCar && !human->carLeavingOrEntering; };
            for (int i = 0; i < kSeatedCount; ++i)
            {
                MafiaSDK::C_Human* human = replica->seated[i];
                const bool leaves = (state.seated & (i == 0 ? kGettingOut : kPassengerGettingOut))
                    || (aiCar && !(state.seated & kTaken) && !(state.seated & (1 << i)));
                if (!human || !leaves || replica->dead[i] || !sits(human->GetInterface()))
                    continue;
                // With the gun out it would leave in the drive-by pose, as puppets do (HolsterPuppet)
                human->GetInterface()->isAiming = false;
                if (arms::HeldBy(human))
                    arms::Equip(human, 0);
                UseCar(human, replica->car, game::kActionGetOut, i);
                LOG_IF(Traffic, "traffic car %u: %s gets out", state.entity, i == 0 ? "the driver" : "the passenger");
            }

            for (int i = 0; i < kSeatedCount; ++i)
                if (replica->seated[i] && !replica->dead[i] && !replica->getInBy[i] && (state.seated & (1 << (kDeadShift + i))))
                    KillSeated(*replica, i, state.entity);

            // The host's driver got out: there it is a pedestrian now (with its own replica), here ours goes.
            // Thrown out by a jacker, or one of the police or gangsters, it is a human of the host's: ours stays a while
            // where it is, to be that one.
            for (int i = 0; i < kSeatedCount; ++i)
            {
                if (replica->seated[i] && !(state.seated & (1 << i)))
                {
                    DeleteWhenOut(replica->seated[i], (state.seated & (kTaken | kAiCar)) ? kThrownKeepMs : 0, state.entity, i);
                    replica->seated[i] = nullptr;
                    LOG_IF(Traffic, "traffic car %u: seat %d left", state.entity, i);
                }
            }
        }

        void OnCrewArms(const net::TrafficCrewArmsMsg& msg)
        {
            auto* replica = static_cast<CarReplica*>(entities::FindReplica(net::EntityKind::TrafficCar, msg.entity));
            if (!replica || msg.crew != replica->crew)
                return;
            replica->arms = msg;
            replica->hasArms = true;
        }

        // The police and gangsters aiming out of their car: the engine raises and turns the arm itself. The weapon only
        // comes out for that, as with puppets.
        void FollowCrewArms(CarReplica& replica)
        {
            for (int i = 0; i < kSeatedCount && replica.hasArms && replica.arms.crew == replica.crew; ++i)
            {
                MafiaSDK::C_Human* human = replica.seated[i];
                if (!human || replica.dead[i] || replica.getInBy[i] || !human->GetInterface()->playersCar
                    || human->GetInterface()->carLeavingOrEntering)
                    continue;
                const auto& seat = replica.arms.seats[i];
                const uint8_t weapon = seat.aiming ? seat.weapon : 0;
                if (arms::HeldBy(human) != weapon)
                    arms::Equip(human, weapon);
                human->GetInterface()->isAiming = seat.aiming != 0;
                if (seat.aiming)
                    game::Field<S_vector>(human, game::kHumanShotTarget) = game::ToVector(seat.target);
            }
        }

        bool Init()
        {
            entities::RegisterKind(net::EntityKind::TrafficCar,
                {EnumerateCars, DescribeCar, SendCarState, SpawnCarReplica, DestroyCarReplica, CarOfReplica});
            net::On<net::TrafficCarStateMsg>(OnCarState);
            net::On<net::TrafficCrewMsg>(OnCrew);
            net::On<net::TrafficCrewArmsMsg>(OnCrewArms);
            net::On<net::TrafficSeatHitMsg>(OnSeatHit);
            return game::Hook(game::kTrafficCarAI, &TrafficCarAIHook, &g_trafficCarAI)
                && game::Hook(game::kPedestrianGeneratorAI, &PedestrianGeneratorAIHook, &g_pedestrianGeneratorAI)
                && game::Hook(game::kTrafficPlaceCar, &PlaceCarHook, &g_placeCar)
                && game::Hook(game::kTrafficRetireCar, &RetireCarHook, &g_retireCar)
                && game::Hook(game::kTrafficSwapCar, &SwapCarHook, &g_swapCar)
                && game::Hook(game::kTrafficTakePolice, &TakePoliceHook, &g_takePolice)
                && game::Hook(game::kTrafficTakeGangsters, &TakeGangstersHook, &g_takeGangsters)
                && game::Hook(game::kTrafficProvokeGangsters, &ProvokeGangstersHook, &g_provokeGangsters)
                && game::Hook(game::kTrafficGetBackIn, &GetBackInHook, &g_getBackIn)
                && game::Hook(game::kPedestrianTick, &PedestrianTickHook, &g_pedestrianTick)
                && game::Hook(game::kTrafficCarGameInit, &TrafficCarGameInitHook, &g_trafficCarGameInit)
                && game::Hook(game::kPedestrianGeneratorGameInit, &PedestrianGameInitHook, &g_pedestrianGameInit)
                && game::Hook(game::kPedestrianGeneratorLoadState, &GeneratorLoadStateHook, &g_generatorLoadState)
                && game::Hook(game::kTrafficSeatDeath, &SeatDeathHook, &g_seatDeath)
                && game::Hook(game::kPedestrianProxyCollision, &PedestrianCollisionHook, &g_pedestrianCollision);
        }

        DWORD g_lastPositionLog = 0;

        void Tick(float dt)
        {
            ++g_gameFrame;
            DeleteThoseOut();
            for (MafiaSDK::C_Car* car : g_swappedOut)
                vehicles::DeleteCar(car);
            g_swappedOut.clear();
            const DWORD now = GetTickCount();
            const bool logPositions = log::Enabled(log::Category::Traffic) && now - g_lastPositionLog >= 1000;
            if (logPositions)
                g_lastPositionLog = now;
            entities::ForEachReplica(net::EntityKind::TrafficCar, [&](entities::EntityId id, void* handle) {
                auto* replica = static_cast<CarReplica*>(handle);
                FinishGettingIn(*replica, id, now);
                FollowCrewArms(*replica);
                // Diagnostics: does something replace the host's death anim on our dead driver (seen when we killed it)
                for (int i = 0; i < kSeatedCount; ++i)
                {
                    constexpr DWORD kLogAt[] = {300, 1000, 2500};
                    MafiaSDK::C_Human* human = replica->seated[i];
                    if (!human || !replica->deadAt[i] || replica->deadLogs[i] >= 3 || now - replica->deadAt[i] < kLogAt[replica->deadLogs[i]])
                        continue;
                    ++replica->deadLogs[i];
                    LOG_IF(Traffic, "traffic car %u: dead seat %d after %u ms: anim %u, action %d, wanted %d, in car %d", id, i,
                        now - replica->deadAt[i], human->GetInterface()->animState, game::Field<int32_t>(human, game::kHumanAction),
                        game::Field<int32_t>(human, game::kHumanActionWanted), human->GetInterface()->playersCar != nullptr);
                }
                if (DrivenByPlayer(*replica))
                    return;
                vehicles::ApplyMotion(replica->car, replica->motion, (now - replica->receivedAt) / 1000.0f, dt,
                    vehicles::Follow::Frame);
                if (logPositions)
                {
                    const S_vector& at = replica->car->GetInterface()->vehicle_interface.position;
                    auto* frame = replica->car->GetInterface()->entity.frame;
                    const S_vector seen = frame ? frame->GetInterface()->position : S_vector{};
                    LOG("replica %u at (%.1f, %.1f, %.1f) model at (%.1f, %.1f, %.1f) stream (%.1f, %.1f, %.1f) %u ms old", id,
                        at.x, at.y, at.z, seen.x, seen.y, seen.z, replica->motion.position.x, replica->motion.position.y,
                        replica->motion.position.z, now - replica->receivedAt);
                }
            });
        }
    }

    namespace
    {
        void OnMissionLoaded()
        {
            g_leaving.clear();  // gone with the mission's actors
            g_swappedOut.clear();
            g_takenCars.clear();
            g_aiCars.clear();
            g_crews.clear();
            g_gotBackIn.clear();
            g_deadSeats.clear();
        }
    }

    bool SeatedReplicaHit(void* human, bool ours, int hitType, const S_vector* direction, const S_vector* position,
        const S_vector* normal, float damage, unsigned long bodyPart)
    {
        if (!IsClient() || !human)
            return false;
        bool found = false;
        entities::ForEachReplica(net::EntityKind::TrafficCar, [&](entities::EntityId id, void* handle) {
            auto* replica = static_cast<CarReplica*>(handle);
            for (int i = 0; i < kSeatedCount && !found; ++i)
            {
                if (replica->seated[i] != human)
                    continue;
                found = true;
                if (!ours || replica->dead[i])
                    return;
                net::TrafficSeatHitMsg msg;
                msg.entity = id;
                msg.seat = static_cast<uint8_t>(i);
                msg.hit = ToAiHit(hitType, direction, position, normal, damage, bodyPart);
                net::Send(msg);
                LOG_IF(Traffic, "we shot seat %d of traffic car %u: type %d, part %lu, damage %.1f", i, id, hitType, bodyPart, damage);
            }
        });
        return found;
    }

    bool IsCarCrew(const void* human)
    {
        if (!human || net::GetMode() != net::Mode::Host)
            return false;
        for (const uintptr_t car : g_aiCars)
        {
            const auto crew = g_crews.find(car);
            for (int i = 0; i < kSeatedCount && crew != g_crews.end(); ++i)
                if (crew->second.who[i] == human)
                    return true;
        }
        return false;
    }

    MafiaSDK::C_Human* SeatedReplica(uint16_t car, int seat)
    {
        const auto* replica = static_cast<const CarReplica*>(entities::FindReplica(net::EntityKind::TrafficCar, car));
        return replica && seat >= 0 && seat < kSeatedCount ? replica->seated[seat] : nullptr;
    }

    bool SeatOf(const void* human, uint16_t& car, int& seat)
    {
        if (!human)
            return false;
        if (net::GetMode() == net::Mode::Host)
        {
            for (const uintptr_t object : g_aiCars)
            {
                const auto crew = g_crews.find(object);
                for (int i = 0; i < kSeatedCount && crew != g_crews.end(); ++i)
                    if (crew->second.who[i] == human && entities::IdOf(net::EntityKind::TrafficCar, object, car))
                    {
                        seat = i;
                        return true;
                    }
            }
            return false;
        }
        bool found = false;
        entities::ForEachReplica(net::EntityKind::TrafficCar, [&](entities::EntityId id, void* handle) {
            const auto* replica = static_cast<const CarReplica*>(handle);
            for (int i = 0; i < kSeatedCount && !found; ++i)
                if (replica->seated[i] == human)
                {
                    car = id;
                    seat = i;
                    found = true;
                }
        });
        return found;
    }

    MafiaSDK::C_Human* TakeThrownHuman(uint16_t car, int seat)
    {
        // Out or falling out only: one still sitting was not thrown here (the throw was refused)
        const auto thrown = [](MafiaSDK::C_Human* human) {
            return human && (!human->GetInterface()->playersCar || human->GetInterface()->carLeavingOrEntering);
        };
        if (auto* replica = static_cast<CarReplica*>(entities::FindReplica(net::EntityKind::TrafficCar, car)))
        {
            for (int i : {seat, 0, 1})
            {
                if (i < 0 || i >= kSeatedCount || !thrown(replica->seated[i]))
                    continue;
                MafiaSDK::C_Human* human = replica->seated[i];
                replica->seated[i] = nullptr;
                return human;
            }
        }
        for (auto it = g_leaving.begin(); it != g_leaving.end(); ++it)
        {
            if (it->car != car || !thrown(it->human))
                continue;
            MafiaSDK::C_Human* human = it->human;
            g_leaving.erase(it);
            return human;
        }
        return nullptr;
    }

    namespace
    {
        // The slot nearest to our player (or to `place`) among those with this flag set (0: any)
        uintptr_t NearestSlot(uintptr_t flag, float& distance, const S_vector* place = nullptr)
        {
            uintptr_t nearest = 0;
            S_vector camera;  // a player's own position is relative to the car while in one
            if (place)
                camera = *place;
            else if (!game::CameraPosition(camera))
                return 0;
            for (const uintptr_t slot : UnswappedSlots())
            {
                auto* car = game::Field<MafiaSDK::C_Car*>(reinterpret_cast<void*>(slot), game::kTrafficSlotCar);
                if (!car || !game::Field<uint8_t>(reinterpret_cast<void*>(slot), game::kTrafficSlotActive)
                    || (flag && !game::Field<uint8_t>(reinterpret_cast<void*>(slot), flag)))
                    continue;
                const float d = Distance2D(car->GetInterface()->vehicle_interface.position, camera);
                if (!nearest || d < distance)
                    nearest = slot, distance = d;
            }
            return nearest;
        }
    }

    void ProvokeGangsters(void* target)
    {
        float distance = 0.0f;
        uintptr_t slot = IsClient() || !game::LocalPlayer() ? 0 : NearestSlot(game::kTrafficSlotGangsters, distance);
        const bool real = slot != 0;
        // None around for minutes: a civilian car's people do
        if (!real && game::LocalPlayer() && !IsClient() && (slot = NearestSlot(0, distance)) != 0)
            game::Field<uint8_t>(reinterpret_cast<void*>(slot), game::kTrafficSlotGangsters) = 1;
        LOG("dev: gangsters provoked (%s): slot %08X, %.0f m away", real ? "real" : "civilians", slot, distance);
        if (slot)
            TakeGangstersHook(game::Field<void*>(reinterpret_cast<void*>(slot), game::kTrafficSlotCar), target);
    }

    void MakePoliceCar(const S_vector* place)
    {
        if (IsClient() || !game::LocalPlayer())
            return;
        constexpr float kPoliceReach = 45.0f;  // about as far as they take one for an arrest
        float distance = 0.0f;
        uintptr_t slot = NearestSlot(game::kTrafficSlotPolice, distance, place);
        const bool real = slot && distance < kPoliceReach;
        if (!real && (slot = NearestSlot(0, distance, place)) != 0)
            game::Field<uint8_t>(reinterpret_cast<void*>(slot), game::kTrafficSlotPolice) = 1;
        LOG("police: %s police car: slot %08X, %.0f m away", real ? "a real" : "no police near, a civilian one made a", slot, distance);
    }

    void SetDensity(float cars, float pedestrians)
    {
        g_carDensity = cars;
        g_pedestrianDensity = pedestrians;
    }

    const Module kModule = {"traffic", Init, Tick, OnMissionLoaded, nullptr};
}
