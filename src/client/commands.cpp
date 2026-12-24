#include "commands.h"

#include <Windows.h>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <sstream>
#include <vector>

#include "chat.h"
#include "combat.h"
#include "game/engine.h"
#include "language.h"
#include "log.h"
#include "net/session.h"
#include "notices.h"
#include "players/remote_players.h"
#include "players/roster.h"
#include "players/skins.h"
#include "police.h"
#include "traffic/traffic.h"
#include "vehicles/car_motion.h"
#include "vehicles/free_place.h"
#include "vehicles/remote_cars.h"

namespace coop::commands
{
    namespace
    {
        using game::Field;
        using language::Pick;

        constexpr uint32_t kColor = 0xE8D9A0;
        constexpr float kAnswerSeconds = 10.0f, kListSeconds = 25.0f;
        constexpr size_t kListLines = 4;          // of the five the game keeps: the last one says how to go on
        constexpr size_t kMostCars = 5;           // a player's: every game keeps all of them
        constexpr DWORD kOutOfCarMs = 400;        // on foot between two cars, so that the others see us leave the first
        constexpr DWORD kStandingInterval = 1000;
        constexpr float kSlow = 3.0f;             // m/s
        constexpr float kDrop = 0.5f;             // m above the ground: a car's own height over it is not known
        constexpr int kSeats = 4;

        // --- text: everything is in the game's code page, 1251 ---

        std::string Game(const char* utf8) { return notices::ToGameText(utf8); }

        bool IsCyrillic(char letter)
        {
            const auto code = static_cast<unsigned char>(letter);
            return code >= 0xC0 || code == 0xA8 || code == 0xB8;
        }

        std::string Lower(std::string text)
        {
            for (char& letter : text)
            {
                const auto code = static_cast<unsigned char>(letter);
                if ((code >= 'A' && code <= 'Z') || (code >= 0xC0 && code <= 0xDF))
                    letter = static_cast<char>(code + 0x20);
                else if (code == 0xA8)
                    letter = static_cast<char>(0xB8);
            }
            return text;
        }

        // The same keys in the other layout
        std::string OtherLayout(std::string text)
        {
            static const std::string latin = "qwertyuiop[]asdfghjkl;'zxcvbnm,.`";
            static const std::string cyrillic = Game("йцукенгшщзхъфывапролджэячсмитьбюё");
            for (char& letter : text)
            {
                if (const size_t at = cyrillic.find(letter); at != std::string::npos)
                    letter = latin[at];
                else if (const size_t key = latin.find(letter); key != std::string::npos)
                    letter = cyrillic[key];
            }
            return text;
        }

        std::vector<std::string> Words(const std::string& text)
        {
            std::istringstream stream(text);
            std::vector<std::string> words;
            for (std::string word; stream >> word;)
                words.push_back(word);
            return words;
        }

        void SayGame(const std::string& line, float seconds = kAnswerSeconds) { notices::ShowLine(line.c_str(), kColor, seconds); }
        void Say(const char* russian, const char* english, float seconds = kAnswerSeconds) { SayGame(Game(Pick(russian, english)), seconds); }

        // Items side by side, as many as a line takes; a page is kListLines of those
        void SayList(const std::vector<std::string>& items, int page = 1, const std::string& command = "")
        {
            std::vector<std::string> lines;
            for (const std::string& item : items)
            {
                if (!lines.empty() && lines.back().size() + 2 + item.size() <= notices::kLineLength)
                    lines.back() += ", " + item;
                else
                    lines.push_back(item);
            }
            const int pages = static_cast<int>((lines.size() + kListLines - 1) / kListLines);
            page = std::clamp(page, 1, std::max(pages, 1));
            for (size_t i = (page - 1) * kListLines; i < lines.size() && i < page * kListLines; ++i)
                SayGame(lines[i], kListSeconds);
            if (pages < 2)
                return;
            char more[128];
            snprintf(more, sizeof(more), Game(Pick("Страница %d из %d, дальше: %s %d", "Page %d of %d, next: %s %d")).c_str(), page, pages,
                command.c_str(), page % pages + 1);
            SayGame(more, kListSeconds);
        }

        // --- our player ---

        MafiaSDK::C_Human* Us() { return reinterpret_cast<MafiaSDK::C_Human*>(game::LocalPlayer()); }

        bool Busy()
        {
            if (Field<float>(Us(), game::kHumanHealth) <= 0.0f)
                Say("Не сейчас: вы погибли", "Not now: you are dead");
            else if (game::RailwayOf(Us()) || Us()->GetInterface()->carLeavingOrEntering)
                Say("Не сейчас: сначала выйдите", "Not now: get out first");
            else
                return false;
            return true;
        }

        bool Drives(MafiaSDK::C_Car* car) { return car && car->GetOwner(game::kDriverSeat) == reinterpret_cast<unsigned long>(Us()); }

        // The car we drive, or an answer that there is none
        MafiaSDK::C_Car* DrivenCar()
        {
            MafiaSDK::C_Car* car = game::CarOf(Us());
            if (Drives(car))
                return car;
            Say("Для этого надо сидеть за рулём", "You have to be at the wheel for that");
            return nullptr;
        }

        // --- cars ---

        struct Model
        {
            int number;
            std::string id, name;
        };

        // The game's own table of cars, tables\carindex.def; the first record is empty
        std::vector<Model> Models()
        {
            std::vector<Model> models;
            const auto count = *reinterpret_cast<const uint32_t*>(game::kCarTable);
            const char* const cars = *reinterpret_cast<const char* const*>(game::kCarTable + 4);
            for (uint32_t i = 1; cars && i < count; ++i)
            {
                const char* const car = cars + i * game::kCarTableSize;
                const std::string id(car, strnlen(car, 0x20)), name(car + game::kCarTableName, strnlen(car + game::kCarTableName, 0x20));
                if (!id.empty() && !name.empty())
                    models.push_back({static_cast<int>(i), id, name});
            }
            return models;
        }

        std::vector<std::string> Listed(const std::vector<Model>& models)
        {
            std::vector<std::string> items;
            for (const Model& model : models)
                items.push_back(std::to_string(model.number) + " " + model.name);
            return items;
        }

        // By its number, by the table's name for it, or by words of its name
        std::vector<Model> FindModels(const std::string& wanted)
        {
            const std::vector<std::string> words = Words(Lower(wanted));
            std::vector<Model> found;
            for (const Model& model : Models())
            {
                const std::string id = Lower(model.id), name = Lower(model.name);
                if (words.size() == 1 && (words[0] == std::to_string(model.number) || words[0] == id || words[0] == name))
                    return {model};
                if (std::all_of(words.begin(), words.end(), [&](const std::string& word) {
                        return id.find(word) != std::string::npos || name.find(word) != std::string::npos;
                    }))
                    found.push_back(model);
            }
            // The whole name of one may be a part of another's
            for (const Model& model : found)
                if (Lower(model.name) == Lower(wanted))
                    return {model};
            return found;
        }

        // The cars made by our commands, the oldest first. By name: the engine may have deleted one by itself
        std::vector<net::CarRef> g_made;
        unsigned g_number = 0;  // never starts again: the others may still have the last mission's

        MafiaSDK::C_Car* CarOfRef(const net::CarRef& ref) { return static_cast<MafiaSDK::C_Car*>(vehicles::FindCar(ref)); }

        bool IsEmpty(MafiaSDK::C_Car* car)
        {
            for (int seat = 0; seat < kSeats; ++seat)
                if (car->GetOwner(seat))
                    return false;
            const auto enters = [car](void* human) {
                return human && static_cast<MafiaSDK::C_Human*>(human)->GetInterface()->carLeavingOrEntering == static_cast<void*>(car);
            };
            if (enters(Us()))
                return false;
            for (uint8_t id = 0; id < net::kMaxPlayers; ++id)
                if (enters(players::PuppetOf(id)))
                    return false;
            return true;
        }

        void Remove(size_t index)
        {
            net::MadeCarMsg msg;
            msg.car = g_made[index];
            msg.gone = 1;
            if (MafiaSDK::C_Car* car = CarOfRef(msg.car))
                vehicles::DeleteCar(car);
            net::Send(msg);
            LOG("commands: our car \"%s\" is removed", msg.car.name);
            g_made.erase(g_made.begin() + index);
        }

        bool RemoveOldestEmpty()
        {
            for (size_t i = 0; i < g_made.size(); ++i)
            {
                MafiaSDK::C_Car* car = CarOfRef(g_made[i]);
                if (car && !IsEmpty(car))
                    continue;
                Remove(i);
                return true;
            }
            return false;
        }

        // Room for a car near `from`, on the ground
        bool FindPlace(const S_vector& from, const S_vector& forward, float ahead, S_vector& place)
        {
            const S_vector right = {forward.z, 0.0f, -forward.x};
            const struct { float ahead, right; } tries[] = {{ahead, 0}, {ahead, 4}, {ahead, -4}, {0, 5}, {0, -5}, {-ahead, 0}, {ahead + 5, 0},
                {-ahead, 4}, {-ahead, -4}, {-ahead - 5, 0}};
            for (const auto& at : tries)
            {
                place = vehicles::Along(vehicles::Along(from, forward, at.ahead), right, at.right);
                float ground = 0.0f;
                if (!vehicles::Ground(place, ground) || vehicles::Occupied(place, nullptr))
                    continue;
                place.y = ground;
                const S_vector way = {place.x - from.x, 0.0f, place.z - from.z};
                const float distance = std::sqrt(way.x * way.x + way.z * way.z);
                const S_vector middle = {from.x, from.y + 0.6f, from.z}, there = {place.x, ground + 0.6f, place.z};
                if (vehicles::WallBetween(middle, game::Normalized(way), distance + 1.0f)
                    || vehicles::WallBetween(there, forward, 2.8f) || vehicles::WallBetween(there, forward, -2.8f))
                    continue;
                return true;
            }
            return false;
        }

        // A car to make as soon as we are out of the one we sat in
        struct Order
        {
            bool waits = false;
            DWORD at = 0;
            std::string model, name;    // the file, and what to call it in the answer
            bool replaces = false;      // of the same kind, in the same place: a repair
            net::CarRef old;
            net::CarMotion pose;
            S_vector from = {}, forward = {};
            float ahead = 0.0f;
        };
        Order g_order;

        void Make(const Order& order)
        {
            net::CarMotion pose;
            if (order.replaces)
            {
                pose.position = order.pose.position;
                pose.forward = order.pose.forward;
                pose.up = order.pose.up;
                for (size_t i = 0; i < g_made.size(); ++i)
                    if (strcmp(g_made[i].name, order.old.name) == 0)
                    {
                        Remove(i);
                        break;
                    }
            }
            else
            {
                S_vector place;
                if (!FindPlace(order.from, order.forward, order.ahead, place))
                    return Say("Здесь нет места для машины", "No room for a car here");
                pose.position = {place.x, place.y + kDrop, place.z};
                pose.forward = game::ToNet(order.forward);
                pose.up = {0.0f, 1.0f, 0.0f};
            }

            net::CarRef ref;
            ref.owner = net::LocalId();
            snprintf(ref.name, sizeof(ref.name), "made%u_%u", net::LocalId(), ++g_number);
            strncpy(ref.model, order.model.c_str(), sizeof(ref.model) - 1);
            MafiaSDK::C_Car* car = vehicles::CreateCar(order.model.c_str(), ref.name, game::ToVector(pose.position));
            if (!car)
                return Say("Такой модели в игре нет", "The game has no such model");
            vehicles::Teleport(car, pose);
            auto* const vehicle = &Field<uint8_t>(car, game::kCarVehicle);
            Field<float>(vehicle, game::kVehicleFuel) = Field<float>(vehicle, game::kVehicleTank);
            g_made.push_back(ref);

            // A driver has nothing in his hands
            if (Field<uint16_t>(Us()->GetInventory(), game::kInventoryItems))
                Us()->Do_Holster();
            Us()->Intern_UseCar(car, game::kDriverSeat);
            LOG("commands: car \"%s\" (%s) at (%.1f, %.1f, %.1f), %u of ours", ref.name, ref.model, pose.position.x, pose.position.y,
                pose.position.z, static_cast<unsigned>(g_made.size()));
            if (order.replaces)
                Say("Машина как новая", "The car is as good as new");
            else
                SayGame(order.name);
        }

        // Out of the car first, if we sit in one
        void Place(Order order)
        {
            if (MafiaSDK::C_Car* car = game::CarOf(Us()))
            {
                net::CarMotion motion;
                vehicles::CaptureMotion(car, motion);
                const S_vector speed = game::ToVector(motion.velocity);
                if (game::Distance(speed, {}) > kSlow)
                    return Say("Сначала остановитесь", "Stop first");
                order.from = game::ToVector(motion.position);
                order.forward = game::ToVector(motion.forward);
                order.ahead = 7.0f;
                Us()->Intern_FromCar();
                order.at = GetTickCount() + kOutOfCarMs;
            }
            else
            {
                const auto& entity = Us()->GetInterface()->entity;
                order.from = entity.position;
                order.forward = entity.rotation;
                order.ahead = 4.5f;
                order.at = GetTickCount();
            }
            order.forward = game::Normalized({order.forward.x, 0.0f, order.forward.z});
            order.waits = true;
            g_order = order;
        }

        void Car(const std::string& wanted)
        {
            if (Busy() || g_order.waits)
                return;
            std::vector<Model> found;
            if (wanted.empty())
            {
                const std::vector<Model> all = Models();
                if (!all.empty())
                    found.push_back(all[GetTickCount() % all.size()]);
            }
            else if ((found = FindModels(wanted)).empty())
                found = FindModels(OtherLayout(Lower(wanted)));
            if (found.empty())
                return Say("Такой машины нет. Список: /cars", "No such car. The list: /cars");
            if (found.size() > 1)
            {
                Say("Таких несколько, вот первые. Напишите /car и номер:", "There are several, the first are here. Type /car and a number:",
                    kListSeconds);
                std::vector<std::string> items = Listed(found);
                items.resize(std::min(items.size(), kListLines));  // the rest is for /cars with the same words
                return SayList(items);
            }
            if (g_made.size() >= kMostCars && !RemoveOldestEmpty())
                return Say("Все ваши машины заняты, больше нельзя", "All your cars are taken, no more of them");
            Order order;
            order.model = found[0].id + "00.i3d";
            order.name = found[0].name;
            Place(order);
        }

        void Cars(const std::string& argument)
        {
            // Words to look for, then the page
            std::vector<std::string> words = Words(Lower(argument));
            const int page = words.empty() ? 1 : atoi(words.back().c_str());
            if (page > 0 && !words.empty())
                words.pop_back();
            std::string wanted;
            for (const std::string& word : words)
                wanted += (wanted.empty() ? "" : " ") + word;
            std::vector<Model> found = FindModels(wanted);  // nothing to look for: all of them
            if (found.empty())
                found = FindModels(wanted = OtherLayout(wanted));
            if (found.empty())
                return Say("Такой машины нет", "No such car");
            SayList(Listed(found), page, wanted.empty() ? "/cars" : "/cars " + wanted);
        }

        bool IsMade(const net::CarRef& ref)
        {
            return ref.owner == net::LocalId() && ref.kind == net::EntityKind::None
                && std::any_of(g_made.begin(), g_made.end(), [&](const net::CarRef& made) { return strcmp(made.name, ref.name) == 0; });
        }

        void Fix(const std::string&)
        {
            if (Busy() || g_order.waits)
                return;
            MafiaSDK::C_Car* car = DrivenCar();
            if (!car)
                return;
            Order order;
            vehicles::DescribeCarRef(car, order.old);
            if (!IsMade(order.old))
                return Say("Чинится только ваша машина из /car", "Only your own car from /car can be repaired");
            for (int seat = 1; seat < kSeats; ++seat)
                if (car->GetOwner(seat))
                    return Say("Сначала высадите пассажиров", "Let the passengers out first");
            vehicles::CaptureMotion(car, order.pose);
            order.replaces = true;
            order.model = order.old.model;
            Place(order);
        }

        void Flip(const std::string&)
        {
            MafiaSDK::C_Car* car = Busy() ? nullptr : DrivenCar();
            if (!car)
                return;
            net::CarMotion motion;
            vehicles::CaptureMotion(car, motion);
            S_vector forward = game::Normalized({motion.forward.x, 0.0f, motion.forward.z});
            if (std::fabs(forward.x) + std::fabs(forward.z) < 0.1f)
                forward = {0.0f, 0.0f, 1.0f};  // it stands on its nose
            motion.forward = game::ToNet(forward);
            motion.up = {0.0f, 1.0f, 0.0f};
            motion.position.y += 0.8f;
            motion.velocity = motion.angularVelocity = {};
            vehicles::Teleport(car, motion);
            Say("Машина на колёсах", "The car is on its wheels");
        }

        void Delete(const std::string&)
        {
            size_t removed = 0;
            for (size_t i = g_made.size(); i--;)
            {
                MafiaSDK::C_Car* car = CarOfRef(g_made[i]);
                if (car && !IsEmpty(car))
                    continue;
                Remove(i);
                ++removed;
            }
            char text[96];
            snprintf(text, sizeof(text), Pick("Убрано ваших машин: %u, занятых осталось: %u", "Your cars removed: %u, taken ones left: %u"),
                static_cast<unsigned>(removed), static_cast<unsigned>(g_made.size()));
            SayGame(Game(text));
        }

        // --- weapons: id, loaded and spare rounds after the game's tables\predmety.def ---

        struct Weapon
        {
            const char* english;  // the first name is the one shown
            const char* russian;
            S_GameItem item;
        };

        constexpr Weapon kWeapons[] = {
            {"bat", "бита", {4, 0, 0, 0}},
            {"knife", "нож", {3, 0, 0, 0}},
            {"knuckles", "кастет", {2, 0, 0, 0}},
            {"crowbar", "лом", {25, 0, 0, 0}},
            {"colt 1911", "кольт", {9, 7, 35, 0}},
            {"revolver", "револьвер", {6, 6, 30, 0}},
            {"magnum", "магнум", {7, 6, 30, 0}},
            {"police", "полицейский", {8, 6, 30, 0}},
            {"thompson tommy", "томпсон томми", {10, 50, 200, 0}},
            {"shotgun", "дробовик", {11, 8, 32, 0}},
            {"sawnoff", "обрез", {12, 2, 30, 0}},
            {"rifle springfield", "винтовка", {13, 5, 30, 0}},
            {"sniper mosin", "снайперка мосинка", {14, 5, 30, 0}},
            {"molotov", "молотов", {5, 5, 0, 0}},  // the count is the loaded rounds
            {"grenade", "граната", {15, 5, 0, 0}},
        };
        constexpr int kKit[] = {4, 9, 10, 11, 5, 15};

        std::string FirstWord(const std::string& names) { return names.substr(0, names.find(' ')); }

        bool HasWeapon(int id)
        {
            const void* const inventory = Us()->GetInventory();
            for (int i = 0; i < game::kInventoryItemCount; ++i)
                if (Field<uint16_t>(inventory, game::kInventoryItems + i * sizeof(S_GameItem)) == id)
                    return true;
            return false;
        }

        // With all its rounds, instead of the one we have
        bool Give(const S_GameItem& item)
        {
            if (HasWeapon(item.weaponId))
                Us()->G_Inventory_RemoveWeapon(static_cast<short>(item.weaponId));
            Us()->G_Inventory_AddItem(item);
            return HasWeapon(item.weaponId);
        }

        const Weapon* FindWeapon(const std::string& wanted)
        {
            const Weapon* begins = nullptr;
            for (const Weapon& weapon : kWeapons)
                for (const std::string& name : Words(std::string(weapon.english) + " " + Game(weapon.russian)))
                {
                    if (name == wanted)
                        return &weapon;
                    if (!begins && wanted.size() > 2 && name.compare(0, wanted.size(), wanted) == 0)
                        begins = &weapon;
                }
            return begins;
        }

        void Guns(const std::string&)
        {
            std::vector<std::string> items;
            for (const Weapon& weapon : kWeapons)
                items.push_back(language::IsRussian() ? FirstWord(Game(weapon.russian)) : FirstWord(weapon.english));
            items.push_back(Game(Pick("всё", "all")));
            SayList(items);
        }

        void Gun(const std::string& argument)
        {
            if (argument.empty())
                return Guns(argument);
            if (Busy())
                return;
            const std::string wanted = FirstWord(Lower(argument)), other = OtherLayout(wanted);
            for (const std::string& word : {wanted, other})
                if (word == "all" || word == Game("всё") || word == Game("все"))
                {
                    int given = 0;
                    for (const int id : kKit)
                        for (const Weapon& weapon : kWeapons)
                            if (weapon.item.weaponId == id)
                                given += Give(weapon.item);
                    LOG("commands: %d weapons of the kit given", given);
                    return Say("Оружие выдано", "You have the weapons");
                }
            const Weapon* weapon = FindWeapon(wanted);
            if (!weapon)
                weapon = FindWeapon(other);
            if (!weapon)
                return Say("Такого оружия нет. Список: /guns", "No such weapon. The list: /guns");
            const bool given = Give(weapon->item);
            LOG("commands: weapon %d %s", weapon->item.weaponId, given ? "given" : "does not fit");
            if (!given)
                return Say("Не помещается: выбросьте что-нибудь", "It does not fit: drop something");
            SayGame(Game(Pick("Выдано: ", "You have it: ")) + (language::IsRussian() ? FirstWord(Game(weapon->russian)) : FirstWord(weapon->english)));
        }

        // --- health: the most of every value since the mission began is the whole of it ---

        float g_most[game::kHumanHealthValues] = {};

        void WatchHealth()
        {
            for (int i = 0; i < game::kHumanHealthValues; ++i)
                g_most[i] = std::max(g_most[i], Field<float>(Us(), game::kHumanHealth + i * sizeof(float)));
        }

        void Heal(const std::string&)
        {
            if (Field<float>(Us(), game::kHumanHealth) <= 0.0f)
                return (void)Busy();
            g_most[0] = std::max(g_most[0], Field<float>(Us(), game::kHumanHealthMax));
            for (int i = 0; i < game::kHumanHealthValues; ++i)
                Field<float>(Us(), game::kHumanHealth + i * sizeof(float)) = g_most[i];
            combat::ShowLocalHealth();
            Say("Вы здоровы", "You are healthy");
        }

        // --- the police ---

        // On the host. `id`: whose wish it is
        void Wish(uint8_t id, bool wanted)
        {
            const bool ours = id == net::LocalId();
            void* const human = ours ? static_cast<void*>(Us()) : players::PuppetOf(id);
            const bool done = human && (wanted ? police::Want(human) : police::Pardon(human));
            LOG("commands: player %u, police %s: %s", id, wanted ? "on" : "off", done ? "done" : "not possible now");
            S_vector place;
            // They come in the police cars of traffic close by, and there may be none for minutes
            if (done && wanted)
                traffic::MakePoliceCar(!ours && players::RemotePosition(id, place) ? &place : nullptr);
            if (ours && !done)
                Say("Сейчас не выйдет: полиции нет или она занята вами", "Not now: there are no police, or they have you");
        }

        void Police(bool wanted)
        {
            if (Field<float>(Us(), game::kHumanHealth) <= 0.0f)
                return (void)Busy();
            if (wanted)
                Say("Полиция едет за вами", "The police are after you");
            else
                Say("Полиция о вас забыла", "The police have forgotten you");
            if (net::GetMode() == net::Mode::Host)
                return Wish(net::LocalId(), wanted);
            net::PoliceWishMsg msg;
            msg.wanted = wanted;
            net::Send(msg);
        }

        void Cops(const std::string&) { Police(true); }
        void Clear(const std::string&) { Police(false); }

        // --- the other players: numbered from 1, as the skins are ---

        bool IsHere(uint8_t id) { return id != net::LocalId() && players::NickOf(id)[0]; }

        void Players(const std::string&)
        {
            for (const roster::Line& line : roster::Lines())
                notices::ShowLine(line.text.c_str(), line.color, kAnswerSeconds);
        }

        // By number or by a part of the nick; nothing: the only other one. kNoPlayer: none or several
        uint8_t FindPlayer(const std::string& wanted)
        {
            uint8_t found = players::kNoPlayer;
            for (uint8_t id = 0; id < net::kMaxPlayers; ++id)
            {
                if (!IsHere(id))
                    continue;
                if (wanted == std::to_string(id + 1))
                    return id;
                if (Lower(Game(players::NickOf(id))).find(wanted) == std::string::npos)
                    continue;
                if (found != players::kNoPlayer)
                    return players::kNoPlayer;
                found = id;
            }
            return found;
        }

        // Or an answer that there is no such
        uint8_t AskedPlayer(const std::string& argument)
        {
            uint8_t id = FindPlayer(Lower(argument));
            if (id == players::kNoPlayer)
                id = FindPlayer(OtherLayout(Lower(argument)));
            if (id == players::kNoPlayer)
                Say("Кто? Нужен номер или ник: /players", "Who? A number or a nick is needed: /players");
            return id;
        }

        // --- how we look ---

        std::string SkinName(const skins::Skin& skin) { return Game(Pick(skin.russian, skin.english)); }

        std::string Numbered(int index) { return std::to_string(index + 1) + " " + SkinName(skins::All()[index]); }

        // Places in skins::All(): by the number, or by words of the names in either language; the model's name only whole
        std::vector<int> FindSkins(const std::string& wanted)
        {
            const std::vector<std::string> words = Words(Lower(wanted));
            std::vector<int> found;
            for (int i = 0; i < static_cast<int>(skins::All().size()) && !words.empty(); ++i)
            {
                const skins::Skin& skin = skins::All()[i];
                const std::string names[] = {Lower(Game(skin.russian)), Lower(skin.english), Lower(skin.model)};
                if (words[0] == std::to_string(i + 1) || Lower(wanted) == names[0] || Lower(wanted) == names[1] || Lower(wanted) + ".i3d" == names[2])
                    return {i};
                if (std::all_of(words.begin(), words.end(), [&](const std::string& word) {
                        return names[0].find(word) != std::string::npos || names[1].find(word) != std::string::npos;
                    }))
                    found.push_back(i);
            }
            return found;
        }

        // A page is a group: whom to look for is known at once
        void Skins(const std::string& argument)
        {
            std::vector<int> found = FindSkins(argument);
            const int page = argument.empty() ? 1 : atoi(argument.c_str());
            std::vector<std::string> items;
            if (!page)
            {
                if (found.empty())
                    found = FindSkins(OtherLayout(Lower(argument)));
                if (found.empty())
                    return Say("Такого скина нет. Список: /skins", "No such skin. The list: /skins");
                for (const int index : found)
                    items.push_back(Numbered(index));
                return SayList(items);
            }
            const int group = std::clamp(page, 1, skins::kGroups) - 1;
            char head[128];
            snprintf(head, sizeof(head), Game(Pick("%s (%d из %d). Надеть: /skin номер. Дальше: /skins %d",
                "%s (%d of %d). Put on: /skin number. Next: /skins %d")).c_str(), Game(skins::GroupName(group)).c_str(), group + 1, skins::kGroups,
                (group + 1) % skins::kGroups + 1);
            SayGame(head, kListSeconds);
            for (int i = 0; i < static_cast<int>(skins::All().size()); ++i)
                if (skins::All()[i].group == group)
                    items.push_back(Numbered(i));
            SayList(items);
        }

        void Skin(const std::string& argument)
        {
            const std::string own = SkinName(skins::Default());
            if (argument.empty())
            {
                const std::string now = skins::Chosen() == skins::kOwn ? own : SkinName(skins::All()[skins::Chosen()]);
                SayGame(Game(Pick("Сейчас вы: ", "You are now: ")) + now, kListSeconds);
                Say("/skin 7 - по номеру, /skin моряк - по имени", "/skin 7 - by the number, /skin sailor - by the name", kListSeconds);
                Say("/skins - список: 1 Томми, 2 Семья, 3 Враги,", "/skins - the list: 1 Tommy, 2 The family, 3 Enemies,", kListSeconds);
                Say("4 Полиция и службы, 5 Горожане. Группа: /skins 4", "4 Police and services, 5 Townspeople. A group: /skins 4", kListSeconds);
                return SayGame(Game(Pick("/skin свой - вернуть обычный: ", "/skin my - back to your usual one: ")) + own, kListSeconds);
            }
            if (Busy())
                return;
            const std::string word = Lower(argument), other = OtherLayout(word);
            const auto is = [&](const char* name) { return word == name || other == name; };
            if (is("my") || is("own") || is("default") || word == Game("свой") || word == Game("обычный") || other == Game("свой"))
            {
                skins::Choose(skins::kOwn);
                return SayGame(Game(Pick("Вы снова ", "You are again ")) + own);
            }
            std::vector<int> found = FindSkins(argument);
            if (found.empty())
                found = FindSkins(other);
            if (found.empty())
                return Say("Такого скина нет. Список: /skins", "No such skin. The list: /skins");
            if (found.size() > 1)
            {
                Say("Таких несколько. Напишите /skin и номер:", "There are several. Type /skin and a number:", kListSeconds);
                std::vector<std::string> items;
                for (const int index : found)
                    items.push_back(Numbered(index));
                return SayList(items);
            }
            skins::Choose(found[0]);
            SayGame(Game(Pick("Теперь вы: ", "You are now: ")) + SkinName(skins::All()[found[0]]));
        }

        void Go(const std::string& argument)
        {
            if (Busy() || g_order.waits)
                return;
            const uint8_t id = AskedPlayer(argument);
            if (id == players::kNoPlayer)
                return;
            S_vector target, facing;
            if (!players::RemotePose(id, target, facing))
                return Say("Этого игрока сейчас нет в городе", "This player is not in the city now");

            MafiaSDK::C_Car* car = game::CarOf(Us());
            S_vector place;
            const bool found = FindPlace(target, facing, Drives(car) ? 7.0f : 2.0f, place);
            if (Drives(car))
            {
                if (!found)
                    return Say("Рядом с ним нет места для машины", "No room for a car near them");
                net::CarMotion motion;
                vehicles::CaptureMotion(car, motion);
                motion.position = {place.x, place.y + kDrop, place.z};
                motion.forward = game::ToNet(facing);
                motion.up = {0.0f, 1.0f, 0.0f};
                motion.velocity = motion.angularVelocity = {};
                vehicles::Teleport(car, motion);
            }
            else
            {
                if (car)
                    Us()->Intern_FromCar();
                if (!found)
                    place = target;
                auto& entity = Us()->GetInterface()->entity;
                entity.position = {place.x, place.y + 0.3f, place.z};
                entity.rotation = facing;
            }
            LOG("commands: to player %u, (%.1f, %.1f, %.1f), %s", id, place.x, place.y, place.z, car ? "from a car" : "on foot");
        }

        // --- the chat's own ---

        void Me(const std::string& argument)
        {
            if (argument.empty())
                return Say("Напишите, что вы делаете: /me смотрит на мост", "Say what you do: /me looks at the bridge");
            chat::Say(argument, true);
        }

        void Private(const std::string& argument)
        {
            const size_t space = argument.find(' ');
            const uint8_t id = AskedPlayer(argument.substr(0, space));
            if (id == players::kNoPlayer)
                return;
            const size_t text = argument.find_first_not_of(' ', space);
            if (space == std::string::npos || text == std::string::npos)
                return Say("Пустое сообщение: /pm 2 привет", "An empty message: /pm 2 hello");
            chat::SayTo(id, argument.substr(text));
        }

        // --- the host's own ---

        bool IsHost()
        {
            if (net::GetMode() == net::Mode::Host)
                return true;
            Say("Это может только хост", "Only the host can do that");
            return false;
        }

        void Kick(const std::string& argument)
        {
            if (!IsHost())
                return;
            // Not "the only other one": nobody is turned out by a mistake
            if (argument.empty())
                return Say("Кого? /kick 2 или /kick ник", "Whom? /kick 2 or /kick nick");
            const uint8_t id = AskedPlayer(argument);
            if (id != players::kNoPlayer)
                net::Kick(id);
        }

        // "on", "off", or the other way round
        bool Wanted(const std::string& argument, bool now)
        {
            const std::string word = FirstWord(Lower(argument)), other = OtherLayout(word);
            const auto is = [&](const char* english, const char* russian) { return word == english || word == Game(russian) || other == english; };
            return is("on", "вкл") ? true : is("off", "выкл") ? false : !now;
        }

        void Pvp(const std::string& argument)
        {
            if (!IsHost())
                return;
            const bool on = Wanted(argument, roster::PlayersHurtEachOther());
            roster::AllowDamage(on);
            if (on)
                Say("Урон между игроками включён", "Players hurt each other");
            else
                Say("Урон между игроками выключен", "Players do not hurt each other");
        }

        bool g_everybodys = true;
        void Everybodys(const std::string& argument)
        {
            if (!IsHost())
                return;
            g_everybodys = Wanted(argument, g_everybodys);
            roster::AllowCommands(g_everybodys);
            if (g_everybodys)
                Say("Команды разрешены всем", "Commands are for everybody");
            else
                Say("Команды теперь только у вас", "Commands are only yours now");
        }

        // --- the commands ---

        void Help(const std::string& argument);

        struct Command
        {
            const char* english;  // names; the first is the one shown
            const char* russian;
            void (*run)(const std::string& argument);
            const char* aboutRussian;
            const char* aboutEnglish;
            bool helps = true;  // makes the game easier: only on a walk, and if the host allows
        };

        constexpr Command kCommands[] = {
            {"help", "помощь команды", Help, "/help en - in English, /help car - о команде", "/help ru - по-русски, /help car - about a command", false},
            {"car", "машина тачка авто", Car, "/car speedster, /car 34 или просто /car: любая",
                "/car speedster, /car 34, or just /car: any"},
            {"cars", "машины тачки", Cars, "/cars 2 - вторая страница, /cars bolt - поиск", "/cars 2 - the second page, /cars bolt - search"},
            {"fix repair", "ремонт починить", Fix, "/fix - ваша машина из /car снова как новая", "/fix - your car from /car is as new again"},
            {"flip", "перевернуть колёса", Flip, "/flip - поставить машину на колёса", "/flip - put the car on its wheels"},
            {"del delete", "убрать удалить", Delete, "/del - убрать ваши пустые машины из /car", "/del - remove your empty cars from /car"},
            {"gun weapon", "оружие ствол", Gun, "/gun thompson, /gun томпсон, /gun all - набор",
                "/gun thompson, /gun all - a set of them"},
            {"guns weapons", "стволы", Guns, "/guns - какое оружие есть", "/guns - which weapons there are"},
            {"heal health", "лечить здоровье", Heal, "/heal - полное здоровье", "/heal - full health"},
            {"cops police", "копы полиция", Cops, "/cops - полиция начнёт вас ловить", "/cops - the police come after you"},
            {"clear nocops", "отбой чисто", Clear, "/clear - полиция прекратит погоню и всё забудет", "/clear - the police stop and forget everything"},
            {"tp goto", "тп телепорт", Go, "/tp 2 или /tp ник - к игроку, с машиной, если за рулём",
                "/tp 2 or /tp nick - to a player, with the car you drive"},
            {"skin", "скин", Skin, "/skin 7 или /skin моряк - сменить облик, /skin свой - вернуть",
                "/skin 7 or /skin sailor - another look, /skin my - yours back"},
            {"skins", "скины", Skins, "/skins - скины по группам, /skins моряк - поиск", "/skins - the skins by groups, /skins sailor - find one"},
            {"players who", "игроки кто", Players, "/players - номера, ники и пинг игроков", "/players - the players' numbers, nicks and ping", false},
            {"me", "я", Me, "/me смотрит на мост - что вы делаете", "/me looks at the bridge - what you do", false},
            {"pm msg", "лс личное", Private, "/pm 2 привет - только этому игроку", "/pm 2 hello - to this player only", false},
            {"kick", "кик выгнать", Kick, "/kick 2 или /kick ник - исключить, только хост", "/kick 2 or /kick nick - turn out, the host only", false},
            {"pvp damage", "урон", Pvp, "/pvp on, /pvp off - урон между игроками, хост", "/pvp on, /pvp off - players hurt each other, the host",
                false},
            {"commands cheats", "читы", Everybodys, "/commands on, off - команды для всех или только хосту",
                "/commands on, off - for everybody or the host only", false},
        };

        const Command* FindCommand(const std::string& word)
        {
            for (const Command& command : kCommands)
                for (const std::string& name : Words(std::string(command.english) + " " + Game(command.russian)))
                    if (name == word)
                        return &command;
            return nullptr;
        }

        void Help(const std::string& argument)
        {
            std::string wanted = FirstWord(Lower(argument));
            if (!wanted.empty() && wanted[0] == '/')
                wanted.erase(0, 1);
            if (wanted == "2")
                ;  // the second page, below
            else if (wanted == "en" || wanted == "ru")
                language::Set(wanted == "ru");
            else if (!wanted.empty())
            {
                const Command* command = FindCommand(wanted);
                if (!command)
                    command = FindCommand(OtherLayout(wanted));
                if (!command)
                    return Say("Нет такой команды. Список: /help", "No such command. The list: /help");
                Say(command->aboutRussian, command->aboutEnglish, kListSeconds);
                if (language::IsRussian())
                    SayGame(Game("По-русски: /") + FirstWord(Game(command->russian)), kListSeconds);
                return;
            }
            // Five lines are all the game keeps
            if (wanted == "2")
            {
                Say("/skin имя - сменить скин, /skins - список по группам", "/skin name - another skin, /skins - the list by groups", kListSeconds);
                Say("/players - кто здесь и пинг, то же на карте по Tab", "/players - who is here and the ping, also on the map", kListSeconds);
                Say("/pm ник текст - лично, /me текст - что вы делаете", "/pm nick text - to one player, /me text - what you do", kListSeconds);
                Say("Хост: /kick ник, /pvp off - без урона, /commands off", "The host: /kick nick, /pvp off - no damage, /commands off", kListSeconds);
                return Say("Стрелка вверх в чате: прошлые сообщения", "The up arrow in the chat: what you sent before", kListSeconds);
            }
            Say("/car имя - машина, /cars - список, /del - убрать свои", "/car name - a car, /cars - the list, /del - remove yours", kListSeconds);
            Say("/fix - починить, /flip - на колёса, /heal - здоровье", "/fix - repair it, /flip - on its wheels, /heal - health", kListSeconds);
            Say("/gun имя - оружие, /guns - список, /gun all - набор", "/gun name - a weapon, /guns - the list, /gun all - a set", kListSeconds);
            Say("/cops - полиция за вами, /clear - сбросить погоню", "/cops - the police after you, /clear - drop the chase", kListSeconds);
            Say("/tp ник - к игроку. Ещё: /help 2. English: /help en", "/tp nick - to a player. More: /help 2. По-русски: /help ru",
                kListSeconds);
        }

        // --- the cars of all the players ---

        void SendStanding()
        {
            for (size_t i = g_made.size(); i--;)
            {
                net::MadeCarMsg msg;
                msg.car = g_made[i];
                MafiaSDK::C_Car* car = CarOfRef(msg.car);
                if (!car)
                {
                    Remove(i);
                    continue;
                }
                // Exploded, it stays, hidden, where its wreck is
                if (car->GetOwner(game::kDriverSeat) || !(Field<uint32_t>(car->GetInterface()->entity.frame, game::kFrameFlags) & 1))
                    continue;
                vehicles::CaptureMotion(car, msg.motion);
                net::Send(msg);
            }
        }

        void OnMadeCar(const net::MadeCarMsg& msg)
        {
            net::CarRef car = msg.car;
            car.owner = msg.id;  // nobody's but the sender's
            car.name[net::kCarNameLength - 1] = car.model[net::kCarNameLength - 1] = 0;
            S_vector place;
            if (!game::LocalPlayer())
                return;
            if (msg.gone)
                vehicles::DropMadeCar(car);
            else if (car.name[0] && car.model[0] && players::RemotePosition(msg.id, place))
                vehicles::PlaceMadeCar(car, msg.motion);
        }

        void OnPoliceWish(const net::PoliceWishMsg& msg)
        {
            if (net::GetMode() == net::Mode::Host && net::GetGameMode() == net::GameMode::Walk && game::LocalPlayer()
                && g_everybodys)
                Wish(msg.id, msg.wanted != 0);
        }

        bool Init()
        {
            net::On<net::MadeCarMsg>(OnMadeCar);
            net::On<net::PoliceWishMsg>(OnPoliceWish);
            return true;
        }

        void Tick(float)
        {
            if (!game::LocalPlayer())
                return;
            WatchHealth();
            const DWORD now = GetTickCount();
            if (g_order.waits && static_cast<LONG>(now - g_order.at) >= 0)
            {
                g_order.waits = false;
                if (Field<float>(Us(), game::kHumanHealth) > 0.0f && !game::CarOf(Us()))
                    Make(g_order);
                return;  // the new car is not among the game's actors before its next tick
            }
            static DWORD sent = 0;
            if (now - sent < kStandingInterval)
                return;
            sent = now;
            SendStanding();
        }

        void OnMissionLoaded()
        {
            g_made.clear();  // gone with the mission; the others drop theirs when they see us load
            g_order = {};
            std::fill(std::begin(g_most), std::end(g_most), 0.0f);
        }
    }

    bool Run(const std::string& text)
    {
        // "." is "/" in the Russian layout
        if (text.size() < 2 || !(text[0] == '/' || (text[0] == '.' && IsCyrillic(text[1]))))
            return false;
        const std::string line = text.substr(1);
        const std::string word = FirstWord(Lower(line));
        const size_t space = line.find(' ');
        std::string argument = space == std::string::npos ? "" : line.substr(space + 1);
        argument.erase(0, argument.find_first_not_of(' '));

        const Command* command = FindCommand(word);
        if (command && IsCyrillic(word[0]))
            language::Set(true);
        if (!command)
            command = FindCommand(OtherLayout(word));
        LOG("commands: \"%s\"%s", command ? FirstWord(command->english).c_str() : "?", argument.empty() ? "" : " with an argument");
        if (command && command->helps && net::GetGameMode() != net::GameMode::Walk)
            Say("Эта команда работает только в прогулке", "This command works only on a walk");
        else if (command && command->helps && !roster::CommandsAllowed())
            Say("Хост оставил команды только себе", "The host keeps the commands to themselves");
        else if (command)
            command->run(argument);
        else
            Say("Нет такой команды. Список: /help", "No such command. The list: /help");
        return true;
    }

    const Module kModule = {"commands", Init, Tick, OnMissionLoaded, nullptr};
}
