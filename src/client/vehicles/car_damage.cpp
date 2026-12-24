#include "car_damage.h"

#include <cstdio>
#include <cstring>
#include <array>
#include <unordered_map>
#include <vector>

#include "../arms.h"
#include "../game/engine.h"
#include "../log.h"
#include "../net/session.h"
#include "../players/remote_players.h"
#include "../players/throwables.h"
#include "../traffic/ai_humans.h"
#include "car_snapshot.h"
#include "remote_cars.h"

namespace coop::car_damage
{
    namespace
    {
        using game::FrameName;
        using game::kDriverSeat;
        using game::LocalPlayer;

        constexpr int kMaxWheels = 6;
        constexpr int kHitTypeBullet = 0;
        constexpr int kHitTypeExplosion = 2;

        // bool __thiscall C_car::Hit(type, dir*, pos*, normal*, damage, attacker, flags, part)
        using CarHitFn = bool(__fastcall*)(MafiaSDK::C_Car*, void*, int, const S_vector*, const S_vector*, const S_vector*,
            float, MafiaSDK::C_Actor*, unsigned int, MafiaSDK::I3D_Frame*);
        // void __thiscall C_vehicle::Deform(pos*, dir*, radius, force, flags, callbackDir*)
        using DeformFn = void(__fastcall*)(void*, void*, const S_vector*, const S_vector*, float, float, unsigned int, const S_vector*);
        // void __thiscall C_vehicle::DeformGlass(zone, pos*)
        using DeformGlassFn = void(__fastcall*)(void*, void*, int, const S_vector*);
        // void __thiscall C_vehicle::Damage(amount)
        using DamageFn = void(__fastcall*)(void*, void*, float);
        // void __thiscall C_car::Explosion(flags)
        using ExplosionFn = void(__fastcall*)(MafiaSDK::C_Car*, void*, unsigned int);
        // void __fastcall C_car::PrepareDropOutWheel(car, wheel, speed*, extra*)
        using DropOutWheelFn = void(__fastcall*)(MafiaSDK::C_Car*, unsigned int, const S_vector*, const S_vector*);

        // bool __fastcall C_car::(car, part, speed*, extra*)
        using DropOutPartFn = bool(__fastcall*)(MafiaSDK::C_Car*, unsigned int, const S_vector*, const S_vector*);

        CarHitFn g_hit = nullptr;
        DeformFn g_deform = nullptr;
        DeformGlassFn g_deformGlass = nullptr;
        DamageFn g_damage = nullptr;
        ExplosionFn g_explosion = nullptr;
        DropOutWheelFn g_dropOutWheel = nullptr;
        DropOutPartFn g_dropOutPart = nullptr;

        bool g_replaying = false;  // applying a message: let the original through, send nothing
        const void* g_exploding = nullptr;  // the car in the engine's Explosion: it goes to pieces the same way everywhere
        bool g_onlyDents = false;  // replaying a crash: what breaks and falls off in it comes in messages of its own
        int g_muted = 0;           // MuteScope depth

        bool Muted(const char* what)
        {
            if (g_muted)
                LOG_IF(Cars, "car damage muted: %s", what);
            return g_muted > 0;
        }
        std::unordered_map<void*, std::array<float, kMaxWheels>> g_sentWheels;

        MafiaSDK::C_Car* CarOfVehicle(void* vehicle)
        {
            return reinterpret_cast<MafiaSDK::C_Car*>(reinterpret_cast<uintptr_t>(vehicle) - game::kCarVehicle);
        }

        void* VehicleOf(MafiaSDK::C_Car* car)
        {
            return &game::Field<uint8_t>(car, game::kCarVehicle);
        }

        // Every game agrees on it: whoever sits behind the wheel there, or the host
        bool IsAuthority(MafiaSDK::C_Car* car)
        {
            if (!net::IsActive())
                return true;
            const unsigned long driver = car->GetOwner(kDriverSeat);
            uint8_t authority = net::kHostId;
            if (driver && driver == reinterpret_cast<unsigned long>(LocalPlayer()))
                authority = net::LocalId();
            else if (driver)
            {
                const uint8_t owner = players::PuppetOwner(reinterpret_cast<void*>(driver));
                authority = owner != players::kNoPlayer ? owner : net::kHostId;
            }
            return authority == net::LocalId();
        }

        // Car frame: x right, y up, z forward
        struct CarFrame
        {
            S_vector origin, right, up, forward;
        };

        CarFrame FrameOf(MafiaSDK::C_Car* car)
        {
            const auto& vehicle = car->GetInterface()->vehicle_interface;
            return {vehicle.position, vehicle.rot_right, vehicle.rot_up, vehicle.rot_forward};
        }

        float Dot(const S_vector& a, const S_vector& b) { return a.x * b.x + a.y * b.y + a.z * b.z; }

        net::Vec3 DirectionToCar(const CarFrame& f, const S_vector& v) { return {Dot(v, f.right), Dot(v, f.up), Dot(v, f.forward)}; }

        net::Vec3 PointToCar(const CarFrame& f, const S_vector& p)
        {
            return DirectionToCar(f, {p.x - f.origin.x, p.y - f.origin.y, p.z - f.origin.z});
        }

        S_vector DirectionFromCar(const CarFrame& f, const net::Vec3& v)
        {
            return {f.right.x * v.x + f.up.x * v.y + f.forward.x * v.z,
                    f.right.y * v.x + f.up.y * v.y + f.forward.y * v.z,
                    f.right.z * v.x + f.up.z * v.y + f.forward.z * v.z};
        }

        S_vector PointFromCar(const CarFrame& f, const net::Vec3& p)
        {
            const S_vector d = DirectionFromCar(f, p);
            return {f.origin.x + d.x, f.origin.y + d.y, f.origin.z + d.z};
        }

        net::CarDamageMsg MakeDamage(MafiaSDK::C_Car* car, net::CarDamageKind kind)
        {
            net::CarDamageMsg damage;
            vehicles::DescribeCarRef(car, damage.car);
            damage.kind = kind;
            return damage;
        }

        int WheelCount(MafiaSDK::C_Car* car)
        {
            const int count = game::Field<int>(car, game::kCarWheelCount);
            return count < 0 ? 0 : count > kMaxWheels ? kMaxWheels : count;
        }

        float* WheelHealth(MafiaSDK::C_Car* car, int index)
        {
            auto wheels = game::Field<uintptr_t*>(car, game::kCarWheels);
            return wheels && wheels[index] ? &game::Field<float>(reinterpret_cast<void*>(wheels[index]), game::kWheelHealth) : nullptr;
        }

        // Tyres lose health inside the hit itself, not through a call of their own: after a hit the
        // authority sends their health when it changed
        void SendWheelsIfChanged(MafiaSDK::C_Car* car)
        {
            std::array<float, kMaxWheels> now{};
            const int count = WheelCount(car);
            for (int i = 0; i < count; ++i)
                if (float* health = WheelHealth(car, i))
                    now[i] = *health;

            auto& sent = g_sentWheels[car];
            if (sent == now)
                return;
            sent = now;

            net::CarDamageMsg damage = MakeDamage(car, net::CarDamageKind::WheelHealth);
            damage.i = count;
            for (int i = 0; i < count; ++i)
                damage.values[i] = now[i];
            net::Send(damage);
        }

        // --- the health of parts and lights ---

        // Begin and count of one of the vehicle's vectors
        uint8_t* ListOf(MafiaSDK::C_Car* car, uintptr_t offset, uintptr_t size, int& count)
        {
            void* vehicle = VehicleOf(car);
            const auto begin = game::Field<uintptr_t>(vehicle, offset), end = game::Field<uintptr_t>(vehicle, offset + sizeof(uintptr_t));
            count = begin ? static_cast<int>((end - begin) / size) : 0;
            return reinterpret_cast<uint8_t*>(begin);
        }

        void* PartOf(MafiaSDK::C_Car* car, int index)
        {
            int count = 0;
            uint8_t* parts = ListOf(car, game::kVehicleParts, game::kPartSize, count);
            return index >= 0 && index < count ? parts + index * game::kPartSize : nullptr;
        }

        void* LightOf(MafiaSDK::C_Car* car, int index)
        {
            int count = 0;
            uint8_t* lights = ListOf(car, game::kVehicleLights, game::kLightSize, count);
            return index >= 0 && index < count ? lights + index * game::kLightSize : nullptr;
        }

        bool IsGone(const void* part) { return game::Field<uint16_t>(part, game::kPartFlags) & 1; }

        std::vector<net::CarPartsMsg::Part> ReadParts(MafiaSDK::C_Car* car)
        {
            std::vector<net::CarPartsMsg::Part> all;
            for (int i = 0; const void* part = PartOf(car, i); ++i)
                all.push_back({0, static_cast<uint8_t>(i), static_cast<uint8_t>(IsGone(part)), game::Field<float>(part, game::kPartHealth)});
            for (int i = 0; const void* light = LightOf(car, i); ++i)
                all.push_back({1, static_cast<uint8_t>(i), static_cast<uint8_t>(game::Field<uint32_t>(light, game::kLightFlags) & 1),
                    game::Field<float>(light, game::kLightHealth)});
            return all;
        }

        void PutLight(MafiaSDK::C_Car* car, void* light, bool broken, float health)
        {
            uint32_t& flags = game::Field<uint32_t>(light, game::kLightFlags);
            const bool wentOut = broken && !(flags & 1) && (flags & 0x80000000);
            game::Field<float>(light, game::kLightHealth) = health;
            flags = (flags & ~1u) | (broken ? 1u : 0u);
            if (!wentOut)
                return;
            // As Deform does it: the other side's half of the pair shines on
            const float side = game::Field<float>(game::Field<void*>(light, 0), game::kFrameLocalPosition);
            reinterpret_cast<void(__thiscall*)(void*, int, uint16_t)>(game::kVehicleLightOut)(VehicleOf(car),
                game::Field<int>(light, game::kLightGroup), side < 0.0f ? 1 : 2);
        }

        // Around an engine call that takes health from the parts: the car's authority tells the others what changed, a
        // copy forgets what its own count came to
        class PartsScope
        {
        public:
            PartsScope(MafiaSDK::C_Car* car, bool authority) : m_car(car), m_authority(authority), m_before(ReadParts(car)) {}
            PartsScope(const PartsScope&) = delete;
            PartsScope& operator=(const PartsScope&) = delete;

            ~PartsScope()
            {
                const std::vector<net::CarPartsMsg::Part> after = ReadParts(m_car);
                if (after.size() != m_before.size())
                    return;
                net::CarPartsMsg changed;
                for (size_t i = 0; i < after.size(); ++i)
                {
                    const net::CarPartsMsg::Part &was = m_before[i], &now = after[i];
                    if (was.health == now.health && was.gone == now.gone)
                        continue;
                    if (!m_authority)
                    {
                        if (now.light)
                            PutLight(m_car, LightOf(m_car, now.index), was.gone, was.health);
                        else
                            game::Field<float>(PartOf(m_car, now.index), game::kPartHealth) = was.health;
                        continue;
                    }
                    changed.parts[changed.count++] = now;
                    if (changed.count == net::CarPartsMsg::kMost)
                        Send(changed);
                }
                if (changed.count)
                    Send(changed);
            }

        private:
            void Send(net::CarPartsMsg& changed)
            {
                vehicles::DescribeCarRef(m_car, changed.car);
                for (int i = 0; i < changed.count; ++i)
                    LOG_IF(Damage, "car \"%s\"%u: %s %u health %.1f%s", changed.car.name, changed.car.entity,
                        changed.parts[i].light ? "light" : "part", changed.parts[i].index, changed.parts[i].health,
                        changed.parts[i].gone ? ", gone" : "");
                net::Send(changed);
                changed.count = 0;
            }

            MafiaSDK::C_Car* m_car;
            bool m_authority;
            std::vector<net::CarPartsMsg::Part> m_before;
        };

        // --- hooks ---

        bool __fastcall HitHook(MafiaSDK::C_Car* car, void* edx, int hitType, const S_vector* direction, const S_vector* position,
            const S_vector* normal, float amount, MafiaSDK::C_Actor* attacker, unsigned int flags, MafiaSDK::I3D_Frame* part)
        {
            // The bullets of puppets and replicas are replays: the shooter's own game decides what they hit
            if (arms::IsReplayed(attacker))
                return true;

            // Our own shots go to everyone: the authority of a car that is not ours applies them for real, the others
            // draw what is state inside the hit (lights, cracks, bullet holes). Here too the hit runs for those;
            // everything that decides the car's fate (breaking glass, deformation, damage, explosion) is muted on
            // a copy and comes from the authority. On the host its AI humans' shots are ours as well.
            const bool authority = IsAuthority(car);
            net::HumanRef npc;
            const bool ours = (hitType == kHitTypeBullet && attacker == static_cast<void*>(LocalPlayer()))
                || (hitType == kHitTypeBullet && net::GetMode() == net::Mode::Host && attacker && traffic::RefOf(attacker, npc))
                || (hitType == kHitTypeExplosion && !authority && throwables::IsOurHit(attacker));
            if (ours && direction && position && normal)
            {
                const CarFrame frame = FrameOf(car);
                net::CarHitMsg hit;
                vehicles::DescribeCarRef(car, hit.car);
                hit.attacker = npc;
                hit.hitType = hitType;
                hit.direction = DirectionToCar(frame, *direction);
                hit.position = PointToCar(frame, *position);
                hit.normal = DirectionToCar(frame, *normal);
                hit.damage = amount;
                hit.flags = flags;
                // Part frames are named "<car frame>.<part>", and each copy's car frame has its own name
                const char* partName = FrameName(part);
                const char* dot = partName ? strchr(partName, '.') : nullptr;
                strncpy(hit.part, dot ? dot + 1 : "", net::kCarNameLength - 1);
                net::Send(hit);
            }
            const PartsScope parts(car, authority);
            const bool result = g_hit(car, edx, hitType, direction, position, normal, amount, attacker, flags, part);
            if (authority)
                SendWheelsIfChanged(car);
            return result;
        }

        void __fastcall DeformHook(void* vehicle, void* edx, const S_vector* position, const S_vector* direction, float radius,
            float force, unsigned int flags, const S_vector* callback)
        {
            if (Muted("deform"))
                return;
            MafiaSDK::C_Car* car = CarOfVehicle(vehicle);
            if (g_replaying || car == g_exploding)
                return g_deform(vehicle, edx, position, direction, radius, force, flags, callback);
            if (!IsAuthority(car))
                return;  // our copy's own crashes and hits don't count

            const uint32_t seed = game::RandomSeed();
            const PartsScope parts(car, true);
            g_deform(vehicle, edx, position, direction, radius, force, flags, callback);
            if (!position || !direction)
                return;
            const CarFrame frame = FrameOf(car);
            net::CarDamageMsg damage = MakeDamage(car, net::CarDamageKind::Deform);
            damage.a = PointToCar(frame, *position);
            damage.b = DirectionToCar(frame, *direction);
            damage.f1 = radius;
            damage.f2 = force;
            damage.u = flags;
            damage.seed = seed;
            if (callback)
            {
                damage.c = DirectionToCar(frame, *callback);
                damage.hasC = 1;
            }
            net::Send(damage);
        }

        void __fastcall DeformGlassHook(void* vehicle, void* edx, int zone, const S_vector* position)
        {
            if (g_onlyDents || Muted("glass"))
                return;
            MafiaSDK::C_Car* car = CarOfVehicle(vehicle);
            if (g_replaying || car == g_exploding)
                return g_deformGlass(vehicle, edx, zone, position);
            if (!IsAuthority(car))
                return;

            g_deformGlass(vehicle, edx, zone, position);
            net::CarDamageMsg damage = MakeDamage(car, net::CarDamageKind::Glass);
            damage.i = zone;
            if (const void* part = PartOf(car, zone))
                damage.f1 = game::Field<float>(part, game::kPartHealth);
            if (position)
                damage.a = PointToCar(FrameOf(car), *position);
            net::Send(damage);
        }

        void __fastcall DamageHook(void* vehicle, void* edx, float amount)
        {
            if (Muted("damage"))
                return;
            MafiaSDK::C_Car* car = CarOfVehicle(vehicle);
            if (g_replaying || car == g_exploding)
                return g_damage(vehicle, edx, amount);
            if (!IsAuthority(car))
                return;

            g_damage(vehicle, edx, amount);
            net::CarDamageMsg damage = MakeDamage(car, net::CarDamageKind::Damage);
            damage.f1 = amount;
            net::Send(damage);
        }

        void Explode(MafiaSDK::C_Car* car, unsigned int flags)
        {
            const size_t before = game::TemporaryActorCount();
            // Other cars around are hit in it too: what that does to them is their authority's to say, as always
            const void* const outer = g_exploding;
            const bool replaying = g_replaying;
            g_exploding = car;
            g_replaying = false;
            g_explosion(car, nullptr, flags);
            g_exploding = outer;
            g_replaying = replaying;
            vehicles::RememberWreck(car, before);
        }

        void __fastcall ExplosionHook(MafiaSDK::C_Car* car, void* edx, unsigned int flags)
        {
            if (Muted("explosion"))
                return;
            if (g_replaying)
                return Explode(car, flags);
            if (!IsAuthority(car))
                return;

            Explode(car, flags);
            net::CarDamageMsg damage = MakeDamage(car, net::CarDamageKind::Explosion);
            damage.u = flags;
            net::Send(damage);
            LOG("car \"%s\" exploded", damage.car.name);
        }

        void __fastcall DropOutWheelHook(MafiaSDK::C_Car* car, unsigned int wheel, const S_vector* speed, const S_vector* extra)
        {
            if (g_onlyDents || Muted("wheel"))
                return;
            if (g_replaying || car == g_exploding)
                return g_dropOutWheel(car, wheel, speed, extra);
            if (!IsAuthority(car))
                return;

            g_dropOutWheel(car, wheel, speed, extra);
            const CarFrame frame = FrameOf(car);
            net::CarDamageMsg damage = MakeDamage(car, net::CarDamageKind::WheelDropOut);
            damage.i = static_cast<int32_t>(wheel);
            if (speed)
                damage.b = DirectionToCar(frame, *speed);
            if (extra)
            {
                damage.c = DirectionToCar(frame, *extra);
                damage.hasC = 1;
            }
            net::Send(damage);
        }

        bool __fastcall DropOutPartHook(MafiaSDK::C_Car* car, unsigned int index, const S_vector* speed, const S_vector* extra)
        {
            if (g_onlyDents || Muted("part"))
                return false;
            if (g_replaying || car == g_exploding)
                return g_dropOutPart(car, index, speed, extra);
            if (!IsAuthority(car))
                return false;

            const void* part = PartOf(car, index);
            const bool there = part && !IsGone(part);
            const bool result = g_dropOutPart(car, index, speed, extra);
            if (!there || !IsGone(part))
                return result;
            const CarFrame frame = FrameOf(car);
            net::CarDamageMsg damage = MakeDamage(car, net::CarDamageKind::PartDropOut);
            damage.i = static_cast<int32_t>(index);
            if (speed)
                damage.b = DirectionToCar(frame, *speed);
            if (extra)
            {
                damage.c = DirectionToCar(frame, *extra);
                damage.hasC = 1;
            }
            net::Send(damage);
            return result;
        }
    }

    void OnCarHit(const net::CarHitMsg& hit)
    {
        // The authority applies the hit for real; anyone else only gets its cosmetics (its fate-deciding
        // calls are muted there and come back from the authority as CarDamage)
        auto* car = static_cast<MafiaSDK::C_Car*>(vehicles::FindCar(hit.car));
        if (!car)
            return;

        MafiaSDK::I3D_Frame* root = car->GetInterface()->entity.frame;
        // Without the part the engine looks along the bullet again, and finds it or not. The search goes by the name inside
        // the model, without the car's own before the dot; the second argument: frames of any type
        MafiaSDK::I3D_Frame* part = nullptr;
        if (hit.part[0])
        {
            char name[net::kCarNameLength + 1] = {};
            memcpy(name, hit.part, net::kCarNameLength);
            part = reinterpret_cast<MafiaSDK::I3D_Frame*>(root->FindChildFrame(name, 0xFFFF));
        }

        const CarFrame frame = FrameOf(car);
        const S_vector direction = DirectionFromCar(frame, hit.direction);
        const S_vector position = PointFromCar(frame, hit.position);
        const S_vector normal = DirectionFromCar(frame, hit.normal);
        auto* attacker = hit.attacker.kind == net::EntityKind::None ? static_cast<MafiaSDK::C_Actor*>(players::PuppetOf(hit.id))
            : reinterpret_cast<MafiaSDK::C_Actor*>(traffic::HumanOf(hit.attacker));
        const bool authority = IsAuthority(car);
        LOG_IF(Damage, "car \"%s\"%u hit by player %u: type %d, damage %.1f, part \"%s\"%s%s", hit.car.name, hit.car.entity, hit.id, hit.hitType,
            hit.damage, hit.part, part ? "" : " NOT FOUND", authority ? "" : ", drawn only");
        const PartsScope parts(car, authority);
        g_hit(car, nullptr, hit.hitType, &direction, &position, &normal, hit.damage, attacker, hit.flags, part);
        if (authority)
            SendWheelsIfChanged(car);
    }

    void OnCarDamage(const net::CarDamageMsg& damage)
    {
        auto* car = static_cast<MafiaSDK::C_Car*>(vehicles::FindCar(damage.car));
        if (!car)
            return;

        const CarFrame frame = FrameOf(car);
        const S_vector a = PointFromCar(frame, damage.a);
        const S_vector b = DirectionFromCar(frame, damage.b);
        const S_vector c = DirectionFromCar(frame, damage.c);

        g_replaying = true;
        switch (damage.kind)
        {
        case net::CarDamageKind::Deform:
        {
            const PartsScope parts(car, false);
            const game::SeedScope seed(damage.seed);
            g_onlyDents = true;
            g_deform(VehicleOf(car), nullptr, &a, &b, damage.f1, damage.f2, damage.u, damage.hasC ? &c : nullptr);
            g_onlyDents = false;
            break;
        }
        case net::CarDamageKind::Glass:
            if (void* part = PartOf(car, damage.i); part && !IsGone(part))
            {
                game::Field<float>(part, game::kPartHealth) = damage.f1;
                g_deformGlass(VehicleOf(car), nullptr, damage.i, &a);
            }
            break;
        case net::CarDamageKind::PartDropOut:
            if (void* part = PartOf(car, damage.i); part && !IsGone(part))
            {
                game::Field<float>(part, game::kPartHealth) = 0.0f;
                g_dropOutPart(car, static_cast<unsigned int>(damage.i), &b, damage.hasC ? &c : nullptr);
            }
            break;
        case net::CarDamageKind::Damage:
            g_damage(VehicleOf(car), nullptr, damage.f1);
            break;
        case net::CarDamageKind::Explosion:
            Explode(car, damage.u);
            LOG("car \"%s\" exploded (by player %u's game)", damage.car.name, damage.id);
            break;
        case net::CarDamageKind::WheelDropOut:
            g_dropOutWheel(car, static_cast<unsigned int>(damage.i), &b, damage.hasC ? &c : nullptr);
            break;
        case net::CarDamageKind::WheelHealth:
            for (int i = 0; i < damage.i && i < WheelCount(car) && i < kMaxWheels; ++i)
                if (float* health = WheelHealth(car, i))
                    *health = damage.values[i];
            break;
        }
        g_replaying = false;
    }

    // What fell off has come as a CarDamage before this one
    void OnCarParts(const net::CarPartsMsg& msg)
    {
        auto* car = static_cast<MafiaSDK::C_Car*>(vehicles::FindCar(msg.car));
        if (!car)
            return;
        for (int i = 0; i < msg.count && i < static_cast<int>(net::CarPartsMsg::kMost); ++i)
        {
            const net::CarPartsMsg::Part& theirs = msg.parts[i];
            if (theirs.light)
            {
                if (void* light = LightOf(car, theirs.index))
                    PutLight(car, light, theirs.gone, theirs.health);
                continue;
            }
            void* part = PartOf(car, theirs.index);
            if (!part)
                continue;
            game::Field<float>(part, game::kPartHealth) = theirs.health;
            if (theirs.gone != static_cast<uint8_t>(IsGone(part)))
                LOG("car \"%s\"%u: part %u is %s there, not here", msg.car.name, msg.car.entity, theirs.index, theirs.gone ? "gone" : "whole");
        }
    }

    std::string DescribeParts(MafiaSDK::C_Car* car)
    {
        std::string text;
        char one[48];
        for (int i = 0; const void* part = PartOf(car, i); ++i)
        {
            sprintf(one, " %d/%u:%.1f%s", i, game::Field<uint16_t>(part, game::kPartKind), game::Field<float>(part, game::kPartHealth),
                IsGone(part) ? "!" : "");
            text += one;
        }
        text += " |";
        for (int i = 0; const void* light = LightOf(car, i); ++i)
        {
            sprintf(one, " %d:%.1f%s", i, game::Field<float>(light, game::kLightHealth),
                game::Field<uint32_t>(light, game::kLightFlags) & 1 ? "!" : "");
            text += one;
        }
        return text;
    }

    namespace
    {
        bool InstallHooks()
        {
            return game::Hook(game::kCarHit, &HitHook, &g_hit)
                && game::Hook(game::kVehicleDeform, &DeformHook, &g_deform)
                && game::Hook(game::kVehicleDeformGlass, &DeformGlassHook, &g_deformGlass)
                && game::Hook(game::kVehicleDamage, &DamageHook, &g_damage)
                && game::Hook(game::kCarExplosion, &ExplosionHook, &g_explosion)
                && game::Hook(game::kCarDropOutWheel, &DropOutWheelHook, &g_dropOutWheel)
                && game::Hook(game::kCarDropOutPart, &DropOutPartHook, &g_dropOutPart);
        }

        bool Init()
        {
            net::On<net::CarHitMsg>(OnCarHit);
            net::On<net::CarDamageMsg>(OnCarDamage);
            net::On<net::CarPartsMsg>(OnCarParts);
            return InstallHooks();
        }

        void OnMissionLoaded()
        {
            g_sentWheels.clear();  // keyed by cars of the mission that is gone
        }
    }

    MuteScope::MuteScope() { ++g_muted; }
    MuteScope::~MuteScope() { --g_muted; }
    ReplayScope::ReplayScope() { g_replaying = true; }
    ReplayScope::~ReplayScope() { g_replaying = false; }

    const Module kModule = {"car_damage", Init, nullptr, OnMissionLoaded, nullptr};
}
