#include "multi_instance.h"

#include <Windows.h>
#include <MinHook.h>
#include <cstdio>
#include <cstring>

#include "log.h"

namespace coop::multi_instance
{
    namespace
    {
        constexpr const char* kGameMutex = "Mafia Launcher Super Mutex Shit";

        using CreateMutexAFn = HANDLE(WINAPI*)(LPSECURITY_ATTRIBUTES, BOOL, LPCSTR);
        CreateMutexAFn g_createMutexA = nullptr;

        HANDLE WINAPI CreateMutexAHook(LPSECURITY_ATTRIBUTES attributes, BOOL initialOwner, LPCSTR name)
        {
            if (name && strcmp(name, kGameMutex) == 0)
            {
                char unique[128];
                sprintf(unique, "%s #%lu", kGameMutex, GetCurrentProcessId());
                LOG("single-instance mutex renamed to \"%s\"", unique);
                return g_createMutexA(attributes, initialOwner, unique);
            }
            return g_createMutexA(attributes, initialOwner, name);
        }
    }

    bool InstallHooks()
    {
        LPVOID target = nullptr;
        return MH_CreateHookApiEx(L"kernel32", "CreateMutexA", reinterpret_cast<LPVOID>(&CreateMutexAHook),
                   reinterpret_cast<LPVOID*>(&g_createMutexA), &target) == MH_OK
            && MH_EnableHook(target) == MH_OK;
    }
}
