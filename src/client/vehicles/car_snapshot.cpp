#include "car_snapshot.h"

#include <algorithm>
#include <cstring>
#include <string>
#include <unordered_map>

#include "../log.h"
#include "../net/session.h"
#include "../players/throwables.h"
#include "car_damage.h"
#include "car_motion.h"
#include "remote_cars.h"

namespace coop::vehicles
{
    namespace
    {
        // The saved data's layout: counts in the header, then the lists in this order, all packed
        constexpr size_t kLights = 0x160, kParts = 0x164, kSeats = 0x168, kWheels = 0x16C, kHeader = 0x171;
        constexpr size_t kHealth = 0x8D;
        constexpr size_t kLightSize = 0xC, kSeatSize = 0x12, kWheelSize = 100;
        constexpr size_t kPartSize = 0x12;  // then 4 bytes for every moved vertex, of the near and the far model
        constexpr size_t kPartFlags = 4, kPartVertices = 10, kPartVerticesFar = 14;
        constexpr size_t kWheelFlags = 0x58, kWheelHealth = 0x60;
        constexpr size_t kHealthFields[] = {0x89, kHealth, 0x91};

        template <typename T>
        T Read(const std::vector<uint8_t>& data, size_t at)
        {
            T value{};
            if (at + sizeof(T) <= data.size())
                memcpy(&value, &data[at], sizeof(T));
            return value;
        }

        void* VehicleOf(MafiaSDK::C_Car* car) { return &game::Field<uint8_t>(car, game::kCarVehicle); }

        // Where the lists begin in a saved car
        struct Layout
        {
            uint32_t lights = 0, parts = 0, seats = 0, wheels = 0;
            size_t partsAt = 0, seatsAt = 0, wheelsAt = 0;
            bool valid = false;
        };

        Layout LayoutOf(const std::vector<uint8_t>& saved)
        {
            Layout layout;
            layout.lights = Read<uint32_t>(saved, kLights);
            layout.parts = Read<uint32_t>(saved, kParts);
            layout.seats = Read<uint32_t>(saved, kSeats);
            layout.wheels = Read<uint32_t>(saved, kWheels);
            constexpr uint32_t kMost = 256;  // it may have come over the network
            if (saved.size() < kHeader || layout.lights > kMost || layout.parts > kMost || layout.seats > kMost || layout.wheels > kMost)
                return layout;
            size_t at = layout.partsAt = kHeader + layout.lights * kLightSize;
            for (uint32_t i = 0; i < layout.parts; ++i)
            {
                const size_t left = at + kPartSize <= saved.size() ? (saved.size() - at - kPartSize) / 4 : 0;
                const uint32_t near_ = Read<uint32_t>(saved, at + kPartVertices), far_ = Read<uint32_t>(saved, at + kPartVerticesFar);
                if (at + kPartSize > saved.size() || near_ > left || far_ > left - near_)
                    return layout;
                at += kPartSize + (near_ + far_) * 4;
            }
            layout.seatsAt = at;
            layout.wheelsAt = at + layout.seats * kSeatSize;
            layout.valid = layout.wheelsAt + layout.wheels * kWheelSize == saved.size();
            return layout;
        }

        // Our car as it stands and moves, with the damage of the saved one
        bool PutDamageOn(MafiaSDK::C_Car* car, const std::vector<uint8_t>& damaged)
        {
            const std::vector<uint8_t> own = SaveCar(car);
            const Layout from = LayoutOf(damaged), to = LayoutOf(own);
            if (!from.valid || !to.valid || from.lights != to.lights || from.parts != to.parts || from.wheels != to.wheels)
            {
                LOG("damage of another car: %u/%u/%u lights, parts, wheels, ours has %u/%u/%u", from.lights, from.parts, from.wheels,
                    to.lights, to.parts, to.wheels);
                return false;
            }
            std::vector<uint8_t> merged(own.begin(), own.begin() + kHeader);
            for (const size_t field : kHealthFields)
                memcpy(&merged[field], &damaged[field], sizeof(float));
            merged.insert(merged.end(), damaged.begin() + kHeader, damaged.begin() + from.seatsAt);  // lights and parts
            merged.insert(merged.end(), own.begin() + to.seatsAt, own.end());
            for (uint32_t i = 0; i < from.wheels; ++i)
            {
                uint8_t* wheel = &merged[merged.size() - (from.wheels - i) * kWheelSize];
                const uint8_t* theirs = &damaged[from.wheelsAt + i * kWheelSize];
                uint32_t flags, theirFlags;
                memcpy(&flags, wheel + kWheelFlags, sizeof(flags));
                memcpy(&theirFlags, theirs + kWheelFlags, sizeof(theirFlags));
                flags = (flags & ~game::kWheelGone) | (theirFlags & game::kWheelGone);
                memcpy(wheel + kWheelFlags, &flags, sizeof(flags));
                memcpy(wheel + kWheelHealth, theirs + kWheelHealth, sizeof(float));
            }
            const auto size = static_cast<uint32_t>(merged.size());
            memcpy(&merged[4], &size, sizeof(size));
            const car_damage::ReplayScope replay;
            return reinterpret_cast<bool(__thiscall*)(void*, const void*)>(game::kVehicleLoad)(VehicleOf(car), merged.data());
        }

        void OnCarAsk(const net::CarAskMsg& ask)
        {
            auto* car = game::LocalPlayer() ? static_cast<MafiaSDK::C_Car*>(FindCar(ask.car)) : nullptr;
            if (!car)
                return;
            const std::vector<uint8_t> saved = SaveCar(car);
            const DamageSummary damage = Summarize(saved);
            const float most = game::Field<float>(VehicleOf(car), game::kVehicleHealth + sizeof(float));
            if (saved.empty() || saved.size() > UINT16_MAX || (!damage.Any() && damage.health >= most))
                return;
            net::CarSavedMsg part;
            part.to = ask.id;
            part.car = ask.car;
            part.size = static_cast<uint16_t>(saved.size());
            for (size_t at = 0; at < saved.size(); at += part.kPart)
            {
                part.offset = static_cast<uint16_t>(at);
                memcpy(part.data, &saved[at], (std::min)(saved.size() - at, size_t{part.kPart}));
                net::Send(part);
            }
            LOG_IF(Cars, "player %u asks about \"%s\"%u: %d vertices moved, %d parts, %d wheels, %d lights gone, health %.0f of %.0f, %u bytes",
                ask.id, ask.car.name, ask.car.entity, damage.movedVertices, damage.partsGone, damage.wheelsGone, damage.lightsBroken,
                damage.health, most, part.size);
        }

        std::vector<uint8_t> g_coming[net::kMaxPlayers];  // the parts come in order, one car after the other

        void OnCarSaved(const net::CarSavedMsg& part)
        {
            if (part.id >= net::kMaxPlayers)
                return;
            std::vector<uint8_t>& coming = g_coming[part.id];
            if (part.offset == 0)
                coming.clear();
            if (part.offset != coming.size() || part.offset >= part.size)
                return;
            const size_t length = (std::min)(static_cast<size_t>(part.size - part.offset), size_t{part.kPart});
            coming.insert(coming.end(), part.data, part.data + length);
            if (coming.size() < part.size)
                return;
            net::CarRef ref = part.car;
            ref.name[net::kCarNameLength - 1] = ref.model[net::kCarNameLength - 1] = 0;
            auto* car = game::LocalPlayer() ? static_cast<MafiaSDK::C_Car*>(FindCar(ref)) : nullptr;
            const bool done = car && PutDamageOn(car, coming);
            LOG_IF(Cars, "\"%s\"%u of player %u was damaged before we came: %u bytes, %s", ref.name, ref.entity, part.id, part.size,
                !car ? "no such car" : done ? "put on" : "REFUSED");
            coming.clear();
        }

        // --- wrecks ---

        std::unordered_map<uintptr_t, std::string> g_wrecks;  // the model of the car it was
        constexpr float kSameWreck = 6.0f;                    // m

        bool IsWreck(uintptr_t actor)
        {
            return game::IsActorOfType(actor, game::kActorCar)
                && game::Field<uint8_t>(reinterpret_cast<void*>(actor), game::kCarIsWreck);
        }

        // Those the engine still has
        void ForgetGoneWrecks()
        {
            uintptr_t* actors = nullptr;
            const size_t count = game::TemporaryActors(actors);
            for (auto it = g_wrecks.begin(); it != g_wrecks.end();)
                it = std::find(actors, actors + count, it->first) != actors + count && IsWreck(it->first) ? std::next(it) : g_wrecks.erase(it);
        }

        void OnLeftoversAsk(const net::LeftoversAskMsg& ask)
        {
            const char* mission = MafiaSDK::GetCurrentMissionName();
            if (!game::LocalPlayer() || !mission)
                return;
            ForgetGoneWrecks();
            for (const auto& [actor, model] : g_wrecks)
            {
                net::WreckMsg wreck;
                wreck.to = ask.id;
                strncpy(wreck.mission, mission, net::kMissionLength - 1);
                strncpy(wreck.model, model.c_str(), net::kCarNameLength - 1);
                CaptureMotion(reinterpret_cast<MafiaSDK::C_Car*>(actor), wreck.motion);
                net::Send(wreck);
            }
            LOG_IF(Cars, "player %u asks what burnt out: %u wrecks", ask.id, static_cast<unsigned>(g_wrecks.size()));
        }

        void OnWreck(const net::WreckMsg& msg)
        {
            const char* mission = MafiaSDK::GetCurrentMissionName();
            if (!game::LocalPlayer() || !mission || _strnicmp(mission, msg.mission, net::kMissionLength) != 0)
                return;
            // Back after a lost connection we have it, and after a restart every client may tell the host of it
            const S_vector position = game::ToVector(msg.motion.position);
            const std::string model(msg.model, strnlen(msg.model, net::kCarNameLength));
            ForgetGoneWrecks();
            for (const auto& [actor, known] : g_wrecks)
                if (known == model && game::Distance(reinterpret_cast<MafiaSDK::C_Car*>(actor)->GetInterface()->vehicle_interface.position,
                        position) < kSameWreck)
                    return;

            // The engine makes a wreck only of a car, by exploding it: that is done here at once and in silence
            MafiaSDK::C_Car* car = CreateCar(model.c_str(), "burnt", position);
            if (!car)
                return;
            Teleport(car, msg.motion);
            game::Field<uint8_t>(car, game::kCarExplodesAlone) = 1;
            const size_t before = game::TemporaryActorCount();
            {
                const car_damage::ReplayScope replay;
                const throwables::SilenceScope silence;
                reinterpret_cast<void(__thiscall*)(void*, unsigned)>(game::kCarExplosion)(car, 0);
            }
            DeleteCar(car);
            uintptr_t* actors = nullptr;
            const size_t count = game::TemporaryActors(actors);
            const uintptr_t made = count > before && IsWreck(actors[before]) ? actors[before] : 0;
            if (made)
                Teleport(reinterpret_cast<MafiaSDK::C_Car*>(made), msg.motion);
            LOG_IF(Cars, "%s burnt out before we came, at (%.1f, %.1f, %.1f): %s", model.c_str(), position.x, position.y, position.z,
                made ? "ok" : "FAILED");
        }

        bool InitSnapshot()
        {
            net::On<net::CarAskMsg>(OnCarAsk);
            net::On<net::CarSavedMsg>(OnCarSaved);
            net::On<net::LeftoversAskMsg>(OnLeftoversAsk);
            net::On<net::WreckMsg>(OnWreck);
            return true;
        }

        void OnMissionLoaded()
        {
            g_wrecks.clear();
            for (std::vector<uint8_t>& coming : g_coming)
                coming.clear();
        }
    }

    void AskForDamage(const net::CarRef& ref)
    {
        net::CarAskMsg ask;
        ask.to = ref.owner;
        ask.car = ref;
        net::Send(ask);
    }

    void RememberWreck(MafiaSDK::C_Car* car, size_t firstNewActor)
    {
        const char* model = game::FrameModel(car->GetInterface()->entity.frame);
        uintptr_t* actors = nullptr;
        const size_t count = game::TemporaryActors(actors);
        for (size_t i = firstNewActor; model && i < count; ++i)
            if (IsWreck(actors[i]))
                g_wrecks[actors[i]] = game::WithoutDirectory(model);
    }

    const Module kSnapshotModule = {"car snapshot", InitSnapshot, nullptr, OnMissionLoaded, nullptr};

    std::vector<uint8_t> SaveCar(MafiaSDK::C_Car* car)
    {
        void* vehicle = &game::Field<uint8_t>(car, game::kCarVehicle);
        const int size = reinterpret_cast<int(__fastcall*)(void*)>(game::kVehicleSaveSize)(vehicle);
        std::vector<uint8_t> data(size > 0 ? size : 0);
        if (data.size() < kHeader
            || !reinterpret_cast<bool(__thiscall*)(void*, void*)>(game::kVehicleSave)(vehicle, data.data()))
            data.clear();
        return data;
    }

    DamageSummary Summarize(const std::vector<uint8_t>& saved)
    {
        DamageSummary summary;
        summary.bytes = saved.size();
        summary.health = Read<float>(saved, kHealth);
        const Layout layout = LayoutOf(saved);
        if (!layout.valid)
            return summary;
        for (uint32_t i = 0; i < layout.lights; ++i)
            summary.lightsBroken += Read<uint32_t>(saved, kHeader + i * kLightSize + 4) & 1;
        size_t at = layout.partsAt;
        for (uint32_t i = 0; i < layout.parts; ++i)
        {
            const uint32_t vertices = Read<uint32_t>(saved, at + kPartVertices) + Read<uint32_t>(saved, at + kPartVerticesFar);
            summary.movedVertices += vertices;
            summary.partsGone += Read<uint16_t>(saved, at + kPartFlags) & 1;
            at += kPartSize + vertices * 4;
        }
        for (uint32_t i = 0; i < layout.wheels; ++i)
        {
            const size_t wheel = layout.wheelsAt + i * kWheelSize;
            if (Read<uint32_t>(saved, wheel + kWheelFlags) & game::kWheelGone)
                ++summary.wheelsGone;
            else if (Read<float>(saved, wheel + kWheelHealth) <= 0.0f)
                ++summary.flatTyres;
        }
        return summary;
    }
}
