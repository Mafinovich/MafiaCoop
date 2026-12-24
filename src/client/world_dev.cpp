#include "world_dev.h"

#include <algorithm>
#include <vector>

#include "commands.h"
#include "entities/entities.h"
#include "game/engine.h"
#include "log.h"
#include "net/session.h"
#include "players/remote_players.h"
#include "players/weapon_drops.h"
#include "police.h"
#include "vehicles/car_damage.h"
#include "vehicles/car_snapshot.h"
#include "vehicles/remote_cars.h"

namespace coop::world_dev
{
    namespace
    {
        using game::Field;

        constexpr float kAround = 200.0f;  // m, of our player

        bool Shown(const void* frame) { return frame && (Field<uint32_t>(frame, game::kFrameFlags) & 1); }

        S_vector PlaceOf(const void* frame)
        {
            const auto* model = static_cast<const MafiaSDK::I3D_Frame*>(frame);
            return model ? const_cast<MafiaSDK::I3D_Frame*>(model)->GetInterface()->position : S_vector{};
        }

        S_vector FacingOf(const void* frame)
        {
            return frame ? Field<S_vector>(frame, game::kFrameMatrix + 8 * sizeof(float)) : S_vector{};
        }

        // The model's: in a car the actor's own position is the seat's
        S_vector OurPlace() { return PlaceOf(game::LocalPlayer()->GetInterface()->humanObject.entity.frame); }

        // The traffic's cars too
        std::vector<uintptr_t> ActorsOfType(int type)
        {
            std::vector<uintptr_t> found = game::ActorsOfType(type);
            if (type == game::kActorCar)
                entities::ForEachObject(net::EntityKind::TrafficCar, [&](entities::EntityId, uintptr_t object) {
                    if (std::find(found.begin(), found.end(), object) == found.end())
                        found.push_back(object);
                });
            return found;
        }

        void LogCars()
        {
            int whole = 0;
            for (const uintptr_t actor : ActorsOfType(game::kActorCar))
            {
                auto* car = reinterpret_cast<MafiaSDK::C_Car*>(actor);
                MafiaSDK::I3D_Frame* frame = car->GetInterface()->entity.frame;
                if (!Shown(frame) || game::Distance2D(PlaceOf(frame), OurPlace()) > kAround)
                    continue;
                net::CarRef ref;
                vehicles::DescribeCarRef(car, ref);
                const vehicles::DamageSummary damage = vehicles::Summarize(vehicles::SaveCar(car));
                if (!damage.Any() && ref.kind != net::EntityKind::None)
                {
                    ++whole;
                    continue;
                }
                const S_vector at = PlaceOf(frame);
                LOG("world: car %s (copy of %u, %s) frame \"%s\" at (%.1f, %.1f, %.1f) up %.2f driver %d: %d vertices moved, %d parts gone, "
                    "%d wheels gone, %d flat, %d lights gone, health %.0f, %u bytes", ref.name, ref.owner, ref.model, game::FrameName(frame), at.x, at.y, at.z,
                    car->GetInterface()->vehicle_interface.rot_up.y, car->GetOwner(game::kDriverSeat) != 0, damage.movedVertices,
                    damage.partsGone, damage.wheelsGone, damage.flatTyres, damage.lightsBroken, damage.health, static_cast<unsigned>(damage.bytes));
                LOG("world: parts of %s (copy of %u):%s", ref.name, ref.owner, car_damage::DescribeParts(car).c_str());
            }
            LOG("world: %d more traffic cars, whole", whole);
        }

        void LogDead()
        {
            for (const uintptr_t actor : ActorsOfType(game::kActorEnemy))
            {
                auto* human = reinterpret_cast<MafiaSDK::C_Human*>(actor)->GetInterface();
                if (human->health > 0.0f || !Shown(human->entity.frame))
                    continue;
                entities::EntityId id = 0;
                const char* kind = "human";
                if (entities::IdOf(net::EntityKind::AiHuman, actor, id))
                    kind = "AI human";
                else if (entities::IdOf(net::EntityKind::Pedestrian, actor, id))
                    kind = "pedestrian";
                const S_vector at = PlaceOf(human->entity.frame);
                LOG("world: dead %s %u \"%s\" at (%.1f, %.1f, %.1f) facing (%.2f, %.2f) action %d", kind, id, game::FrameName(human->entity.frame), at.x, at.y, at.z,
                    FacingOf(human->entity.frame).x, FacingOf(human->entity.frame).z,
                    Field<int32_t>(reinterpret_cast<void*>(actor), game::kHumanAction));
            }
            const auto* begin = *reinterpret_cast<uintptr_t* const*>(game::kPedestrians);
            const auto* end = *reinterpret_cast<uintptr_t* const*>(game::kPedestrians + 4);
            for (; begin && begin < end; ++begin)
            {
                const auto* element = reinterpret_cast<void*>(*begin);
                if (!element || !Field<uint8_t>(element, game::kElementActive) || Field<float>(element, game::kElementHealth) > 0.0f)
                    continue;
                entities::EntityId id = 0;
                entities::IdOf(net::EntityKind::Pedestrian, *begin, id);
                const S_vector at = PlaceOf(Field<void*>(element, game::kElementModel));
                LOG("world: dead pedestrian %u (street) at (%.1f, %.1f, %.1f) facing (%.2f, %.2f) anim %d", id, at.x, at.y, at.z,
                    FacingOf(Field<void*>(element, game::kElementModel)).x, FacingOf(Field<void*>(element, game::kElementModel)).z,
                    Field<int32_t>(element, game::kElementAnim));
            }
        }

        void LogPlayer(const char* who, int id, const void* human)
        {
            const auto* data = reinterpret_cast<MafiaSDK::C_Human*>(const_cast<void*>(human))->GetInterface();
            const S_vector at = PlaceOf(data->entity.frame);
            const void* railway = game::RailwayOf(human);
            LOG("world: player %d (%s) at (%.1f, %.1f, %.1f) health %.0f weapon %u car %p railway %p wagon %d", id, who, at.x, at.y, at.z,
                data->health, Field<uint16_t>(human, game::kHumanItemInHand), static_cast<void*>(game::CarOf(human)), railway,
                railway ? Field<int32_t>(human, game::kHumanWagon) : -1);
        }

        void LogWorld()
        {
            LOG("world: --- as player %u has it, tick %lu", net::LocalId(), GetTickCount());
            LogPlayer("we", net::LocalId(), game::LocalPlayer());
            for (uint8_t id = 0; id < net::kMaxPlayers; ++id)
                if (const void* puppet = players::PuppetOf(id))
                    LogPlayer("puppet", id, puppet);
            LogCars();
            LogDead();
            weapon_drops::LogItems();
            police::LogWanted();
            LOG("world: ---");
        }

        // Our bullets into every other part of the car (glass, doors, body), a crash into its nose, a flat tyre and a lost
        // wheel, by the engine's own calls: they go to the others as any damage
        void Dent(MafiaSDK::C_Car* car)
        {
            void* vehicle = &Field<uint8_t>(car, game::kCarVehicle);
            const auto& body = car->GetInterface()->vehicle_interface;
            const S_vector f = body.rot_forward, back = {-f.x, -f.y, -f.z};
            const auto parts = Field<uintptr_t>(vehicle, game::kVehicleParts);
            const int count = parts ? static_cast<int>((Field<uintptr_t>(vehicle, game::kVehicleParts + 4) - parts) / game::kPartSize) : 0;
            for (int i = 0; i < count; i += 2)
            {
                auto* frame = *reinterpret_cast<MafiaSDK::I3D_Frame**>(parts + i * game::kPartSize);
                const S_vector at = PlaceOf(frame);
                reinterpret_cast<bool(__thiscall*)(void*, int, const S_vector*, const S_vector*, const S_vector*, float, void*, unsigned, void*)>(
                    game::kCarHit)(car, 0, &back, &at, &f, 40.0f, game::LocalPlayer(), 0, frame);
            }
            // Below these the engine takes no notice
            const float leastCrash = Field<float>(vehicle, 0xC8), leastDamage = Field<float>(vehicle, 0x1C4);
            const S_vector nose = {body.position.x + f.x * 2.0f, body.position.y + 0.4f, body.position.z + f.z * 2.0f};
            reinterpret_cast<void(__thiscall*)(void*, const S_vector*, const S_vector*, float, float, unsigned, const S_vector*)>(
                game::kVehicleDeform)(vehicle, &nose, &back, 1.0f, leastCrash * 3.0f, 0, nullptr);
            reinterpret_cast<void(__thiscall*)(void*, float)>(game::kVehicleDamage)(vehicle, leastDamage * 3.0f);
            const S_vector speed = {0.0f, 2.0f, 0.0f};
            if (Field<int>(car, game::kCarWheelCount) > 2)
                reinterpret_cast<void(__fastcall*)(void*, unsigned, const S_vector*, const S_vector*)>(game::kCarDropOutWheel)(car, 2, &speed, &speed);
            LOG("dev: %d parts, a crash counts from %.1f, damage from %.1f", count, leastCrash, leastDamage);
        }

        // A bullet of ours into every lamp and pane of the car from outside, as if we stood there: the whole way of a shot
        void ShootLamps(MafiaSDK::C_Car* car)
        {
            void* vehicle = &Field<uint8_t>(car, game::kCarVehicle);
            const S_vector middle = car->GetInterface()->vehicle_interface.position;
            const auto parts = Field<uintptr_t>(vehicle, game::kVehicleParts);
            const int count = parts ? static_cast<int>((Field<uintptr_t>(vehicle, game::kVehicleParts + 4) - parts) / game::kPartSize) : 0;
            int fired = 0;
            for (int i = 0; i < count; ++i)
            {
                const void* part = reinterpret_cast<void*>(parts + i * game::kPartSize);
                const uint16_t kind = Field<uint16_t>(part, game::kPartKind);
                if ((kind != game::kPartLamp && kind != game::kPartGlass) || (Field<uint16_t>(part, game::kPartFlags) & 1))
                    continue;
                const S_vector at = PlaceOf(Field<void*>(part, 0));
                const S_vector out = game::Normalized({at.x - middle.x, 0.0f, at.z - middle.z});
                const S_vector from = {at.x + out.x * 1.5f, at.y, at.z + out.z * 1.5f}, line = {out.x * -30.0f, 0.0f, out.z * -30.0f};
                reinterpret_cast<bool(__thiscall*)(void*, void*, S_vector, S_vector, float, int, void*, int)>(game::kGameNewShoot)(
                    game::Game(), game::LocalPlayer(), from, line, 40.0f, Field<int>(game::LocalPlayer(), game::kHumanMuzzle),
                    Field<void*>(game::LocalPlayer(), game::kHumanMuzzleFrame), 1);
                ++fired;
            }
            LOG("dev: %d bullets into lamps and glass", fired);
        }

        // The cars in sight: the players' own, and the nearest one of traffic
        void ForCars(bool traffic, bool playersOwn, void (*act)(MafiaSDK::C_Car*))
        {
            MafiaSDK::C_Car* nearest = nullptr;
            float best = kAround;
            for (const uintptr_t actor : ActorsOfType(game::kActorCar))
            {
                auto* car = reinterpret_cast<MafiaSDK::C_Car*>(actor);
                MafiaSDK::I3D_Frame* frame = car->GetInterface()->entity.frame;
                const float distance = Shown(frame) ? game::Distance2D(PlaceOf(frame), OurPlace()) : kAround;
                net::CarRef ref;
                vehicles::DescribeCarRef(car, ref);
                if (distance >= kAround)
                    continue;
                if (ref.kind == net::EntityKind::None && playersOwn && ref.owner == net::LocalId())
                {
                    LOG("dev: car %s", ref.name);
                    act(car);
                }
                else if (ref.kind != net::EntityKind::None && distance < best)
                {
                    best = distance;
                    nearest = car;
                }
            }
            if (traffic && nearest)
            {
                net::CarRef ref;
                vehicles::DescribeCarRef(nearest, ref);
                LOG("dev: car %s, %.0f m away", ref.name, best);
                act(nearest);
            }
        }

        // The nearest pedestrian dies of our bullet
        void Slay()
        {
            const auto* begin = *reinterpret_cast<uintptr_t* const*>(game::kPedestrians);
            const auto* end = *reinterpret_cast<uintptr_t* const*>(game::kPedestrians + 4);
            void* model = nullptr;
            float best = kAround;
            for (; begin && begin < end; ++begin)
            {
                const auto* element = reinterpret_cast<void*>(*begin);
                if (!element || !Field<uint8_t>(element, game::kElementActive) || Field<float>(element, game::kElementHealth) <= 0.0f)
                    continue;
                void* frame = Field<void*>(element, game::kElementModel);
                const float distance = frame ? game::Distance2D(PlaceOf(frame), OurPlace()) : kAround;
                if (distance < best)
                {
                    best = distance;
                    model = frame;
                }
            }
            LOG("dev: a pedestrian %.0f m away is shot: %p", best, model);
            if (!model)
                return;
            S_vector at = PlaceOf(model);
            at.y += 1.2f;
            const S_vector direction = {0.0f, 0.0f, 1.0f}, normal = {0.0f, 0.0f, -1.0f};
            reinterpret_cast<int(__thiscall*)(void*, int, const S_vector*, const S_vector*, const S_vector*, float, void*, unsigned long, void*)>(
                game::kPedestrianProxyHit)(nullptr, 0, &direction, &at, &normal, 500.0f, game::LocalPlayer(), 0, model);
        }
    }

    void Command(const std::string& word)
    {
        if (word == "world")
            LogWorld();
        else if (word == "dent")
            ForCars(net::GetMode() == net::Mode::Host, true, Dent);
        else if (word == "lamps")
            ForCars(true, true, ShootLamps);
        else if (word == "boom" || word == "boomours")  // the nearest of traffic; our own, beside the other player's
            ForCars(word == "boom", word != "boom", [](MafiaSDK::C_Car* car) {
                reinterpret_cast<void(__thiscall*)(void*, unsigned)>(game::kCarExplosion)(car, 0);
            });
        else if (word == "punch")
        {
            // Out of the car, then empty hands, then a strike: one a word
            MafiaSDK::C_Player* player = game::LocalPlayer();
            const auto shoot = reinterpret_cast<bool(__thiscall*)(void*, BOOL, const S_vector*)>(game::kHumanDoShoot);
            if (game::CarOf(player))
                reinterpret_cast<MafiaSDK::C_Human*>(player)->Intern_FromCar();
            else if (const uint16_t held = Field<uint16_t>(player, game::kHumanItemInHand))
            {
                auto* human = reinterpret_cast<MafiaSDK::C_Human*>(player);
                human->G_Inventory_RemoveWeapon(static_cast<short>(held));
                human->Do_ChangeWeapon(0, 0);
                human->ChangeWeaponModel();
            }
            else
            {
                shoot(player, TRUE, nullptr);
                shoot(player, FALSE, nullptr);
            }
        }
        else if (word == "passenger")  // into the car another player drives, from anywhere near it
        {
            auto* const us = reinterpret_cast<MafiaSDK::C_Human*>(game::LocalPlayer());
            for (uint8_t id = 0; id < net::kMaxPlayers; ++id)
                if (MafiaSDK::C_Car* car = players::PuppetOf(id) ? game::CarOf(players::PuppetOf(id)) : nullptr)
                {
                    const bool done = reinterpret_cast<bool(__thiscall*)(void*, void*, int, int, int)>(game::kHumanUseActor)(us, car,
                        game::kActionGetIn, 1, 0);
                    LOG("dev: a passenger of player %u's car: %s", id, done ? "ok" : "no");
                    break;
                }
        }
        else if (word == "away" || word == "meet")  // 12 m on, clear of the cars; face to face with another player
        {
            auto& entity = game::LocalPlayer()->GetInterface()->humanObject.entity;
            S_vector place = entity.position, facing = game::Normalized(S_vector{entity.rotation.x, 0.0f, entity.rotation.z});
            if (word == "away")
                place = {place.x + facing.x * 12.0f, place.y, place.z + facing.z * 12.0f};
            for (uint8_t id = 0; word == "meet" && id < net::kMaxPlayers; ++id)
                if (players::RemotePose(id, place, facing))
                {
                    // A little aside: our own back would hide them; still within a punch
                    const S_vector theirs = place;
                    place = {place.x + facing.x * 0.9f + facing.z * 0.4f, place.y, place.z + facing.z * 0.9f - facing.x * 0.4f};
                    facing = game::Normalized(S_vector{theirs.x - place.x, 0.0f, theirs.z - place.z});
                    break;
                }
            entity.position = place;
            entity.rotation = facing;
        }
        else if (word == "use")
            reinterpret_cast<void(__fastcall*)(void*)>(game::kPlayerUse)(game::LocalPlayer());
        else if (word == "slay")
            Slay();
        else if (word == "die")  // our own player, as by a bullet in the chest
        {
            auto* const player = game::LocalPlayer();
            S_vector at = OurPlace();
            at.y += 1.2f;
            const S_vector direction = {0.0f, 0.0f, 1.0f}, normal = {0.0f, 0.0f, -1.0f};
            reinterpret_cast<int(__thiscall*)(void*, int, const S_vector*, const S_vector*, const S_vector*, float, void*, unsigned long, void*)>(
                game::kPlayerHit)(player, game::kHumanHitShot, &direction, &at, &normal, 10000.0f, nullptr, 0,
                player->GetInterface()->humanObject.entity.frame);
        }
        else if (word == "lost")  // as in deep water
            Field<uint8_t>(game::Game(), game::kGameFailed) = 1;
        else if (!word.empty() && word[0] == '/')  // a command of the chat, without arguments
            commands::Run(word);
        else if (word == "drop")
            reinterpret_cast<void(__fastcall*)(void*)>(game::kHumanDoWeaponDrop)(game::LocalPlayer());
    }
}
