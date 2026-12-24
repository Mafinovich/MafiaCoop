#include "notices.h"

#include <Windows.h>

#include "game/engine.h"
#include "language.h"
#include "log.h"
#include "net/session.h"

namespace coop::notices
{
    namespace
    {
        void OnRefused(net::Refusal reason)
        {
            if (reason == net::Refusal::Full)
                Show(language::Pick("Мест нет: у хоста уже все игроки", "No room: the host has all the players"));
            else if (reason == net::Refusal::Password)
                Show(language::Pick("Не подошёл пароль этой игры", "The password of this game is another one"));
            else if (reason == net::Refusal::Kicked)
                Show(language::Pick("Хост исключил вас из игры", "The host has turned you out of the game"));
            else if (reason == net::Refusal::Version)
                Show(language::Pick("У хоста другая версия мода", "The host has another version of the mod"));
        }

        bool Init()
        {
            net::OnRefused(OnRefused);
            return true;
        }
    }

    void Show(const char* text, uint32_t color)
    {
        ShowLine(ToGameText(text).c_str(), color, 5.0f);  // as long as the game's own
    }

    char Drawable(char letter)
    {
        const auto code = static_cast<unsigned char>(letter);
        return code == 0xB8 ? '\xE5' : code == 0xA8 ? '\xC5' : letter;
    }

    std::string ToGameText(const char* utf8)
    {
        wchar_t wide[256] = {};
        char line[256] = {};
        MultiByteToWideChar(CP_UTF8, 0, utf8, -1, wide, 255);
        WideCharToMultiByte(kGameCodePage, 0, wide, -1, line, 255, "?", nullptr);
        for (char& letter : line)
            letter = Drawable(letter);
        return line;
    }

    void ShowLine(const char* gameText, uint32_t color, float seconds)
    {
        void* const hud = reinterpret_cast<void*>(game::kHud);
        reinterpret_cast<void(__thiscall*)(void*, const char*, uint32_t)>(game::kHudAddLine)(
            hud, std::string(gameText).substr(0, kLineLength).c_str(), color);
        auto& console = game::Field<game::HudConsole>(hud, game::kHudConsole);
        if (console.count)
            console.seconds[(console.first + console.count - 1) % game::kHudConsoleLines] = seconds;
    }

    const Module kModule = {"notices", Init, nullptr, nullptr, nullptr};
}
