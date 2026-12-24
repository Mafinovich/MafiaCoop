#include "engine.h"


#include <MinHook.h>
#include <cmath>
#include <cstring>

#include "../arms.h"
#include "../vehicles/railways.h"

namespace coop::game
{
    MafiaSDK::C_Mission* Mission()
    {
        return MafiaSDK::GetMission();
    }

    MafiaSDK::C_Game* Game()
    {
        MafiaSDK::C_Mission* mission = Mission();
        return mission ? mission->GetGame() : nullptr;
    }

    MafiaSDK::C_Player* LocalPlayer()
    {
        MafiaSDK::C_Game* game = Game();
        return game ? game->GetLocalPlayer() : nullptr;
    }

    MafiaSDK::I3D_Frame** CameraSlot()
    {
        const auto game = *reinterpret_cast<const uintptr_t*>(kGame);
        const auto scene = game ? Field<uintptr_t>(reinterpret_cast<void*>(game), kGameScene) : 0;
        return scene ? &Field<MafiaSDK::I3D_Frame*>(reinterpret_cast<void*>(scene), kSceneCamera) : nullptr;
    }

    bool CameraPosition(S_vector& position)
    {
        MafiaSDK::I3D_Frame** camera = CameraSlot();
        if (!camera || !*camera)
            return false;
        position = (*camera)->GetInterface()->position;
        return true;
    }

    namespace
    {
        void* VehicleOf(const void* human, int type)
        {
            void* vehicle = human ? Field<void*>(human, kHumanCar) : nullptr;
            return vehicle && Field<int>(vehicle, kActorType) == type ? vehicle : nullptr;
        }
    }

    MafiaSDK::C_Car* CarOf(const void* human) { return static_cast<MafiaSDK::C_Car*>(VehicleOf(human, kActorCar)); }
    void* RailwayOf(const void* human) { return VehicleOf(human, kActorRailway); }
    bool IsRailway(const void* actor) { return actor && Field<int>(actor, kActorType) == kActorRailway; }

    const char* FrameName(const void* frame)
    {
        return frame ? Field<const char*>(frame, kFrameName) : nullptr;
    }

    const char* FrameModel(const void* frame)
    {
        return frame ? Field<const char*>(frame, kFrameModel) : nullptr;
    }

    const char* WithoutDirectory(const char* path)
    {
        const char* slash = strrchr(path, '\\');
        return slash ? slash + 1 : path;
    }

    MafiaSDK::C_Human* CreateHuman(const char* modelFile, const char* name, const S_vector& position)
    {
        auto model = reinterpret_cast<MafiaSDK::I3D_Model*>(
            MafiaSDK::I3DGetDriver()->CreateFrame(MafiaSDK::I3D_Driver_Enum::FrameType::MODEL));
        if (!model)
            return nullptr;

        // Open() reports failure with true
        if (MafiaSDK::GetModelCache()->Open(model, modelFile, 0, nullptr, nullptr, nullptr))
            return nullptr;

        model->SetName(name);
        model->SetScale({1.0f, 1.0f, 1.0f});
        model->SetWorldPos(position);
        model->Update();

        auto human = reinterpret_cast<MafiaSDK::C_Human*>(Mission()->CreateActor(MafiaSDK::C_Mission_Enum::ObjectTypes::Enemy));
        human->Init(model);
        human->SetBehavior(MafiaSDK::C_Human_Enum::BehaviorStates::DoesntReactOnWeapon);
        human->SetActive(1);
        Game()->AddTemporaryActor(human);
        human->GetInterface()->entity.position = position;
        return human;
    }

    void DeleteHuman(MafiaSDK::C_Human* human)
    {
        // A deleted actor must not stay registered in a car seat
        if (CarOf(human))
            human->Intern_FromCar();
        railways::LetGo(human);
        arms::Forget(human);
        Game()->RemoveTemporaryActor(human);
    }

    bool Hook(uintptr_t target, void* detour, void** original)
    {
        auto address = reinterpret_cast<void*>(target);
        return MH_CreateHook(address, detour, original) == MH_OK && MH_EnableHook(address) == MH_OK;
    }

    float Distance(const S_vector& a, const S_vector& b)
    {
        const float dx = a.x - b.x, dy = a.y - b.y, dz = a.z - b.z;
        return std::sqrt(dx * dx + dy * dy + dz * dz);
    }

    bool IsFinite(const S_vector& v) { return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z); }

    float Distance2D(const S_vector& a, const S_vector& b)
    {
        const float dx = a.x - b.x, dz = a.z - b.z;
        return std::sqrt(dx * dx + dz * dz);
    }

    size_t TemporaryActors(uintptr_t*& begin)
    {
        MafiaSDK::C_Game* game = Game();
        begin = game ? Field<uintptr_t*>(game, kGameActors) : nullptr;
        return begin ? static_cast<size_t>(Field<uintptr_t*>(game, kGameActors + 4) - begin) : 0;
    }

    bool IsActorOfType(uintptr_t actor, int type)
    {
        return actor && Field<int32_t>(reinterpret_cast<void*>(actor), kActorType) == type;
    }

    std::vector<uintptr_t> ActorsOfType(int type)
    {
        std::vector<uintptr_t> found;
        const auto add = [&](const uintptr_t* begin, const uintptr_t* end) {
            for (; begin && begin < end; ++begin)
                if (IsActorOfType(*begin, type))
                    found.push_back(*begin);
        };
        add(Field<uintptr_t*>(Mission(), kMissionActors), Field<uintptr_t*>(Mission(), kMissionActors + 4));
        uintptr_t* actors = nullptr;
        const size_t count = TemporaryActors(actors);
        add(actors, actors + count);
        return found;
    }

    S_vector Lerp(const S_vector& a, const S_vector& b, float t)
    {
        return {a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t, a.z + (b.z - a.z) * t};
    }

    S_vector Normalized(const S_vector& v)
    {
        const float length = std::sqrt(v.x * v.x + v.y * v.y + v.z * v.z);
        return length > 1e-4f ? S_vector{v.x / length, v.y / length, v.z / length} : v;
    }

    void TurnFrame(MafiaSDK::I3D_Frame* frame, const S_vector& position, const S_vector& facing)
    {
        if (!frame)
            return;
        const S_vector flat = Normalized({facing.x, 0.0f, facing.z});
        frame->SetWorldPos(position);
        frame->SetDir(flat, 0.0f);
        frame->UpdateWMatrixProc();
    }
}
