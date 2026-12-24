#include "log.h"

#include <Windows.h>
#include <cstdarg>
#include <cstdio>
#include <mutex>
#include <share.h>

namespace coop::log
{
    static FILE* g_file = nullptr;
    static std::mutex g_mutex;
    static bool g_enabled[static_cast<int>(Category::Count)] = {};

    void Open()
    {
        char path[MAX_PATH];
        GetModuleFileNameA(nullptr, path, MAX_PATH);
        char* slash = strrchr(path, '\\');
        char* name = slash ? slash + 1 : path;

        // Several game instances can run from one folder while testing: the first takes
        // MafiaCoop.log, the next ones MafiaCoop.2.log, MafiaCoop.3.log...
        for (int instance = 1; instance <= 8 && !g_file; ++instance)
        {
            if (instance == 1)
                strcpy(name, "MafiaCoop.log");
            else
                sprintf(name, "MafiaCoop.%d.log", instance);
            g_file = _fsopen(path, "w", _SH_DENYWR);
        }
    }

    void Close()
    {
        std::lock_guard lock(g_mutex);
        if (g_file)
            fclose(g_file);
        g_file = nullptr;
    }

    void Write(const char* fmt, ...)
    {
        std::lock_guard lock(g_mutex);
        if (!g_file)
            return;

        SYSTEMTIME t;
        GetLocalTime(&t);
        fprintf(g_file, "[%02d:%02d:%02d.%03d] ", t.wHour, t.wMinute, t.wSecond, t.wMilliseconds);

        va_list args;
        va_start(args, fmt);
        vfprintf(g_file, fmt, args);
        va_end(args);

        fputc('\n', g_file);
        fflush(g_file);
    }

    void Enable(Category category, bool enabled)
    {
        g_enabled[static_cast<int>(category)] = enabled;
    }

    bool Enabled(Category category)
    {
        return g_enabled[static_cast<int>(category)];
    }
}
