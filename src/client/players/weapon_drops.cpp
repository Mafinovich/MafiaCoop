#include "weapon_drops.h"

#include <intrin.h>
#include <cstring>
#include <random>
#include <unordered_map>
#include <vector>

#include "../arms.h"
#include "../game/engine.h"
#include "../gunfire.h"
#include "../log.h"
#include "../net/session.h"
#include "../police.h"
#include "../traffic/ai_humans.h"
#include "remote_players.h"

namespace coop::weapon_drops
{
    namespace
    {
        using game::Field;

        constexpr DWORD kCheckInterval = 250;  // ms between checks that our items still exist

        // S_GameItem, as in the inventory and in std::vector<S_GameItem>
        struct GameItem
        {
            uint16_t id;
            uint16_t latch;
            int32_t ammo;
            int32_t reserve;
            void* use;
        };
        static_assert(sizeof(GameItem) == 0x10);

        // The VC6 std::vector<S_GameItem> DropOutItems reads (begin at +4, end at +8)
        struct GameItemVector
        {
            void* allocator;
            GameItem* begin;
            GameItem* end;
            GameItem* capacity;
        };

        // A weapon on the ground lives twice (engine.h): first a falling actor, then, lying still, a plain use-key
        // record with the same model frame
        struct Item
        {
            uint8_t owner = 0;
            uint16_t drop = 0;
            uintptr_t actor = 0;   // while it is an actor
            uintptr_t record = 0;  // once it is a record
            DWORD createdAt = 0;
            bool restPending = false;  // a replica: where its dropper's game says it lies, until it lies still itself
            net::WeaponItemMsg rest{};
            bool restored = false;     // lay here before we came
        };

        uint32_t Key(uint8_t owner, uint16_t drop) { return static_cast<uint32_t>(owner) << 16 | drop; }

        std::unordered_map<uint32_t, Item> g_items;
        // From a random number on: items outlive a player who leaves, and whoever gets their id next (or they
        // themselves, with the game started again) must not give the same numbers to other items
        uint16_t g_nextDrop = static_cast<uint16_t>(std::random_device{}() | 1);
        DWORD g_lastCheck = 0;

        using DropOutItemsFn = bool(__fastcall*)(void* human, void* edx, GameItemVector* items);
        using DoWeaponDropFn = void(__fastcall*)(void* human, void* edx);
        using RemoveActorFn = void(__fastcall*)(void* game, void* edx, void* actor);
        using SettleFn = void(__fastcall*)(void* actor, void* edx);
        using DelObjectFn = void(__fastcall*)(void* registry, void* edx, void* record);
        DropOutItemsFn g_dropOutItems = nullptr;
        DoWeaponDropFn g_doWeaponDrop = nullptr;
        RemoveActorFn g_removeActor = nullptr;
        SettleFn g_settle = nullptr;
        DelObjectFn g_delObject = nullptr;

        bool g_localThrow = false;                        // our player's Do_WeaponDrop runs
        const net::WeaponDropMsg* g_replaying = nullptr;  // another player's drop is being made on their puppet
        bool g_removing = false;                          // we remove an item ourselves
        bool g_settling = false;                          // an item turns from an actor into a record
        bool g_ask = false;                               // our game knows nothing of the items: the others are to be asked

        Item* FindByActor(uintptr_t actor)
        {
            for (auto& [key, item] : g_items)
                if (item.actor && item.actor == actor)
                    return &item;
            return nullptr;
        }

        Item* FindByRecord(uintptr_t record)
        {
            for (auto& [key, item] : g_items)
                if (item.record && item.record == record)
                    return &item;
            return nullptr;
        }

        Item* Find(uint8_t owner, uint16_t drop)
        {
            const auto it = g_items.find(Key(owner, drop));
            return it != g_items.end() ? &it->second : nullptr;
        }

        // A std::vector<T*> of the game: begin at `offset`, end right after
        template <typename Visit>
        bool AnyPointer(const void* owner, uintptr_t offset, Visit visit)
        {
            if (!owner)
                return false;
            const auto begin = Field<uintptr_t*>(owner, offset);
            const auto end = Field<uintptr_t*>(owner, offset + 4);
            for (auto it = begin; begin && it != end; ++it)
                if (*it && visit(*it))
                    return true;
            return false;
        }

        void* UsingObjects()
        {
            MafiaSDK::C_Game* game = game::Game();
            return game ? reinterpret_cast<uint8_t*>(game) + game::kGameUsingObjects : nullptr;
        }

        // Dropped weapons added to the temporary actors from index `from` on: DropOutItems puts every item it makes there
        std::vector<uintptr_t> NewItems(size_t from)
        {
            std::vector<uintptr_t> items;
            uintptr_t* actors = nullptr;
            const size_t count = game::TemporaryActors(actors);
            for (size_t i = from; i < count; ++i)
                if (game::IsActorOfType(actors[i], game::kActorDroppedWeapon))
                    items.push_back(actors[i]);
            return items;
        }

        bool Exists(const Item& item)
        {
            if (item.actor)
                return AnyPointer(game::Game(), game::kGameActors, [&](uintptr_t actor) { return actor == item.actor; });
            return AnyPointer(UsingObjects(), 4, [&](uintptr_t record) { return record == item.record; });
        }

        MafiaSDK::I3D_Frame* FrameOf(const Item& item)
        {
            if (item.actor)
                return Field<MafiaSDK::I3D_Frame*>(reinterpret_cast<void*>(item.actor), game::kActorFrame);
            return item.record ? Field<MafiaSDK::I3D_Frame*>(reinterpret_cast<void*>(item.record), game::kUseRecordFrame) : nullptr;
        }

        S_vector PositionOf(MafiaSDK::I3D_Frame* frame)
        {
            if (!frame)
                return {};
            frame->UpdateWMatrixProc();
            return frame->GetInterface()->position;
        }

        GameItem& ItemOf(uintptr_t actor) { return Field<GameItem>(reinterpret_cast<void*>(actor), game::kDroppedItem); }

        const char* Kind(net::WeaponDropKind kind)
        {
            switch (kind)
            {
            case net::WeaponDropKind::Thrown: return "thrown";
            case net::WeaponDropKind::Death: return "death";
            default: return "placed";
            }
        }

        // The record 0x4436C0 just made for this item's frame
        uintptr_t RecordOfFrame(MafiaSDK::I3D_Frame* frame)
        {
            uintptr_t found = 0;
            AnyPointer(UsingObjects(), 4, [&](uintptr_t record) {
                if (Field<MafiaSDK::I3D_Frame*>(reinterpret_cast<void*>(record), game::kUseRecordFrame) != frame
                    || Field<uintptr_t>(reinterpret_cast<void*>(record), game::kUseRecordActor) != 0)
                    return false;
                found = record;
                return true;
            });
            return found;
        }

        void Forget(const Item& item) { g_items.erase(Key(item.owner, item.drop)); }

        // --- our player's drops, and on the host its AI humans' ---

        void SendDrop(uintptr_t actor, const void* human, const net::HumanRef& npc)
        {
            Item item;
            item.actor = actor;
            item.owner = net::LocalId();
            item.drop = g_nextDrop++;
            if (g_nextDrop == 0)
                g_nextDrop = 1;
            item.createdAt = GetTickCount();
            const S_vector position = PositionOf(FrameOf(item));

            const GameItem& gameItem = ItemOf(actor);
            net::WeaponDropMsg drop;
            drop.drop = item.drop;
            drop.dropper = npc;
            const bool player = npc.kind == net::EntityKind::None;
            if (player)
                drop.drops = players::CountLocalDrop();
            if (Field<float>(human, game::kHumanHealth) <= 0.0f)
                drop.kind = net::WeaponDropKind::Death;
            else
                drop.kind = player && g_localThrow ? net::WeaponDropKind::Thrown : net::WeaponDropKind::Placed;
            if (const char* mission = MafiaSDK::GetCurrentMissionName())
                strncpy(drop.mission, mission, net::kMissionLength - 1);
            drop.weapon = gameItem.id;
            drop.ammo = gameItem.ammo;
            drop.reserve = gameItem.reserve;
            drop.position = game::ToNet(position);
            net::Send(drop);
            g_items[Key(item.owner, item.drop)] = item;
            LOG_IF(Weapons, "%s dropped weapon %u (%d+%d rounds), %s, item %u/%u actor %p at (%.2f, %.2f, %.2f)", gunfire::NameOf(human).text, gameItem.id,
                gameItem.ammo, gameItem.reserve, Kind(drop.kind), item.owner, item.drop, reinterpret_cast<void*>(actor),
                position.x, position.y, position.z);
        }

        // Our item lies still: where, for the others
        void SendRest(const Item& item)
        {
            MafiaSDK::I3D_Frame* frame = FrameOf(item);
            if (!frame)
                return;
            net::WeaponItemMsg rest;
            rest.drop = item.drop;
            rest.position = game::ToNet(PositionOf(frame));
            memcpy(rest.rotation, &Field<float>(frame, game::kFrameRotation), sizeof(rest.rotation));
            net::Send(rest);
            LOG_IF(Weapons, "our item %u/%u lies still at (%.2f, %.2f, %.2f) after %lu ms", item.owner, item.drop, rest.position.x,
                rest.position.y, rest.position.z, GetTickCount() - item.createdAt);
        }

        // --- the others' drops ---

        // A replica that lies still itself (a record) moves to where its dropper's game has it
        void ApplyRest(Item& item)
        {
            MafiaSDK::I3D_Frame* frame = FrameOf(item);
            if (!item.restPending || !item.record || !frame)
                return;
            item.restPending = false;
            const S_vector was = PositionOf(frame);
            const S_vector position = game::ToVector(item.rest.position);
            frame->SetWorldPos(position);
            frame->SetRot(*reinterpret_cast<const S_quat*>(item.rest.rotation));  // updates the frame
            // The use key finds the record by its own position, a little above the frame
            S_vector& usePosition = Field<S_vector>(reinterpret_cast<void*>(item.record), 0);
            usePosition = {usePosition.x - was.x + position.x, usePosition.y - was.y + position.y, usePosition.z - was.z + position.z};
            LOG_IF(Weapons, "item %u/%u moves to where its dropper has it: %.2f m from (%.2f, %.2f, %.2f)", item.owner, item.drop,
                game::Distance(was, position), was.x, was.y, was.z);
        }

        void Bind(uintptr_t actor, const net::WeaponDropMsg& drop)
        {
            // The puppet's weapon never runs dry (remote_players): the item gets the owner's real rounds
            GameItem& gameItem = ItemOf(actor);
            GameItem& useItem = Field<GameItem>(reinterpret_cast<void*>(actor), game::kDroppedUseItem);
            gameItem.ammo = useItem.ammo = drop.ammo;
            gameItem.reserve = useItem.reserve = drop.reserve;

            Item item;
            item.actor = actor;
            item.owner = drop.id;
            item.drop = drop.drop;
            item.createdAt = GetTickCount();
            g_items[Key(item.owner, item.drop)] = item;

            const S_vector position = PositionOf(FrameOf(item));
            LOG_IF(Weapons, "item %u/%u of player %u: weapon %u, %s, actor %p at (%.2f, %.2f, %.2f), %.2f m from the dropper's",
                item.owner, item.drop, drop.id, gameItem.id, Kind(drop.kind), reinterpret_cast<void*>(actor), position.x,
                position.y, position.z, game::Distance(game::ToVector(drop.position), position));
        }

        void OnDrop(const net::WeaponDropMsg& drop)
        {
            const bool byPlayer = drop.dropper.kind == net::EntityKind::None;
            if (byPlayer)
                players::OnRemoteDrop(drop.id, drop.drops);
            const char* mission = MafiaSDK::GetCurrentMissionName();
            if (!game::LocalPlayer() || !mission || _strnicmp(mission, drop.mission, net::kMissionLength) != 0)
                return;
            auto* puppet = byPlayer ? static_cast<MafiaSDK::C_Human*>(players::PuppetOf(drop.id)) : traffic::HumanOf(drop.dropper);
            if (!puppet)
            {
                LOG_IF(Weapons, "player %u dropped weapon %u (item %u/%u), no puppet to drop it", drop.id, drop.weapon, drop.id, drop.drop);
                return;
            }

            // The item is made the engine's way, at the puppet's hands; a thrown weapon with the throw itself
            g_replaying = &drop;
            if (byPlayer && drop.kind == net::WeaponDropKind::Thrown && drop.weapon <= 0xFF)
                players::PuppetThrowWeapon(drop.id, static_cast<uint8_t>(drop.weapon));
            if (!Find(drop.id, drop.drop))
            {
                // Dying, a dead or seated puppet, any other drop: only the item. Through the hook, which binds it.
                GameItem gameItem = {drop.weapon, 0, drop.ammo, drop.reserve, nullptr};
                GameItemVector items = {nullptr, &gameItem, &gameItem + 1, &gameItem + 1};
                reinterpret_cast<DropOutItemsFn>(game::kHumanDropOutItems)(puppet, nullptr, &items);
            }
            g_replaying = nullptr;
            if (!Find(drop.id, drop.drop))
                LOG("player %u dropped weapon %u (item %u/%u, %s): could not make it", drop.id, drop.weapon, drop.id, drop.drop,
                    Kind(drop.kind));
        }

        void OnRest(const net::WeaponItemMsg& rest)
        {
            Item* item = Find(rest.id, rest.drop);
            if (!item)
                return;
            item->rest = rest;
            item->restPending = true;
            ApplyRest(*item);  // or once it lies still itself
        }

        void Remove(const Item& known)
        {
            const Item item = known;
            Forget(item);
            const bool exists = Exists(item);
            LOG_IF(Weapons, "item %u/%u: removing %s %p%s", item.owner, item.drop, item.actor ? "actor" : "record",
                reinterpret_cast<void*>(item.actor ? item.actor : item.record), exists ? "" : " (already gone)");
            if (!exists)
                return;
            g_removing = true;
            if (item.actor)
                game::Game()->RemoveTemporaryActor(reinterpret_cast<MafiaSDK::C_Actor*>(item.actor));
            else
                g_delObject(UsingObjects(), nullptr, reinterpret_cast<void*>(item.record));
            g_removing = false;
        }

        void OnPickup(const net::WeaponPickupMsg& pickup)
        {
            Item* found = Find(pickup.owner, pickup.drop);
            if (!found)
            {
                LOG_IF(Weapons, "player %u took item %u/%u, we do not have it", pickup.id, pickup.owner, pickup.drop);
                return;
            }
            LOG_IF(Weapons, "player %u took item %u/%u", pickup.id, pickup.owner, pickup.drop);
            Remove(*found);
        }

        // --- what lay on the ground before we came ---

        // Lying, only the record knows the item
        const GameItem& ContentsOf(const Item& item)
        {
            return item.actor ? ItemOf(item.actor) : Field<GameItem>(reinterpret_cast<void*>(item.record), game::kUseRecordItem);
        }

        void OnAsk(const net::LeftoversAskMsg& ask)
        {
            const char* mission = MafiaSDK::GetCurrentMissionName();
            if (!game::LocalPlayer() || !mission)
                return;
            int sent = 0;
            for (const auto& [key, item] : g_items)
            {
                MafiaSDK::I3D_Frame* frame = Exists(item) ? FrameOf(item) : nullptr;
                if (!frame)
                    continue;
                const GameItem& contents = ContentsOf(item);
                net::WeaponOnGroundMsg msg;
                msg.to = ask.id;
                msg.owner = item.owner;
                msg.drop = item.drop;
                strncpy(msg.mission, mission, net::kMissionLength - 1);
                msg.weapon = contents.id;
                msg.ammo = contents.ammo;
                msg.reserve = contents.reserve;
                msg.position = game::ToNet(PositionOf(frame));
                memcpy(msg.rotation, &Field<float>(frame, game::kFrameRotation), sizeof(msg.rotation));
                net::Send(msg);
                ++sent;
            }
            LOG_IF(Weapons, "player %u asks what lies on the ground: %d items", ask.id, sent);
        }

        // Made by our own player, the one human who is always here, and put where it lies: DropOutItems takes nothing
        // from the inventory, only the stance and a charged throw start over
        void OnOnGround(const net::WeaponOnGroundMsg& msg)
        {
            const char* mission = MafiaSDK::GetCurrentMissionName();
            MafiaSDK::C_Player* player = game::LocalPlayer();
            if (!player || !mission || _strnicmp(mission, msg.mission, net::kMissionLength) != 0 || Find(msg.owner, msg.drop))
                return;

            uint8_t kept[game::kHumanDropTouchedEnd - game::kHumanDropTouched];
            uint8_t* touched = &Field<uint8_t>(player, game::kHumanDropTouched);
            memcpy(kept, touched, sizeof(kept));
            const auto stanceTimer = Field<int64_t>(player, game::kHumanStanceTimer);  // and the one after it
            GameItem gameItem = {msg.weapon, 0, msg.ammo, msg.reserve, nullptr};
            GameItemVector items = {nullptr, &gameItem, &gameItem + 1, &gameItem + 1};
            const size_t before = game::TemporaryActorCount();
            g_dropOutItems(player, nullptr, &items);
            memcpy(touched, kept, sizeof(kept));
            Field<int64_t>(player, game::kHumanStanceTimer) = stanceTimer;

            for (const uintptr_t actor : NewItems(before))
            {
                Item item;
                item.actor = actor;
                item.owner = msg.owner;
                item.drop = msg.drop;
                item.createdAt = GetTickCount();
                item.restored = item.restPending = true;
                item.rest.position = msg.position;
                memcpy(item.rest.rotation, msg.rotation, sizeof(msg.rotation));
                g_items[Key(item.owner, item.drop)] = item;
                // No fall: asleep at once, the game makes the lying item of it next tick
                reinterpret_cast<void(__thiscall*)(void*, int)>(game::kActorSetState)(reinterpret_cast<void*>(actor), 1);
            }
            LOG_IF(Weapons, "item %u/%u lay here before we came: weapon %u (%d+%d rounds) at (%.2f, %.2f, %.2f)%s", msg.owner,
                msg.drop, msg.weapon, msg.ammo, msg.reserve, msg.position.x, msg.position.y, msg.position.z,
                Find(msg.owner, msg.drop) ? "" : ": could not make it");
        }

        void AskWhatLies()
        {
            g_ask = false;
            for (uint8_t id = 0; id < net::kMaxPlayers; ++id)
            {
                if (id == net::LocalId() || (net::GetMode() == net::Mode::Client && id != net::kHostId))
                    continue;
                net::LeftoversAskMsg ask;
                ask.to = id;
                net::Send(ask);
            }
        }

        // Back after a lost connection: what we have may be taken by now, the host's list is the true one
        void OnHostFound(uint8_t id)
        {
            if (net::GetMode() != net::Mode::Client || id != net::kHostId)
                return;
            while (!g_items.empty())
                Remove(g_items.begin()->second);
            g_ask = true;
        }

        void SendPickup(const Item& item, const char* how, uintptr_t from, uintptr_t expected)
        {
            LOG_IF(Weapons, "item %u/%u taken here (%s)%s (from %p)", item.owner, item.drop, how,
                from == expected ? "" : ", NOT by the use key", reinterpret_cast<void*>(from));
            net::WeaponPickupMsg pickup;
            pickup.owner = item.owner;
            pickup.drop = item.drop;
            net::Send(pickup);
            Forget(item);
        }

        // --- hooks ---

        // bool __thiscall C_Human::DropOutItems(std::vector<S_GameItem>*): every drop of every human
        bool __fastcall DropOutItemsHook(void* human, void* edx, GameItemVector* items)
        {
            MafiaSDK::C_Player* player = game::LocalPlayer();
            // On a client also every other human: they all stand for the host's
            if (arms::IsReplayed(human) || (net::GetMode() == net::Mode::Client && human != static_cast<void*>(player)))
            {
                if (!g_replaying)
                {
                    // A puppet's own drop (it dies, its weapon changes...) would be a second copy of its owner's. True
                    // lets Do_WeaponDrop go on to take the weapon model out of its hands.
                    LOG_IF(Weapons, "%s drops on its own: no item", gunfire::NameOf(human).text);
                    return items && items->begin != items->end;
                }
                const size_t before = game::TemporaryActorCount();
                const bool result = g_dropOutItems(human, edx, items);
                for (uintptr_t actor : NewItems(before))
                    Bind(actor, *g_replaying);
                return result;
            }

            if (!player || human != static_cast<void*>(player))
                LOG_IF(Shots, "%s drops %d items, the first %u (%d+%d rounds)", gunfire::NameOf(human).text,
                    items ? static_cast<int>(items->end - items->begin) : 0, items && items->begin != items->end ? items->begin->id : 0,
                    items && items->begin != items->end ? items->begin->ammo : 0,
                    items && items->begin != items->end ? items->begin->reserve : 0);

            net::HumanRef npc;
            const bool ours = player && human == static_cast<void*>(player);
            if (!net::IsActive() || (!ours && !traffic::RefOf(human, npc)))
                return g_dropOutItems(human, edx, items);

            const size_t before = game::TemporaryActorCount();
            const bool result = g_dropOutItems(human, edx, items);
            for (uintptr_t actor : NewItems(before))
                if (ItemOf(actor).id != 0)
                    SendDrop(actor, human, npc);
            return result;
        }

        // void C_Human::Do_WeaponDrop(): our player's drop key (and dying)
        void __fastcall DoWeaponDropHook(void* human, void* edx)
        {
            // The police make it drop its weapon again and again: its owner does that, and we hear of it
            if (!g_replaying && police::PuppetInScene(human) && Field<float>(human, game::kHumanHealth) > 0.0f)
                return;
            const bool local = human && human == static_cast<void*>(game::LocalPlayer());
            if (local)
                g_localThrow = true;
            g_doWeaponDrop(human, edx);
            if (local)
                g_localThrow = false;
        }

        // C_drop_in_weapon lying still (0x4436C0): the item goes on as a record with the same frame
        void __fastcall SettleHook(void* actor, void* edx)
        {
            Item* item = FindByActor(reinterpret_cast<uintptr_t>(actor));
            if (!item)
            {
                g_settle(actor, edx);
                return;
            }
            const int32_t state = Field<int32_t>(actor, game::kActorState);
            MafiaSDK::I3D_Frame* frame = FrameOf(*item);
            g_settling = true;
            g_settle(actor, edx);
            g_settling = false;
            if (state != 1)
            {
                LOG_IF(Weapons, "item %u/%u: actor %p settles with state %d", item->owner, item->drop, actor, state);
                if (state == 2)
                    Forget(*item);  // its record and model went with it
                return;
            }

            item->actor = 0;
            item->record = RecordOfFrame(frame);
            LOG_IF(Weapons, "item %u/%u lies still: actor %p is now record %p, after %lu ms", item->owner, item->drop, actor,
                reinterpret_cast<void*>(item->record), GetTickCount() - item->createdAt);
            if (!item->record)
            {
                Forget(*item);
                return;
            }
            if (item->owner == net::LocalId() && !item->restored)
                SendRest(*item);
            else
                ApplyRest(*item);
        }

        // void C_game::RemoveTemporaryActor(actor): taking an item that still is an actor
        void __fastcall RemoveActorHook(void* game, void* edx, void* actor)
        {
            if (!g_removing && !g_settling && actor)
                if (Item* item = FindByActor(reinterpret_cast<uintptr_t>(actor)))
                    SendPickup(*item, "actor", reinterpret_cast<uintptr_t>(_ReturnAddress()), game::kTakeActorReturn);
            g_removeActor(game, edx, actor);
        }

        // C_using_object::DelObject(record): taking an item that lies as a record
        void __fastcall DelObjectHook(void* registry, void* edx, void* record)
        {
            if (!g_removing && record)
                if (Item* item = FindByRecord(reinterpret_cast<uintptr_t>(record)))
                    SendPickup(*item, "record", reinterpret_cast<uintptr_t>(_ReturnAddress()), game::kTakeRecordReturn);
            g_delObject(registry, edx, record);
        }

        bool Init()
        {
            net::On<net::WeaponDropMsg>(OnDrop);
            net::On<net::WeaponItemMsg>(OnRest);
            net::On<net::WeaponPickupMsg>(OnPickup);
            net::On<net::LeftoversAskMsg>(OnAsk);
            net::On<net::WeaponOnGroundMsg>(OnOnGround);
            net::OnPlayerJoined([](uint8_t id, const char*) { OnHostFound(id); });
            return game::Hook(game::kHumanDropOutItems, &DropOutItemsHook, &g_dropOutItems)
                && game::Hook(game::kHumanDoWeaponDrop, &DoWeaponDropHook, &g_doWeaponDrop)
                && game::Hook(game::kGameRemoveTemporaryActor, &RemoveActorHook, &g_removeActor)
                && game::Hook(game::kDroppedWeaponSettle, &SettleHook, &g_settle)
                && game::Hook(game::kUsingObjectsDel, &DelObjectHook, &g_delObject);
        }

        void Tick(float)
        {
            if (g_ask && net::IsActive() && game::LocalPlayer() && Field<void*>(game::LocalPlayer(), game::kHumanHandFrame))
                AskWhatLies();
            if (g_items.empty() || !game::LocalPlayer())
                return;
            const DWORD now = GetTickCount();
            if (now - g_lastCheck < kCheckInterval)
                return;
            g_lastCheck = now;

            // An item the game deleted some other way than the ones we watch
            for (auto it = g_items.begin(); it != g_items.end();)
            {
                if (Exists(it->second))
                {
                    ++it;
                    continue;
                }
                LOG_IF(Weapons, "item %u/%u: its %s %p is gone", it->second.owner, it->second.drop, it->second.actor ? "actor" : "record",
                    reinterpret_cast<void*>(it->second.actor ? it->second.actor : it->second.record));
                it = g_items.erase(it);
            }
        }

        void OnMissionLoaded()
        {
            g_items.clear();  // their actors and records went with the mission
            g_ask = true;
        }
    }

    void LogItems()
    {
        for (const auto& [key, item] : g_items)
        {
            const S_vector at = PositionOf(FrameOf(item));
            LOG("world: item %u/%u %s at (%.2f, %.2f, %.2f)", item.owner, item.drop, item.actor ? "falling" : "lying", at.x, at.y, at.z);
        }
    }

    const Module kModule = {"weapon_drops", Init, Tick, OnMissionLoaded, nullptr};
}
