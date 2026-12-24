#include "profile.h"

#include <Windows.h>
#include <cstdio>
#include <cstring>
#include <intrin.h>

#include "game/engine.h"
#include "log.h"
#include "resource.h"

namespace coop::profile
{
    namespace
    {
        constexpr char kName[] = "MafiaCoop";

        // Keys: DirectInput's codes
        constexpr uint16_t kKeyW = 0x11, kKeyR = 0x13, kKeyT = 0x14, kKeyA = 0x1E, kKeyS = 0x1F, kKeyD = 0x20, kKeyG = 0x22, kKeySpace = 0x39;
        constexpr uint16_t kMouseMiddle = 4;

        struct Binding { int control; uint16_t device, code; };

        // What differs from the game's own defaults. The gears leave A, which steers now, and Z beside it for two keys
        // nothing else has. The handbrake stays on space: the controls of a car and on foot are two separate sets.
        constexpr Binding kBindings[] = {
            {game::kControlJump, game::kDeviceKey, kKeySpace},
            {game::kControlJump + game::kControlSecondary, game::kDeviceNone, 0},
            {game::kControlReload, game::kDeviceKey, kKeyR},
            {game::kControlSniper, game::kDeviceMouse, kMouseMiddle},
            {game::kControlAccelerate, game::kDeviceKey, kKeyW},
            {game::kControlBrake, game::kDeviceKey, kKeyS},
            {game::kControlSteerLeft, game::kDeviceKey, kKeyA},
            {game::kControlSteerRight, game::kDeviceKey, kKeyD},
            {game::kControlGearUp, game::kDeviceKey, kKeyT},
            {game::kControlGearDown, game::kDeviceKey, kKeyG},
        };

        // As a profile has them after the whole game
        constexpr uint32_t kFreeRideAll = 3;          // the city, the countryside and Free Ride Extreme
        constexpr uint32_t kFreeRideCarsAll = 0xFFFFF;
        constexpr uint32_t kRaceCarsAll = 0x1DDFFF;

        void* LoadSave() { return reinterpret_cast<void*>(game::kLoadSave); }

        const char* NameOf(const uint8_t* profile) { return reinterpret_cast<const char*>(profile + game::kProfileName); }

        bool Find(uint32_t& index)
        {
            const auto* begin = game::Field<const uint8_t*>(LoadSave(), game::kProfiles);
            const auto* end = game::Field<const uint8_t*>(LoadSave(), game::kProfiles + 4);
            for (index = 0; begin + index * game::kProfileSize < end; ++index)
                if (_stricmp(NameOf(begin + index * game::kProfileSize), kName) == 0)
                    return true;
            return false;
        }

        // The start of every chapter of the story (tools/scripts/pack_saves.py): uint slot, uint size, the file itself.
        // Never over a file that is there.
        void WriteSaves(uint32_t number)
        {
            HMODULE module = nullptr;
            GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                reinterpret_cast<const char*>(&WriteSaves), &module);
            const HRSRC resource = FindResourceA(module, MAKEINTRESOURCEA(IDR_SAVES), RT_RCDATA);
            const auto* at = resource ? static_cast<const uint8_t*>(LockResource(LoadResource(module, resource))) : nullptr;
            const auto* end = at ? at + SizeofResource(module, resource) : nullptr;
            int written = 0, failed = 0;
            while (at + 8 <= end)
            {
                uint32_t slot, size;
                memcpy(&slot, at, 4);
                memcpy(&size, at + 4, 4);
                at += 8;
                char path[MAX_PATH];
                sprintf_s(path, "savegame\\mafia%03u.%03u", number, slot);
                const HANDLE file = CreateFileA(path, GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
                DWORD done = 0;
                const bool ok = file != INVALID_HANDLE_VALUE && WriteFile(file, at, size, &done, nullptr) && done == size;
                if (file != INVALID_HANDLE_VALUE)
                    CloseHandle(file);
                ++(ok ? written : failed);
                at += size;
            }
            LOG("profile: %d saved games written, %d not", written, failed);
        }

        // The game has just set its defaults and no profile is loaded yet: ours on top of them go to the new file, which
        // the game then loads like any other
        bool Create()
        {
            void* loadSave = LoadSave();
            if (!reinterpret_cast<bool(__fastcall*)(void*, void*, const char*)>(game::kProfileCreate)(loadSave, nullptr, kName))
                return false;
            auto* bindings = &game::Field<game::ControlBinding>(loadSave, game::kLoadSaveBindings);
            for (const Binding& binding : kBindings)
                bindings[binding.control] = {game::kAxisFull, binding.device, binding.code, 0};
            game::Field<uint32_t>(loadSave, game::kLoadSaveFreeRide) = kFreeRideAll;
            game::Field<uint32_t>(loadSave, game::kLoadSaveFreeRideCars) = kFreeRideCarsAll;
            game::Field<uint32_t>(loadSave, game::kLoadSaveRaceCars) = kRaceCarsAll;
            reinterpret_cast<void(__fastcall*)(void*, void*)>(game::kProfileSave)(loadSave, nullptr);

            const uint32_t number = game::Field<uint32_t>(loadSave, game::kLoadSaveProfile + game::kProfileNumber);
            LOG("profile: \"%s\" made, savegame\\mafia%03u.sav", kName, number);
            WriteSaves(number);
            return true;
        }

        // Every load of a profile unbinds the sniper mode: the game takes "no other control has this key" (-1) for "yes".
        // Ours keeps it.
        using FindBindingFn = int(__fastcall*)(void*, void*, int, const game::ControlBinding*, bool, int);
        FindBindingFn g_findBinding = nullptr;

        int __fastcall FindBindingHook(void* loadSave, void* edx, int index, const game::ControlBinding* binding, bool anyHalf, int other)
        {
            const auto caller = reinterpret_cast<uintptr_t>(_ReturnAddress());
            const int found = g_findBinding(loadSave, edx, index, binding, anyHalf, other);
            if (found == -1 && caller == game::kProfileLoadSniperReturn
                && _stricmp(NameOf(&game::Field<uint8_t>(loadSave, game::kLoadSaveProfile)), kName) == 0)
                return 0;
            return found;
        }

        bool Init()
        {
            return game::Hook(game::kFindBinding, &FindBindingHook, &g_findBinding);
        }
    }

    void Select()
    {
        uint32_t index = 0;
        if (!Find(index))
        {
            if (!Create())  // chooses it as well
                LOG("profile: could not make \"%s\"", kName);
            return;
        }
        LOG("profile: \"%s\"", kName);
        reinterpret_cast<void(__fastcall*)(void*, void*, uint32_t)>(game::kProfileSelect)(LoadSave(), nullptr, index);
    }

    const Module kModule = {"profile", Init, nullptr, nullptr, nullptr};
}
