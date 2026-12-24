#include "roster.h"

#include <Windows.h>

#include "../language.h"
#include "../net/session.h"
#include "../notices.h"
#include "remote_players.h"
#include "skins.h"

namespace coop::roster
{
    namespace
    {
        constexpr DWORD kInterval = 2000;

        net::HostStatusMsg g_status;
        DWORD g_sentAt = 0;

        void Tell()
        {
            for (uint8_t id = 0; id < net::kMaxPlayers; ++id)
                g_status.ping[id] = net::PingOf(id);
            net::Send(g_status);
            g_sentAt = GetTickCount();
        }

        bool Init()
        {
            net::On<net::HostStatusMsg>([](const net::HostStatusMsg& msg) {
                if (msg.id == net::kHostId)
                    g_status = msg;
            });
            net::OnPlayerJoined([](uint8_t, const char*) {
                if (net::GetMode() == net::Mode::Host)
                    Tell();
            });
            net::OnPlayerLeft([](uint8_t id) {
                if (net::GetMode() == net::Mode::Client && id == net::kHostId)
                    g_status = {};  // the next one has rules of their own
            });
            return true;
        }

        void Tick(float)
        {
            if (net::GetMode() == net::Mode::Host && net::IsActive() && GetTickCount() - g_sentAt >= kInterval)
                Tell();
        }
    }

    std::vector<Line> Lines()
    {
        std::vector<Line> lines;
        for (uint8_t id = 0; id < net::kMaxPlayers; ++id)
        {
            const char* nick = id == net::LocalId() ? net::LocalNick() : players::NickOf(id);
            if (!nick[0])
                continue;
            std::string text = std::to_string(id + 1) + " " + notices::ToGameText(nick) + "  ";
            if (id == net::kHostId)
                text += notices::ToGameText(language::Pick("хост", "host"));
            else if (g_status.ping[id])
                text += std::to_string(g_status.ping[id]) + notices::ToGameText(language::Pick(" мс", " ms"));
            lines.push_back({text, skins::ColorOf(id)});
        }
        return lines;
    }

    bool PlayersHurtEachOther() { return g_status.damage != 0; }
    bool CommandsAllowed() { return net::GetMode() == net::Mode::Host || g_status.commands; }

    void AllowDamage(bool on)
    {
        g_status.damage = on;
        Tell();
    }

    void AllowCommands(bool on)
    {
        g_status.commands = on;
        Tell();
    }

    const Module kModule = {"roster", Init, Tick, nullptr, nullptr};
}
