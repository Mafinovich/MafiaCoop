#include "police.h"

#include <cstdint>

#include "game/engine.h"
#include "log.h"
#include "menus.h"
#include "net/session.h"
#include "players/remote_players.h"
#include "respawn.h"
#include "traffic/ai_humans.h"

namespace coop::police
{
    namespace
    {
        using game::Field;

        constexpr DWORD kUpdateInterval = 200;    // ms
        constexpr DWORD kLogInterval = 2000;      // ms, [Log] Police
        constexpr float kSupportDistance = 200.0f;  // m, the engine's own
        constexpr uint32_t kTextColor = 0xFFFF0000;
        constexpr DWORD kSceneLimit = 20000;       // ms, longer than any arrest scene
        constexpr DWORD kSceneWait = 4000;        // ms, a client waits for the scene (the policeman takes 0.8 s)

        void* Manager() { return &Field<uint8_t>(game::Game(), game::kGamePolice); }
        void* Ai() { return reinterpret_cast<void*>(game::kPoliceAi); }

        bool ManagerIsOn()
        {
            return game::Game() && Field<uint8_t>(Manager(), 0) != 0;
        }

        void* RecordOf(const void* human)
        {
            if (!human || !ManagerIsOn())
                return nullptr;
            const uintptr_t* begin = Field<uintptr_t*>(Manager(), game::kCrimeSources);
            const uintptr_t* end = Field<uintptr_t*>(Manager(), game::kCrimeSources + 4);
            for (; begin && begin != end; ++begin)
                if (Field<void*>(reinterpret_cast<void*>(*begin), 0) == human)
                    return reinterpret_cast<void*>(*begin);
            return nullptr;
        }

        void AddPerson(void* human)
        {
            reinterpret_cast<void(__thiscall*)(void*, void*)>(game::kPoliceAddPerson)(Manager(), human);
            if (void* fresh = RecordOf(human))
                Field<int32_t>(fresh, game::kRecordReason) = -1;  // the engine leaves it as the memory was
        }

        void DelPerson(void* human)
        {
            reinterpret_cast<void(__thiscall*)(void*, void*)>(game::kPoliceDelPerson)(Manager(), human);
        }

        bool Asks(uintptr_t function, const void* human)
        {
            return reinterpret_cast<bool(__thiscall*)(void*, const void*)>(function)(Ai(), human);
        }

        // --- the host: a record per puppet ---

        struct Watched
        {
            void* puppet = nullptr;     // has a record
            bool jailed = false;        // arrested: nobody to chase until they start again
            uint8_t jailedInLife = 0;
            DWORD sceneUntil = 0;       // the policeman's scene with them goes on: no record meanwhile
            bool sceneIsFine = false;
            int offenses = 0;           // of the record the scene took away
            uint8_t life = 0;           // their life (players::LifeOf) all this is about
            bool known = false;         // `sent` went out
            net::WantedMsg sent;
        };
        Watched g_watched[net::kMaxPlayers];
        DWORD g_nextUpdate = 0;
        DWORD g_nextLog = 0;

        void LogRecord(const char* what, uint8_t id, const void* record)
        {
            LOG_IF(Police, "%s, player %u: state %u, flags %X, reason %d, angry %d, alerted %u, lost %u, wanted %d of %d ms, car %p (record's %p)",
                what, id, Field<uint16_t>(record, game::kRecordState), Field<uint16_t>(record, game::kRecordFlags),
                Field<int32_t>(record, game::kRecordReason),
                (Field<int32_t>(record, game::kRecordAngry + 4) - Field<int32_t>(record, game::kRecordAngry)) / 4,
                Field<uint8_t>(record, game::kRecordAlerted), Field<uint8_t>(record, game::kRecordLost),
                Field<int32_t>(record, game::kRecordWantedTime), Field<int32_t>(record, game::kRecordWantedTimeStart),
                Field<void*>(Field<void*>(record, 0), game::kHumanCar), Field<void*>(record, game::kRecordCar));
        }

        // The end of the engine's record tick (0x49A300), which it runs for its own player only
        net::WantedMsg Judge(void* human, void* record)
        {
            net::WantedMsg wanted;
            const uint16_t flags = Field<uint16_t>(record, game::kRecordFlags);
            const bool alerted = Field<uint8_t>(record, game::kRecordAlerted) != 0;
            int level = Field<uint16_t>(record, game::kRecordState);
            if ((flags & game::kCrimeForceArrest) && alerted && level < game::kWantedArrest)
                level = game::kWantedArrest;
            if ((flags & game::kCrimeHitPoliceman) && level < game::kWantedKill)
                level = game::kWantedKill;
            if (level <= 0)
                return wanted;

            bool lost;
            if (reinterpret_cast<int(__thiscall*)(void*, void*)>(game::kPoliceAngryAlive)(Manager(), human))
                lost = Asks(game::kPoliceAiChases, human) && !Asks(game::kPoliceAiKnowsPlace, human);
            else if (void* car = Field<void*>(human, game::kHumanCar))
                lost = Field<void*>(record, game::kRecordKnownCar) != car;
            else
                lost = !Field<uint8_t>(record, game::kRecordKnownOnFoot);
            Field<uint8_t>(record, game::kRecordLost) = lost;

            wanted.symbol = static_cast<uint8_t>(lost && !Field<uint8_t>(Manager(), game::kPoliceNeverLoses) ? 4 : level);
            wanted.seen = Asks(game::kPoliceAiSees, human);
            if (alerted)
            {
                const int left = Field<int32_t>(record, game::kRecordWantedTime);
                const int whole = Field<int32_t>(record, game::kRecordWantedTimeStart);
                wanted.bar = 1;
                wanted.left = left >= whole || whole < 1 ? 255 : static_cast<uint8_t>(left > 0 ? left * 255ll / whole : 0);

                int32_t& support = Field<int32_t>(record, game::kRecordSupport);
                const auto call = [human](int kind) {
                    reinterpret_cast<int(__thiscall*)(void*, void*, int, float)>(game::kPoliceSupport)(Manager(), human, kind, kSupportDistance);
                };
                if (level == game::kWantedArrest && support < 1)
                {
                    support = 1;
                    call(4);
                }
                else if (level == game::kWantedKill && support < 2)
                {
                    support = 2;
                    call(0);
                    call(0);
                }
            }
            return wanted;
        }

        void Tell(uint8_t id, net::WantedMsg wanted)
        {
            Watched& watched = g_watched[id];
            const net::WantedMsg& sent = watched.sent;
            if (watched.known && sent.symbol == wanted.symbol && sent.seen == wanted.seen && sent.bar == wanted.bar && sent.left == wanted.left)
                return;
            if (!watched.known || sent.symbol != wanted.symbol)
                LOG_IF(Police, "player %u: wanted symbol %u -> %u", id, sent.symbol, wanted.symbol);
            wanted.to = id;
            watched.sent = wanted;
            watched.known = true;
            net::Send(wanted);
        }

        void TellText(const void* human, int text)
        {
            const uint8_t id = players::PuppetOwner(human);
            if (id == players::kNoPlayer)
                return;
            net::WantedTextMsg msg;
            msg.to = id;
            msg.text = static_cast<uint16_t>(text);
            net::Send(msg);
        }

        bool g_tookRecord = false;  // a client: our own police's record of our player, deleted while the host's police have one

        // The police of this ride work: they keep a record of our own player, unless a script has taken it away. A dead one
        // has none, and what held before does then. (A client's was taken away by us, g_tookRecord.)
        bool g_policeWork = false;

        bool PoliceWork()
        {
            const void* const player = game::LocalPlayer();
            if (player && Field<float>(player, game::kHumanHealth) > 0.0f && Field<uint8_t>(player, game::kActorAlive))
                g_policeWork = RecordOf(player) != nullptr || g_tookRecord;
            return g_policeWork;
        }

        void WatchPuppets()
        {
            const bool policeWork = PoliceWork();
            for (uint8_t id = 0; id < net::kMaxPlayers; ++id)
            {
                Watched& watched = g_watched[id];
                void* puppet = players::PuppetOf(id);
                if (const uint8_t life = players::LifeOf(id); life != watched.life)
                {
                    watched.life = life;
                    watched.offenses = 0;
                    watched.known = false;  // their game forgot what we told it
                }
                if (watched.jailed && players::LifeOf(id) != watched.jailedInLife)
                    watched.jailed = false;
                if (puppet && (!policeWork || watched.jailed || Field<float>(puppet, game::kHumanHealth) <= 0.0f))
                    puppet = nullptr;
                if (watched.sceneUntil && GetTickCount() < watched.sceneUntil && watched.puppet && watched.puppet == players::PuppetOf(id))
                {
                    // The chase itself is over already; Forget would send the policeman away from the scene
                    if (void* record = RecordOf(watched.puppet))
                    {
                        watched.offenses = Field<int32_t>(record, game::kRecordOffenses);
                        DelPerson(watched.puppet);
                    }
                    Tell(id, {});
                    continue;
                }
                watched.sceneUntil = 0;
                if (watched.puppet && watched.puppet != puppet)
                    Forget(watched.puppet);
                if (!puppet)
                {
                    if (watched.known)
                        Tell(id, {});
                    if (!players::PuppetOf(id))
                        watched.known = false;  // a new game of theirs has to be told again
                    continue;
                }
                if (!RecordOf(puppet))
                {
                    AddPerson(puppet);
                    if (void* fresh = RecordOf(puppet))
                        Field<int32_t>(fresh, game::kRecordOffenses) = watched.offenses;
                    LOG_IF(Police, "player %u: the police watch their puppet %p: %s", id, puppet, RecordOf(puppet) ? "ok" : "FAILED");
                }
                watched.puppet = puppet;
                if (void* record = RecordOf(puppet))
                    Tell(id, Judge(puppet, record));
            }
            if (GetTickCount() >= g_nextLog)
            {
                g_nextLog = GetTickCount() + kLogInterval;
                const auto worthIt = [](const void* record) {  // more than a weapon in hand
                    return record && (Field<uint16_t>(record, game::kRecordState) || Field<uint16_t>(record, game::kRecordFlags) > 1);
                };
                if (const void* own = RecordOf(game::LocalPlayer()); worthIt(own))
                    LogRecord("record", net::LocalId(), own);
                for (uint8_t id = 0; id < net::kMaxPlayers; ++id)
                    if (const void* record = RecordOf(g_watched[id].puppet); worthIt(record))
                        LogRecord("record", id, record);
            }
        }

        // The police cars are told about the human: only the engine's player gets the wanted time and the message
        using AlertFn = void(__fastcall*)(void*, void*, void*);
        AlertFn g_alert = nullptr;
        void __fastcall AlertHook(void* manager, void* edx, void* human)
        {
            void* record = players::PuppetOwner(human) != players::kNoPlayer ? RecordOf(human) : nullptr;
            const bool fresh = record && !Field<uint8_t>(record, game::kRecordAlerted);
            g_alert(manager, edx, human);
            if (!fresh)
                return;
            const int state = Field<uint16_t>(record, game::kRecordState);
            if (state >= 1 && state <= game::kWantedKill)
                Field<int32_t>(record, game::kRecordWantedTime) = state * 20000;
            Field<int32_t>(record, game::kRecordWantedTimeStart) = Field<int32_t>(record, game::kRecordWantedTime);
            TellText(human, game::kTextWanted);
            LogRecord("alerted", players::PuppetOwner(human), record);
        }

        // The police around notice a crime, and the message says which
        using CrimeFn = void(__fastcall*)(void*, void*, void*, const S_vector*, float, int, int);
        CrimeFn g_crime = nullptr;
        void __fastcall CrimeHook(void* manager, void* edx, void* human, const S_vector* place, float distance, int unknown, int bystanders)
        {
            void* record = players::PuppetOwner(human) != players::kNoPlayer ? RecordOf(human) : nullptr;
            const auto angry = [&] { return Field<int32_t>(record, game::kRecordAngry + 4) - Field<int32_t>(record, game::kRecordAngry); };
            const int before = record ? angry() : 0;
            const int reason = record ? Field<int32_t>(record, game::kRecordReason) : -1;
            g_crime(manager, edx, human, place, distance, unknown, bystanders);
            if (!record || angry() <= before)
                return;
            LogRecord("noticed", players::PuppetOwner(human), record);
            if (reason >= 0)
                TellText(human, (bystanders & 0xFF) ? game::kTextWantedNoticed : game::kTextCrimes + reason);
        }

        // A policeman stands by the human and starts the arrest (or the fine). The scene that follows is played by his AI:
        // both are put in place, then the camera, both animations, and for an arrest the countdown to the failure menu.
        // With a puppet, the camera, the menu and the locked controls are its owner's.
        void* g_startArrest = nullptr;
        bool g_ourSceneIsFine = false;  // the host's own player: what the policeman has begun, for the others
        bool __cdecl OnArrest(void* human, void* policeman, void* aiState)
        {
            const uint8_t id = players::PuppetOwner(human);
            const bool fine = Field<int32_t>(aiState, game::kArrestKind) == game::kArrestKindFine;
            if (id == players::kNoPlayer)
            {
                g_ourSceneIsFine = fine;
                return false;
            }
            LOG("police: %s player %u", fine ? "fine" : "arrest", id);
            // The others go home
            reinterpret_cast<void(__thiscall*)(void*, void*, void*)>(g_startArrest)(Ai(), human, policeman);
            reinterpret_cast<void(__thiscall*)(void*, void*, int)>(game::kPoliceClearRecord)(Manager(), human, 1);
            Watched& watched = g_watched[id];
            watched.sceneUntil = GetTickCount() + kSceneLimit;
            watched.sceneIsFine = fine;
            if (!fine)
            {
                watched.jailed = true;
                watched.jailedInLife = players::LifeOf(id);
            }
            players::HoldPuppet(id, kSceneLimit);
            net::ArrestMsg arrest;
            arrest.player = id;
            arrest.fine = fine;
            net::Send(arrest);
            return true;
        }

        // The only call (0x515CE9) is in the middle of the enemy AI's tick, its state in edi. For a puppet that tick goes
        // on the way it does with a target that is no player.
        __declspec(naked) void StartArrestHook()
        {
            __asm
            {
                mov eax, [esp + 8]
                mov edx, [esp + 4]
                push ecx
                push edi
                push eax
                push edx
                call OnArrest
                add esp, 12
                pop ecx
                test al, al
                jnz ours
                jmp dword ptr [g_startArrest]
            ours:
                add esp, 12
                push 0x0051A498  // game::kArrestGoesOn
                ret
            }
        }
        static_assert(game::kArrestGoesOn == 0x0051A498);

        bool g_puppetGoesToJail = false;

        using CameraFn = void(__fastcall*)(void*, void*, void*, void*);
        CameraFn g_arrestCamera = nullptr;
        void __fastcall ArrestCameraHook(void* camera, void* edx, void* policeman, void* human)
        {
            const uint8_t owner = players::PuppetOwner(human);
            // Our own player's scene is the engine's here; the others play it with our puppet
            const bool ours = owner == players::kNoPlayer;
            if (ours)
                g_arrestCamera(camera, edx, policeman, human);
            if (ours && (net::GetMode() != net::Mode::Host || !net::IsActive() || human != static_cast<void*>(game::LocalPlayer())))
                return;
            const uint8_t id = ours ? net::LocalId() : owner;
            const auto& entity = static_cast<MafiaSDK::C_Human*>(human)->GetInterface()->entity;
            net::ArrestMsg arrest;
            arrest.player = id;
            arrest.fine = ours ? g_ourSceneIsFine : g_watched[id].sceneIsFine;
            arrest.scene = 1;
            traffic::RefOf(policeman, arrest.policeman);
            arrest.position = game::ToNet(entity.position);
            arrest.direction = game::ToNet(entity.rotation);
            net::Send(arrest);
            g_puppetGoesToJail = !ours && !arrest.fine;
            LOG("police: the scene with player %u, policeman %u", id, arrest.policeman.entity);
        }

        using JailFn = void(__fastcall*)(void*, void*);
        JailFn g_jail = nullptr;
        void __fastcall JailHook(void* ai, void* edx)
        {
            if (!g_puppetGoesToJail && !respawn::OnArrest(0))
                g_jail(ai, edx);
            g_puppetGoesToJail = false;
        }

        // The end of a fine gives the controls back, whoever the human is
        using LockControlsFn = void(__fastcall*)(void*, void*, int);
        LockControlsFn g_lockControls = nullptr;
        void __fastcall LockControlsHook(void* human, void* edx, int lock)
        {
            const uint8_t id = players::PuppetOwner(human);
            if (id == players::kNoPlayer)
                return g_lockControls(human, edx, lock);
            g_watched[id].sceneUntil = 0;
            players::HoldPuppet(id, 0);
        }

        // --- a client: what the host's police think of our player ---

        net::WantedMsg g_wanted;
        bool g_showing = false;

        void ShowWanted()
        {
            if (menus::OverLiveWorld())
                return;
            void* hud = reinterpret_cast<void*>(game::kHud);
            uint32_t& shown = Field<uint32_t>(hud, game::kHudShown);
            if (!g_wanted.symbol)
            {
                if (g_showing)
                    shown &= ~(game::kHudWantedSymbol | game::kHudWantedBar);
                g_showing = false;
                return;
            }
            g_showing = true;
            shown |= game::kHudWantedSymbol;
            reinterpret_cast<void(__thiscall*)(void*, unsigned, float)>(game::kHudSetSymbol)(hud, g_wanted.symbol, g_wanted.seen ? 1.0f : 0.4f);
            if (g_wanted.bar)
                shown |= game::kHudWantedBar;
            else
                shown &= ~game::kHudWantedBar;
            Field<float>(hud, game::kHudWantedLeft) = g_wanted.left / 255.0f;
        }

        void OnWanted(const net::WantedMsg& wanted)
        {
            if (net::GetMode() != net::Mode::Client)
                return;
            if (wanted.symbol != g_wanted.symbol)
                LOG_IF(Police, "the host's police: symbol %u -> %u", g_wanted.symbol, wanted.symbol);
            g_wanted = wanted;
        }

        void OnWantedText(const net::WantedTextMsg& msg)
        {
            if (net::GetMode() == net::Mode::Client && game::LocalPlayer())
                reinterpret_cast<void(__thiscall*)(void*, unsigned, uint32_t)>(game::kHudAddText)(reinterpret_cast<void*>(game::kHud), msg.text, kTextColor);
        }

        // Our own arrest: locked controls, then the scene, then the failure menu (on a walk we are let go elsewhere:
        // respawn) or, after a fine, the game goes on
        DWORD g_sceneDue = 0;    // we stand still, the scene must have come by then
        DWORD g_fineEndsAt = 0;
        bool g_fined = false;

        void LockOurControls(bool lock)
        {
            g_lockControls(game::LocalPlayer(), nullptr, lock);
        }

        void GoToJail(int sceneMs)
        {
            if (!respawn::OnArrest(sceneMs))
                g_jail(Ai(), nullptr);
        }

        void* Camera() { return &Field<uint8_t>(game::Game(), game::kGameCamera); }

        void EndFine()
        {
            g_fineEndsAt = 0;
            reinterpret_cast<void(__fastcall*)(void*, void*)>(game::kHumanAddHull)(game::LocalPlayer(), nullptr);
            reinterpret_cast<void(__thiscall*)(void*, int)>(game::kArrestCameraEnd)(Camera(), 0);
            LockOurControls(false);
        }

        int PlayScene(void* human, bool fine)
        {
            return reinterpret_cast<int(__fastcall*)(void*, void*, const char*, int, int)>(game::kHumanPlayAnim)(human, nullptr,
                fine ? game::kAnimFined : game::kAnimArrested, 1, 1);
        }

        void OnArrestMsg(const net::ArrestMsg& arrest)
        {
            MafiaSDK::C_Player* player = game::LocalPlayer();
            if (net::GetMode() != net::Mode::Client || !player)
                return;
            const bool ours = arrest.player == net::LocalId();
            auto* human = ours ? static_cast<MafiaSDK::C_Human*>(player) : static_cast<MafiaSDK::C_Human*>(players::PuppetOf(arrest.player));
            if (!human || Field<float>(human, game::kHumanHealth) <= 0.0f)
                return;
            if (!arrest.scene)
            {
                if (!ours)
                    return players::HoldPuppet(arrest.player, kSceneLimit);
                LOG("police: we are %s", arrest.fine ? "fined" : "arrested");
                g_wanted = {};
                g_fined = arrest.fine != 0;
                g_sceneDue = GetTickCount() + kSceneWait;
                LockOurControls(true);
                return;
            }

            auto& entity = human->GetInterface()->entity;
            entity.position = game::ToVector(arrest.position);
            entity.rotation = game::ToVector(arrest.direction);
            if (!ours)
            {
                const int length = PlayScene(human, arrest.fine != 0);
                // Until its owner is let go, which makes a fresh puppet. The host's own arrest is told by the scene alone
                players::HoldPuppet(arrest.player, !arrest.fine ? kSceneLimit : length > 0 ? length : 1);
                LOG("police: the scene of player %u, %d ms", arrest.player, length);
                return;
            }
            g_sceneDue = 0;
            void* policeman = traffic::HumanOf(arrest.policeman);
            reinterpret_cast<void(__fastcall*)(void*, void*)>(game::kHumanRemoveHull)(player, nullptr);
            if (policeman)
                g_arrestCamera(Camera(), nullptr, policeman, player);
            const int length = PlayScene(player, arrest.fine != 0);
            LOG("police: the scene, policeman %u (%p), %d ms", arrest.policeman.entity, policeman, length);
            if (arrest.fine)
                g_fineEndsAt = GetTickCount() + (length > 0 ? length : 1);
            else
                GoToJail(length);
        }

        void TickOurArrest()
        {
            const DWORD now = GetTickCount();
            if (g_fineEndsAt && now >= g_fineEndsAt)
                EndFine();
            // The policeman's AI (0x516A2C) makes the arrested drop what they hold, every tick until the scene. Ours is the host's,
            // it has only our puppet there: the weapon falls here, and the others get it as any other drop of ours
            if (g_sceneDue && Field<float>(game::LocalPlayer(), game::kHumanHealth) > 0.0f)
                reinterpret_cast<void(__fastcall*)(void*, void*)>(game::kHumanDoWeaponDrop)(game::LocalPlayer(), nullptr);
            if (g_sceneDue && now >= g_sceneDue)
            {
                LOG("police: no scene came");
                g_sceneDue = 0;
                if (g_fined)
                    LockOurControls(false);
                else
                    GoToJail(0);
            }
        }

        // --- the module ---

        void Tick(float)
        {
            MafiaSDK::C_Player* player = game::LocalPlayer();
            if (!player)
                return;
            PoliceWork();  // while they live
            if (net::GetMode() == net::Mode::Client)
            {
                if (!net::IsActive())
                {
                    g_wanted = {};
                    if (g_tookRecord && ManagerIsOn() && !RecordOf(player))
                        AddPerson(player);  // alone again: our own police
                    g_tookRecord = false;
                }
                else if (RecordOf(player))
                {
                    DelPerson(player);
                    g_tookRecord = true;
                }
                ShowWanted();
                TickOurArrest();
                return;
            }
            if (net::GetMode() != net::Mode::Host || GetTickCount() < g_nextUpdate)
                return;
            g_nextUpdate = GetTickCount() + kUpdateInterval;
            WatchPuppets();
        }

        void OnMissionLoaded()
        {
            for (Watched& watched : g_watched)
                watched = {};
            g_wanted = {};
            g_showing = g_tookRecord = g_policeWork = false;
            g_sceneDue = g_fineEndsAt = 0;
        }

        void OnPlayerLeft(uint8_t id)
        {
            if (id < net::kMaxPlayers)
                g_watched[id] = {};
        }

        bool Init()
        {
            net::On<net::WantedMsg>(OnWanted);
            net::On<net::WantedTextMsg>(OnWantedText);
            net::On<net::ArrestMsg>(OnArrestMsg);
            return game::Hook(game::kPoliceAlert, &AlertHook, &g_alert)
                && game::Hook(game::kCrimeReport, &CrimeHook, &g_crime)
                && game::Hook(game::kPoliceStartArrest, reinterpret_cast<void*>(&StartArrestHook), &g_startArrest)
                && game::Hook(game::kArrestCamera, &ArrestCameraHook, &g_arrestCamera)
                && game::Hook(game::kPoliceAiJail, &JailHook, &g_jail)
                && game::Hook(game::kPlayerLockControls, &LockControlsHook, &g_lockControls);
        }
    }

    void Forget(void* human)
    {
        if (net::GetMode() != net::Mode::Host || !game::Game())
            return;
        for (uint8_t id = 0; id < net::kMaxPlayers; ++id)
            if (g_watched[id].puppet == human)
            {
                reinterpret_cast<void(__thiscall*)(void*, void*)>(game::kPoliceAiForget)(Ai(), human);
                if (RecordOf(human))
                    DelPerson(human);
                g_watched[id].puppet = nullptr;
                LOG_IF(Police, "player %u: the police forget their puppet %p", id, human);
            }
    }

    namespace
    {
        Watched* WatchedOf(const void* human)
        {
            const uint8_t id = players::PuppetOwner(human);
            return id < net::kMaxPlayers ? &g_watched[id] : nullptr;
        }

        bool Reachable(const void* human)
        {
            const Watched* watched = WatchedOf(human);
            return PoliceWork() && human && RecordOf(human) && !(watched && (watched->sceneUntil || watched->jailed));
        }
    }

    bool PuppetInScene(const void* human)
    {
        const Watched* watched = WatchedOf(human);
        return watched && watched->sceneUntil;
    }

    bool Want(void* human)
    {
        if (!Reachable(human))
            return false;
        reinterpret_cast<void(__thiscall*)(void*, void*, int, int)>(game::kPoliceForceArrest)(Manager(), human, 1, 0);
        LOG("police: after player %d, a command", WatchedOf(human) ? players::PuppetOwner(human) : net::LocalId());
        return true;
    }

    bool Pardon(void* human)
    {
        if (!Reachable(human))
            return false;
        // With the record goes the anger of every policeman in it; the next one starts clean
        reinterpret_cast<void(__thiscall*)(void*, void*)>(game::kPoliceAiForget)(Ai(), human);
        DelPerson(human);
        AddPerson(human);
        if (Watched* watched = WatchedOf(human))
            watched->offenses = 0;
        LOG("police: player %d is forgiven, a command", WatchedOf(human) ? players::PuppetOwner(human) : net::LocalId());
        return RecordOf(human) != nullptr;
    }

    void StartAfresh()
    {
        void* const player = game::LocalPlayer();
        g_sceneDue = g_fineEndsAt = 0;
        reinterpret_cast<void(__thiscall*)(void*, void*)>(game::kPoliceAiForget)(Ai(), player);
        Field<uint8_t>(Ai(), game::kPoliceAiSceneOn) = 0;  // the scene may not have come to its end
        if (net::GetMode() == net::Mode::Client && net::IsActive())
        {
            g_wanted = {};  // the host's police judge our new puppet
            return;
        }
        if (RecordOf(player))
            DelPerson(player);
        if (g_policeWork)  // as it was while they lived
            AddPerson(player);
    }

    bool SceneIsOn()
    {
        return Field<uint8_t>(Ai(), game::kPoliceAiSceneOn) != 0;
    }

    bool ToggleWanted(void* human)
    {
        const void* record = RecordOf(human);
        const bool on = !record || !(Field<uint16_t>(record, game::kRecordFlags) & game::kCrimeForceArrest);
        reinterpret_cast<void(__thiscall*)(void*, void*, int, int)>(game::kPoliceForceArrest)(Manager(), human, on, 0);
        LOG("dev: the police %s player %d, record %p", on ? "are after" : "leave",
            players::PuppetOwner(human) == players::kNoPlayer ? net::LocalId() : players::PuppetOwner(human), record);
        return on;
    }

    void LogWanted()
    {
        if (net::GetMode() == net::Mode::Client)
            LOG("world: wanted, as the host says: symbol %u, bar %u, left %u", g_wanted.symbol, g_wanted.bar, g_wanted.left);
        else if (const void* own = RecordOf(game::LocalPlayer()))
            LogRecord("world: record", net::LocalId(), own);
        for (uint8_t id = 0; id < net::kMaxPlayers; ++id)
            if (const void* record = g_watched[id].puppet ? RecordOf(g_watched[id].puppet) : nullptr)
                LogRecord("world: record", id, record);
    }

    const Module kModule = {"police", Init, Tick, OnMissionLoaded, OnPlayerLeft};
}
