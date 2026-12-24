#include "game_version.h"

#include <Windows.h>

namespace coop
{
    static constexpr DWORD kSteamTimeDateStamp = 0x72454562;
    static constexpr DWORD kSteamSizeOfImage = 0x002DAD76;

    bool IsSupportedGameBuild()
    {
        auto base = reinterpret_cast<const BYTE*>(GetModuleHandleA(nullptr));
        auto dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
        auto nt = reinterpret_cast<const IMAGE_NT_HEADERS32*>(base + dos->e_lfanew);

        return reinterpret_cast<DWORD>(base) == 0x00400000
            && nt->FileHeader.TimeDateStamp == kSteamTimeDateStamp
            && nt->OptionalHeader.SizeOfImage == kSteamSizeOfImage;
    }
}
