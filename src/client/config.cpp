#include "config.h"

#include "log.h"

#include <Windows.h>
#include <shellapi.h>
#include <cstdlib>
#include <cstring>
#include <string>

namespace coop
{
    namespace
    {
        std::string IniPath()
        {
            char path[MAX_PATH];
            GetModuleFileNameA(nullptr, path, MAX_PATH);
            char* slash = strrchr(path, '\\');
            strcpy(slash ? slash + 1 : path, "MafiaCoop.ini");
            return path;
        }

        std::string ReadString(const std::string& ini, const char* section, const char* key, const std::string& fallback)
        {
            char value[256];
            GetPrivateProfileStringA(section, key, fallback.c_str(), value, sizeof(value), ini.c_str());
            return value;
        }

        net::Mode ParseMode(const std::string& text, net::Mode fallback)
        {
            if (_stricmp(text.c_str(), "host") == 0)
                return net::Mode::Host;
            if (_stricmp(text.c_str(), "client") == 0)
                return net::Mode::Client;
            if (_stricmp(text.c_str(), "off") == 0)
                return net::Mode::Off;
            return fallback;
        }

        std::string Narrow(const wchar_t* text)
        {
            char buffer[256];
            WideCharToMultiByte(CP_UTF8, 0, text, -1, buffer, sizeof(buffer), nullptr, nullptr);
            return buffer;
        }

        // The ini is in the system's code page, everything of ours in UTF-8
        std::string ToUtf8(const std::string& text)
        {
            wchar_t wide[256];
            return MultiByteToWideChar(CP_ACP, 0, text.c_str(), -1, wide, 256) ? Narrow(wide) : text;
        }

        void ApplyCommandLine(Config& config)
        {
            int argc = 0;
            LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
            if (!argv)
                return;

            for (int i = 1; i + 1 < argc; ++i)
            {
                const std::string key = Narrow(argv[i]);
                const std::string value = Narrow(argv[i + 1]);
                if (key == "-coop")
                    config.net.mode = ParseMode(value, config.net.mode);
                else if (key == "-connect")
                    config.net.address = value;
                else if (key == "-port")
                    config.net.port = static_cast<uint16_t>(atoi(value.c_str()));
                else if (key == "-nick")
                    config.net.nick = value;
                else if (key == "-password")
                    config.net.password = value;
                else if (key == "-mode")
                    config.net.gameMode = value == "story" ? net::GameMode::Story : net::GameMode::Walk;
                else if (key == "-autostart")
                    config.autostart = value;
                else if (key == "-fullscreen")
                {
                    config.display.windowed = true;
                    config.display.borderless = value != "0";
                }
                else if (key == "-size")
                {
                    int width = 0, height = 0;
                    if (sscanf(value.c_str(), "%dx%d", &width, &height) == 2 && width >= 640 && height >= 480)
                    {
                        config.display.windowed = true;
                        config.display.width = width;
                        config.display.height = height;
                    }
                }
                else if (key == "-lang")
                    config.language = value;
                else if (key == "-background")
                    config.display.background = value != "0";
                else
                    continue;
                ++i;
            }
            LocalFree(argv);
        }
    }

    Config LoadConfig()
    {
        const std::string ini = IniPath();
        Config config;

        config.display.windowed = GetPrivateProfileIntA("Display", "Windowed", config.display.windowed, ini.c_str()) != 0;
        config.display.width = GetPrivateProfileIntA("Display", "Width", config.display.width, ini.c_str());
        config.display.height = GetPrivateProfileIntA("Display", "Height", config.display.height, ini.c_str());

        config.net.mode = ParseMode(ReadString(ini, "Net", "Mode", "off"), net::Mode::Off);
        config.net.address = ReadString(ini, "Net", "Address", config.net.address);
        config.net.port = static_cast<uint16_t>(GetPrivateProfileIntA("Net", "Port", config.net.port, ini.c_str()));
        config.net.nick = ToUtf8(ReadString(ini, "Net", "Nickname", config.net.nick));
        config.net.password = ToUtf8(ReadString(ini, "Net", "Password", ""));
        config.trafficCars = static_cast<float>(atof(ReadString(ini, "Traffic", "Cars", "2.5").c_str()));
        config.pedestrians = static_cast<float>(atof(ReadString(ini, "Traffic", "Pedestrians", "2.5").c_str()));
        config.view.detail = static_cast<float>(atof(ReadString(ini, "View", "Detail", "100").c_str()));
        config.view.distance = static_cast<float>(atof(ReadString(ini, "View", "Distance", "2000").c_str()));

        config.fonts = GetPrivateProfileIntA("Text", "Fonts", 1, ini.c_str()) != 0;
        config.language = ReadString(ini, "Text", "Language", config.language);
        config.chatKey = ReadString(ini, "Chat", "Key", config.chatKey);
        config.devTools = GetPrivateProfileIntA("Dev", "Tools", 0, ini.c_str()) != 0;

        ApplyCommandLine(config);
        if (config.net.mode == net::Mode::Host)
            config.net.place = config.autostart == "menu" ? "" : config.autostart;
        return config;
    }

    void LoadLogCategories()
    {
        const std::string ini = IniPath();
        constexpr const char* kNames[] = {"Puppets", "Cars", "Damage", "Traffic", "Net", "Weapons", "Shots", "Police", "Rails", "Bridges", "View"};
        static_assert(sizeof(kNames) / sizeof(kNames[0]) == static_cast<int>(log::Category::Count));
        for (int i = 0; i < static_cast<int>(log::Category::Count); ++i)
            log::Enable(static_cast<log::Category>(i), GetPrivateProfileIntA("Log", kNames[i], 0, ini.c_str()) != 0);
    }
}
