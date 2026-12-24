#include "events.h"

#include <Windows.h>

#include <cstdio>
#include <string>
#include <vector>

#include "combat.h"
#include "game/engine.h"
#include "language.h"
#include "log.h"
#include "net/session.h"
#include "notices.h"
#include "players/remote_players.h"
#include "players/skins.h"

namespace coop::events
{
    namespace
    {
        using language::Pick;

        constexpr uint32_t kColor = 0xD0D0D0;
        constexpr float kSeconds = 8.0f;
        constexpr DWORD kArrivalMs = 1500;  // those the host names right after letting us in were here before
        constexpr DWORD kBlameMs = 5000;    // whoever hurt us last has killed us, unless it was long ago

        std::string g_nicks[net::kMaxPlayers];  // in the game's code page; the others' lists forget a player who leaves
        DWORD g_arrivedAt = 0;
        bool g_lostHost = false;
        bool g_turnedOut = false;  // by the host: notices.cpp says why, and we do not come back

        // Nobody reads them while the game loads or shows a menu
        struct Line
        {
            std::string text;
            uint32_t color;
        };
        std::vector<Line> g_waiting;

        // `format` in UTF-8 with a %s for each name, the names in the game's code page
        void Say(const char* format, uint32_t color = kColor, const std::string& first = "", const std::string& second = "")
        {
            char text[256];
            snprintf(text, sizeof(text), notices::ToGameText(format).c_str(), first.c_str(), second.c_str());
            g_waiting.push_back({text, color});
        }

        std::string NameOf(uint8_t id)
        {
            return id == net::LocalId() ? notices::ToGameText(net::LocalNick()) : id < net::kMaxPlayers ? g_nicks[id] : "";
        }

        void OnJoined(uint8_t id, const char* nick)
        {
            if (id >= net::kMaxPlayers)
                return;
            g_nicks[id] = notices::ToGameText(nick);
            if (net::GetMode() == net::Mode::Client && id == net::kHostId)
            {
                g_arrivedAt = GetTickCount();
                Say(g_lostHost ? Pick("Связь восстановлена, хост %s", "Back in the game, the host is %s")
                               : Pick("Вы в игре, хост %s", "You are in the game, the host is %s"), skins::ColorOf(id), g_nicks[id]);
                g_lostHost = g_turnedOut = false;
            }
            else if (net::GetMode() == net::Mode::Host || GetTickCount() - g_arrivedAt > kArrivalMs)
                Say(Pick("%s заходит в игру", "%s joins the game"), skins::ColorOf(id), g_nicks[id]);
            else
                Say(Pick("Здесь уже %s", "%s is here already"), skins::ColorOf(id), g_nicks[id]);
        }

        void OnLeft(uint8_t id)
        {
            if (net::GetMode() == net::Mode::Client && id == net::kHostId)
            {
                g_lostHost = true;
                if (!g_turnedOut)
                    Say(Pick("Связь с хостом потеряна, подключаемся снова", "The host is lost, connecting again"));
            }
            else if (!g_lostHost)  // with the host everybody goes
                Say(Pick("%s выходит из игры", "%s leaves the game"), skins::ColorOf(id), NameOf(id));
        }

        void SayDeath(uint8_t victim, net::DeathCause cause, uint8_t killer)
        {
            const std::string dead = NameOf(victim), by = NameOf(killer);
            if (dead.empty())
                return;
            const bool known = !by.empty() && killer != victim;
            // No gender and no cases: the nick is as it is
            switch (cause)
            {
            case net::DeathCause::Car:
                return known ? Say(Pick("%s погибает под машиной, за рулём %s", "%s is run over by %s"), kColor, dead, by)
                             : Say(Pick("%s погибает под машиной", "%s is run over"), kColor, dead);
            case net::DeathCause::Explosion:
                return known ? Say(Pick("%s погибает при взрыве, виновник %s", "%s is blown up by %s"), kColor, dead, by)
                             : Say(Pick("%s погибает при взрыве", "%s dies in an explosion"), kColor, dead);
            case net::DeathCause::Police:
                return Say(Pick("%s погибает от рук полиции", "%s is killed by the police"), kColor, dead);
            case net::DeathCause::People:
                return Say(Pick("%s погибает в перестрелке", "%s is killed in a fight"), kColor, dead);
            default:
                return known ? Say(Pick("%s погибает, виновник %s", "%s is killed by %s"), kColor, dead, by)
                             : Say(Pick("%s погибает", "%s dies"), kColor, dead);
            }
        }

        void OnStatus(const net::HostStatusMsg& msg)
        {
            static bool known = false, damage = true, commands = true;
            if (msg.id != net::kHostId)
                return;
            if (known && damage != (msg.damage != 0))
                Say(msg.damage ? Pick("Хост: урон между игроками включён", "The host: players hurt each other")
                               : Pick("Хост: урон между игроками выключен", "The host: players do not hurt each other"));
            if (known && commands != (msg.commands != 0))
                Say(msg.commands ? Pick("Хост: команды разрешены всем", "The host: commands are for everybody")
                                 : Pick("Хост: команды только у хоста", "The host: commands are the host's only"));
            known = true;
            damage = msg.damage != 0;
            commands = msg.commands != 0;
        }

        // Our player's death is ours to tell
        void WatchOurDeath()
        {
            static bool alive = false;
            const void* const player = game::LocalPlayer();
            const bool now = player && game::Field<float>(player, game::kHumanHealth) > 0.0f;
            if (alive && player && !now)
            {
                const combat::Harm& harm = combat::LastHarm();
                net::DeathMsg msg;
                if (harm.at && GetTickCount() - harm.at < kBlameMs)
                {
                    msg.cause = harm.cause;
                    msg.killer = harm.player;
                }
                LOG("we died: cause %u, player %u", static_cast<unsigned>(msg.cause), msg.killer);
                net::Send(msg);
                SayDeath(net::LocalId(), msg.cause, msg.killer);
            }
            alive = now;
        }

        bool Init()
        {
            net::OnPlayerJoined(OnJoined);
            net::OnPlayerLeft(OnLeft);
            net::OnRefused([](net::Refusal) { g_turnedOut = true; });
            net::On<net::DeathMsg>([](const net::DeathMsg& msg) { SayDeath(msg.id, msg.cause, msg.killer); });
            net::On<net::HostStatusMsg>(OnStatus);
            return true;
        }

        void Tick(float)
        {
            if (!game::LocalPlayer())
                return;
            if (net::IsActive())
                WatchOurDeath();
            for (const Line& line : g_waiting)
                notices::ShowLine(line.text.c_str(), line.color, kSeconds);
            g_waiting.clear();
        }
    }

    const Module kModule = {"events", Init, Tick, nullptr, nullptr};
}
