#include "skins.h"

#include <cstring>

#include "../game/engine.h"
#include "../language.h"
#include "../log.h"
#include "../net/session.h"

namespace coop::skins
{
    namespace
    {
        using game::Field;

        // All of a2.dta (tools/scripts/list_dta.py), none unpacked by us; each looked at in the game
        const std::vector<Skin> kSkins = {
            {"Tommy.i3d", "Tommy in a suit", "Томми в костюме", 0},
            {"TommyHAT.i3d", "Tommy in a hat", "Томми в шляпе", 0},
            {"TommyCOATHAT.i3d", "Tommy in a coat", "Томми в пальто", 0},
            {"TommyRUKAV.i3d", "Tommy in a shirt", "Томми в рубашке", 0},
            {"TommyTAXIDRIVER.i3d", "Tommy the taxi driver", "Томми таксист", 0},
            {"TommySAILOR.i3d", "Tommy the sailor", "Томми моряк", 0},
            {"TommyRACER.i3d", "Tommy the racer", "Томми гонщик", 0},
            {"TommyDELNIK.i3d", "Tommy the worker", "Томми рабочий", 0},
            {"TommyBOXER.i3d", "Tommy the boxer", "Томми боксер", 0},
            {"TommyFREERIDER.i3d", "Tommy in a white cap", "Томми в белой кепке", 0},
            {"TommyOLD.i3d", "Old Tommy", "Старый Томми", 0},
            {"Paulie.i3d", "Paulie", "Поли", 1},
            {"PaulieCOATHAT.i3d", "Paulie in a coat", "Поли в пальто", 1},
            {"Sam.i3d", "Sam", "Сэм", 1},
            {"SamCOATHAT.i3d", "Sam in a coat", "Сэм в пальто", 1},
            {"Salieri2.i3d", "Don Salieri", "Дон Сальери", 1},
            {"frank.i3d", "Frank", "Фрэнк", 1},
            {"Ralph.i3d", "Ralph", "Ральф", 1},
            {"VincenzoLOW.i3d", "Vincenzo", "Винченцо", 1},
            {"Luigi.i3d", "Luigi", "Луиджи", 1},
            {"Sarah2LOW.i3d", "Sarah", "Сара", 1},
            {"SalMan02K.i3d", "Salieri's man", "Человек Сальери", 1},
            {"SalMan05.i3d", "A young man of the family", "Молодой из семьи", 1},
            {"MorelloLOW.i3d", "Morello", "Морелло", 2},
            {"Sergio.i3d", "Sergio Morello", "Серджио Морелло", 2},
            {"Carlo.i3d", "Carlo in his pants", "Карло в трусах", 2},
            {"Gangster01.i3d", "Gangster in a suit", "Гангстер в костюме", 2},
            {"Gangster05.i3d", "Gangster in a hat", "Гангстер в шляпе", 2},
            {"Enemy01.i3d", "Gangster in a trench coat", "Гангстер в плаще", 2},
            {"Enemy12.i3d", "Gangster in a black coat", "Гангстер в черном пальто", 2},
            {"Hoolig01.i3d", "Hooligan", "Хулиган", 2},
            {"Hoolig04.i3d", "Hooligan in a cap", "Хулиган в кепке", 2},
            {"Biff.i3d", "Biff", "Биф", 2},
            {"Joe.i3d", "Joe", "Джо", 2},
            {"Tony.i3d", "Tony", "Тони", 2},
            {"pol01.i3d", "Policeman", "Полицейский", 3},
            {"pol11.i3d", "Fat policeman", "Толстый полицейский", 3},
            {"Detektiv01.i3d", "Detective", "Детектив", 3},
            {"Hasic01.i3d", "Fireman", "Пожарный", 3},
            {"LifeG01.i3d", "Lifeguard", "Спасатель", 3},
            {"Guard01.i3d", "Guard in a tuxedo", "Охранник в смокинге", 3},
            {"PortGuard01.i3d", "Port guard", "Сторож порта", 3},
            {"pumpar01.i3d", "Petrol station man", "Заправщик", 3},
            {"Vypravci.i3d", "Station master", "Начальник станции", 3},
            {"waiter01.i3d", "Waiter", "Официант", 3},
            {"Barman01.i3d", "Barman", "Бармен", 3},
            {"Czena01.i3d", "Girl in a jacket", "Девушка в жакете", 4},
            {"Czena05.i3d", "Lady in red", "Дама в красном", 4},
            {"Czena08.i3d", "Lady in a dress", "Дама в платье", 4},
            {"Alice1.i3d", "Alice", "Алиса", 4},
            {"Berta.i3d", "Berta", "Берта", 4},
            {"Knez.i3d", "Priest", "Священник", 4},
            {"pianist1.i3d", "Pianist", "Пианист", 4},
            {"sailor01.i3d", "Seaman", "Матрос", 4},
            {"Homeless01.i3d", "Tramp", "Бродяга", 4},
            {"Delnik01.i3d", "Worker", "Рабочий", 4},
            {"Lucas.i3d", "Lucas Bertone", "Лукас Бертоне", 4},
            {"Politik.i3d", "Politician", "Политик", 4},
            {"civil31.i3d", "Farmer", "Фермер", 4},
            {"recep.i3d", "Receptionist", "Портье", 4},
        };

        // By the player's number, in kSkins
        constexpr const char* kDefaults[] = {"Tommy.i3d", "Paulie.i3d", "Sam.i3d", "SalMan02K.i3d"};
        static_assert(sizeof(kDefaults) / sizeof(kDefaults[0]) == net::kMaxPlayers);

        int g_ours = kOwn;                   // kept through a restart and a lost connection
        int g_theirs[net::kMaxPlayers] = {kOwn, kOwn, kOwn, kOwn};
        std::string g_missions;              // the model the mission gave us, before we changed

        int DefaultOf(uint8_t id)
        {
            for (size_t i = 0; i < kSkins.size(); ++i)
                if (_stricmp(kSkins[i].model, kDefaults[id < net::kMaxPlayers ? id : 0]) == 0)
                    return static_cast<int>(i);
            return 0;
        }

        void Tell()
        {
            net::SkinMsg msg;
            msg.skin = static_cast<int16_t>(g_ours);
            net::Send(msg);
        }

        // Yellow as the game's own arrow; away from the map's paper, the radar's blue glass and the game's red and blue marks
        constexpr uint32_t kColors[] = {0xFFFF3F, 0x4CE04C, 0xFF8C1A, 0xFF6AD5};
        static_assert(sizeof(kColors) / sizeof(kColors[0]) == net::kMaxPlayers);

        std::string g_look;  // DevCommand

        bool Wears(MafiaSDK::C_Human* human, const char* model)
        {
            const char* now = game::FrameModel(human->GetInterface()->entity.frame);
            return now && _stricmp(game::WithoutDirectory(now), model) == 0;
        }

        // The engine's own change of clothes, as the missions' scripts do it, but for its first step: that one makes
        // everybody forget the player (the police and the gangsters after them too), and the frame stays the same here
        void Wear(MafiaSDK::C_Human* human, const char* model)
        {
            reinterpret_cast<void(__thiscall*)(void*, const char*, bool)>(game::kHumanChangeModel)(human, model, true);
            // Its hands are new ones and it stands: the weapon goes into them, whoever sits is seated again
            human->ChangeWeaponModel();
            const int seat = Field<int32_t>(human, game::kHumanSeat);
            if (MafiaSDK::C_Car* car = game::CarOf(human); car && seat >= 0)
                human->Intern_UseCar(car, seat);
        }

        // Between animations: a get in or out, a tram, a death (a burnt body has a model of its own) are left alone
        bool CanChange(MafiaSDK::C_Human* human)
        {
            const auto* object = human->GetInterface();
            return object->entity.frame && object->health > 0.0f && !object->carLeavingOrEntering && !game::RailwayOf(human)
                && !Field<uint8_t>(human, game::kHumanChangingWeapon);
        }

        void Tick(float)
        {
            MafiaSDK::C_Player* player = game::LocalPlayer();
            if (!player)
                return;
            const char* model = g_look.empty() ? nullptr : g_look.c_str();
            auto* human = reinterpret_cast<MafiaSDK::C_Human*>(player);
            if (!model && g_ours != kOwn && net::GetGameMode() == net::GameMode::Walk)
                model = kSkins[g_ours].model;
            else if (!model && net::IsActive() && net::LocalId() != net::kHostId)
                model = ModelOf(net::LocalId());
            else if (!model && net::IsActive() && !g_missions.empty())  // the host: Tommy as the mission dresses him. With the host
                                                                        // lost we stay as we were
                model = g_missions.c_str();
            if (!model || Wears(human, model) || !CanChange(human))
                return;
            if (g_missions.empty())
                if (const char* now = game::FrameModel(human->GetInterface()->entity.frame))
                    g_missions = game::WithoutDirectory(now);
            Wear(human, model);
            const bool worn = Wears(human, model);
            LOG("we are %s now%s: %s", model, game::CarOf(human) ? ", in the car" : "", worn ? "ok" : "FAILED");
            if (!worn && !g_look.empty())
                g_look.clear();
            else if (!worn)
                g_ours = kOwn;
        }

        void OnMissionLoaded()
        {
            g_look.clear();
            g_missions.clear();
        }

        void OnPlayerLeft(uint8_t id)
        {
            if (id < net::kMaxPlayers)
                g_theirs[id] = kOwn;
        }

        bool Init()
        {
            net::On<net::SkinMsg>([](const net::SkinMsg& msg) {
                if (msg.id < net::kMaxPlayers && msg.skin >= kOwn && msg.skin < static_cast<int>(kSkins.size()))
                    g_theirs[msg.id] = msg.skin;
            });
            net::OnPlayerJoined([](uint8_t, const char*) {  // everybody tells a newcomer, and we tell a host found again
                if (g_ours != kOwn)
                    Tell();
            });
            return true;
        }
    }

    const char* ModelOf(uint8_t id)
    {
        const int chosen = id == net::LocalId() ? g_ours : id < net::kMaxPlayers ? g_theirs[id] : kOwn;
        return kSkins[chosen == kOwn ? DefaultOf(id) : chosen].model;
    }

    void Follow(uint8_t id, MafiaSDK::C_Human* puppet)
    {
        // Once a change: a model that did not come would be tried every frame
        static struct { void* puppet; const char* model; } done[net::kMaxPlayers] = {};
        const char* const model = ModelOf(id);
        if ((done[id].puppet == puppet && done[id].model == model) || !CanChange(puppet))
            return;
        done[id] = {puppet, model};
        if (Wears(puppet, model))
            return;
        Wear(puppet, model);
        LOG("player %u is %s now%s: %s", id, model, game::CarOf(puppet) ? ", in the car" : "", Wears(puppet, model) ? "ok" : "FAILED");
    }

    const char* GroupName(int group)
    {
        switch (group)
        {
        case 0: return language::Pick("Томми", "Tommy");
        case 1: return language::Pick("Семья Сальери", "Salieri's family");
        case 2: return language::Pick("Враги и бандиты", "Enemies and gangsters");
        case 3: return language::Pick("Полиция и службы", "Police and services");
        default: return language::Pick("Горожане", "Townspeople");
        }
    }

    const std::vector<Skin>& All() { return kSkins; }
    int Chosen() { return g_ours; }
    const Skin& Default() { return kSkins[DefaultOf(net::LocalId())]; }

    void Choose(int index)
    {
        g_ours = index;
        Tell();
    }

    uint32_t ColorOf(uint8_t id) { return kColors[id < net::kMaxPlayers ? id : 0]; }

    void DevCommand(const std::string& word)
    {
        if (word.rfind("look", 0) == 0)
            g_look = word.substr(4) + ".i3d";
        else if (const int number = word.rfind("skin", 0) == 0 ? atoi(word.c_str() + 4) : 0; number > 0 && number <= static_cast<int>(kSkins.size()))
            Choose(number - 1);
    }

    const Module kModule = {"skins", Init, Tick, OnMissionLoaded, OnPlayerLeft};
}
