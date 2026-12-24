#include "car_motion.h"

#include <cmath>
#include <cstddef>

#include "../log.h"

namespace coop::vehicles
{
    static_assert(offsetof(MafiaSDK::C_Vehicle_Interface, wheel_angle) + 4 == game::kVehicleSteerTarget);

    namespace
    {
        using game::ToNet;
        using game::ToVector;

        constexpr float kSnapDistance = 10.0f;
        constexpr float kParkedSnapDistance = 0.5f;
        constexpr float kSmoothing = 10.0f;
        constexpr float kMaxExtrapolation = 0.25f;  // s
        constexpr float kRestSpeed = 0.05f;          // m/s, rad/s
        constexpr float kRestDistance = 0.03f;       // m
        constexpr float kRestAlignment = 0.99996f;   // cos of about half a degree

        float Dot(const S_vector& a, const S_vector& b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
        float Dot(const net::Vec3& a, const net::Vec3& b) { return a.x * b.x + a.y * b.y + a.z * b.z; }

        S_vector Cross(const S_vector& a, const S_vector& b)
        {
            return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
        }

        // The model frame is what is drawn, and what the vehicle reads its pose from (kVehicleSyncFromFrame).
        // The engine only moves it from the physics when it updates the car, which it does not for every car
        // every frame (far away ones, cars at rest): a car we move ourselves gets the frame written directly.
        // The frame takes a direction and a roll around it: the bank of `up` away from the unrolled up.
        void WriteFrame(MafiaSDK::C_Car* car, const S_vector& position, const S_vector& forward, const S_vector& up)
        {
            MafiaSDK::I3D_Frame* frame = car->GetInterface()->entity.frame;
            if (!frame)
                return;
            S_vector right = Cross({0.0f, 1.0f, 0.0f}, forward);
            if (Dot(right, right) < 1e-6f)
                right = Cross({0.0f, 0.0f, 1.0f}, forward);
            right = game::Normalized(right);
            const S_vector unrolledUp = game::Normalized(Cross(forward, right));
            const float roll = std::atan2(Dot(up, right), Dot(up, unrolledUp));

            frame->SetWorldPos(position);
            frame->SetWorldDir(forward, roll);
            frame->Update();
            reinterpret_cast<void(__fastcall*)(void*)>(game::kVehicleSyncFromFrame)(&game::Field<uint8_t>(car, game::kCarVehicle));
        }

        // A car at rest goes to sleep: its physics and model stop following the pose we write. Without a
        // driver (traffic replicas) nothing else wakes it, so whatever the stream moves is kept awake.
        void KeepMoving(MafiaSDK::C_Car* car)
        {
            game::Field<uint32_t>(car, game::kCarVehicle + game::kVehicleFlags) |= game::kVehicleMoving;
        }
    }

    void CaptureMotion(MafiaSDK::C_Car* car, net::CarMotion& out)
    {
        const auto& vehicle = car->GetInterface()->vehicle_interface;
        out.position = ToNet(vehicle.position);
        out.forward = ToNet(vehicle.rot_forward);
        out.up = ToNet(vehicle.rot_up);
        out.velocity = ToNet(vehicle.speed);
        out.angularVelocity = ToNet(vehicle.rot_speed);
        out.wheelAngle = vehicle.wheel_angle;
        out.steerTarget = game::Field<float>(car, game::kCarVehicle + game::kVehicleSteerTarget);
        out.engineRpm = vehicle.engine_rpm;
        out.accelerating = vehicle.accelerating;
        out.brake = vehicle.break_val;
        out.handBrake = vehicle.hand_break;
        out.clutch = vehicle.clutch;
        out.gear = static_cast<int32_t>(vehicle.gear);
        out.engineOn = vehicle.engine_on;
        out.horn = vehicle.horn;
        out.siren = vehicle.siren;
    }

    void ApplyMotion(MafiaSDK::C_Car* car, const net::CarMotion& motion, float age, float dt, Follow follow)
    {
        auto& vehicle = car->GetInterface()->vehicle_interface;

        age = age > kMaxExtrapolation ? kMaxExtrapolation : age;
        const S_vector velocity = ToVector(motion.velocity);
        const S_vector position = ToVector(motion.position);
        const S_vector target = {position.x + velocity.x * age, position.y + velocity.y * age, position.z + velocity.z * age};

        // Standing still where it stands for the driver too: left to settle on its own. Writing the pose every
        // frame against the suspension's own settling makes a standing car shiver.
        const bool standing = Dot(velocity, velocity) < kRestSpeed * kRestSpeed
            && Dot(motion.angularVelocity, motion.angularVelocity) < kRestSpeed * kRestSpeed;
        const bool inPlace = game::Distance(vehicle.position, target) < kRestDistance
            && Dot(vehicle.rot_forward, ToVector(motion.forward)) > kRestAlignment;
        const bool settled = follow == Follow::Frame && standing && inPlace;
        if (!settled)
            KeepMoving(car);

        if (settled)
        {
            vehicle.speed = {};
            vehicle.rot_speed = {};
        }
        else if (game::Distance(vehicle.position, target) > kSnapDistance)
        {
            vehicle.position = target;
            vehicle.rot_forward = ToVector(motion.forward);
            vehicle.rot_up = ToVector(motion.up);
        }
        else
        {
            const float t = 1.0f - std::exp(-kSmoothing * dt);
            vehicle.position = game::Lerp(vehicle.position, target, t);
            vehicle.rot_forward = game::Normalized(game::Lerp(vehicle.rot_forward, ToVector(motion.forward), t));
            vehicle.rot_up = game::Normalized(game::Lerp(vehicle.rot_up, ToVector(motion.up), t));
        }

        if (!settled)
        {
            if (follow == Follow::Frame)
                WriteFrame(car, vehicle.position, vehicle.rot_forward, vehicle.rot_up);
            vehicle.speed = velocity;
            vehicle.rot_speed = ToVector(motion.angularVelocity);
        }
        vehicle.wheel_angle = motion.wheelAngle;
        game::Field<float>(car, game::kCarVehicle + game::kVehicleSteerTarget) = motion.steerTarget;
        vehicle.engine_rpm = motion.engineRpm;
        vehicle.accelerating = motion.accelerating;
        vehicle.break_val = motion.brake;
        vehicle.hand_break = motion.handBrake;
        vehicle.clutch = motion.clutch;
        vehicle.horn = motion.horn;
        vehicle.siren = motion.siren;

        if ((vehicle.engine_on != 0) != (motion.engineOn != 0))
            car->SetEngineOn(motion.engineOn, TRUE);
        if (static_cast<int32_t>(vehicle.gear) != motion.gear)
            car->SetGear(motion.gear);
    }

    void Teleport(MafiaSDK::C_Car* car, const net::CarMotion& motion)
    {
        auto& vehicle = car->GetInterface()->vehicle_interface;
        KeepMoving(car);
        vehicle.position = ToVector(motion.position);
        vehicle.rot_forward = ToVector(motion.forward);
        vehicle.rot_up = ToVector(motion.up);
        WriteFrame(car, vehicle.position, vehicle.rot_forward, vehicle.rot_up);
        vehicle.speed = ToVector(motion.velocity);
        vehicle.rot_speed = ToVector(motion.angularVelocity);
    }

    void PlaceAtRest(MafiaSDK::C_Car* car, const net::CarMotion& motion)
    {
        auto& vehicle = car->GetInterface()->vehicle_interface;
        const S_vector position = ToVector(motion.position);
        if (game::Distance(vehicle.position, position) <= kParkedSnapDistance)
            return;
        KeepMoving(car);
        vehicle.position = position;
        vehicle.rot_forward = ToVector(motion.forward);
        vehicle.rot_up = ToVector(motion.up);
        WriteFrame(car, vehicle.position, vehicle.rot_forward, vehicle.rot_up);
        vehicle.speed = {};
        vehicle.rot_speed = {};
    }

    MafiaSDK::C_Car* CreateCar(const char* modelFile, const char* name, const S_vector& position)
    {
        auto model = reinterpret_cast<MafiaSDK::I3D_Model*>(
            MafiaSDK::I3DGetDriver()->CreateFrame(MafiaSDK::I3D_Driver_Enum::FrameType::MODEL));
        if (!model)
            return nullptr;

        // Open() reports failure with true
        if (MafiaSDK::GetModelCache()->Open(model, modelFile, 0, nullptr, nullptr, nullptr))
        {
            LOG("cannot load car model %s", modelFile);
            return nullptr;
        }

        model->SetName(name);
        model->SetScale({1.0f, 1.0f, 1.0f});
        model->SetWorldPos(position);
        model->Update();

        auto car = reinterpret_cast<MafiaSDK::C_Car*>(game::Mission()->CreateActor(MafiaSDK::C_Mission_Enum::ObjectTypes::Car));
        car->Init(model);
        car->SetActive(1);
        game::Game()->AddTemporaryActor(car);
        return car;
    }

    void DeleteCar(MafiaSDK::C_Car* car)
    {
        game::Game()->RemoveTemporaryActor(car);
    }
}
