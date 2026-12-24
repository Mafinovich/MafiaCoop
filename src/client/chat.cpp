#include "chat.h"

#include <Windows.h>

#include <algorithm>
#include <cctype>
#include <cstring>
#include <deque>
#include <string>
#include <vector>

#include "commands.h"
#include "dev_tools.h"
#include "game/engine.h"
#include "hud.h"
#include "language.h"
#include "log.h"
#include "net/session.h"
#include "notices.h"
#include "players/remote_players.h"
#include "players/roster.h"
#include "players/skins.h"

namespace coop::chat
{
    namespace
    {
        using game::Field;

        constexpr float kShownSeconds = 10.0f;  // the game's own messages stay 5
        constexpr uint32_t kTypedColor = 0xFFFFFF;  // no player has it
        constexpr DWORD kLingerMs = 150;        // see Listening
        constexpr size_t kMaxText = sizeof(net::ChatMsg::text) - 1;

        UINT g_key = VK_RETURN;
        bool g_open = false;
        std::string g_text;  // in the game's code page, a byte a letter
        DWORD g_closedAt = 0;

        // What was sent, the newest last: up and down go through it
        constexpr size_t kMostSent = 20;
        std::deque<std::string> g_sent;
        size_t g_at = 0;  // in g_sent; its end: the line being typed
        std::string g_typed;  // that line meanwhile
        bool g_lingers = false;

        void* Hud() { return reinterpret_cast<void*>(game::kHud); }

        bool CanType()
        {
            return net::IsActive() && game::LocalPlayer() && !*reinterpret_cast<void**>(game::kActiveMenu)
                && !hud::Shows(game::kHudMenu | game::kHudCutscene);
        }

        void Close()
        {
            g_open = false;
            g_lingers = true;
            g_closedAt = GetTickCount();
        }

        // The keys are ours. A moment after the chat too: the Esc that closed it is still down, and the game, which
        // reads the keyboard apart from the window's messages, would open its menu.
        bool Listening()
        {
            if (g_lingers && GetTickCount() - g_closedAt > kLingerMs && !(GetAsyncKeyState(VK_ESCAPE) & 0x8000)
                && !(GetAsyncKeyState(VK_RETURN) & 0x8000))
                g_lingers = false;
            return g_open || g_lingers;
        }

        std::string LineOf(const char* nick, const std::string& text)
        {
            const std::string name = notices::ToGameText(nick);
            return name.empty() ? text : name + ": " + text;
        }

        // As many of the game's lines as it takes, broken between words
        void Show(uint8_t id, std::string rest)
        {
            while (!rest.empty())
            {
                size_t length = rest.size();
                if (length > notices::kLineLength)
                {
                    const size_t space = rest.rfind(' ', notices::kLineLength);
                    length = space != std::string::npos && space > notices::kLineLength / 2 ? space : notices::kLineLength;
                }
                notices::ShowLine(rest.substr(0, length).c_str(), skins::ColorOf(id), kShownSeconds);
                rest.erase(0, length);
                rest.erase(0, rest.find_first_not_of(' '));
            }
        }

        void Send()
        {
            const size_t first = g_text.find_first_not_of(' ');
            if (first != std::string::npos)
            {
                const std::string text = g_text.substr(first, g_text.find_last_not_of(' ') + 1 - first);
                if (g_sent.empty() || g_sent.back() != text)
                    g_sent.push_back(text);
                if (g_sent.size() > kMostSent)
                    g_sent.pop_front();
                if (!commands::Run(text))
                    chat::Say(text, false);
            }
            g_text.clear();
            Close();
        }

        void GoThroughSent(bool back)
        {
            if (back ? g_at == 0 : g_at >= g_sent.size())
                return;
            if (g_at == g_sent.size())
                g_typed = g_text;
            g_at += back ? -1 : 1;
            g_text = g_at == g_sent.size() ? g_typed : g_sent[g_at];
        }

        void Add(const wchar_t* text, size_t count)
        {
            for (size_t i = 0; i < count && g_text.size() < kMaxText; ++i)
            {
                char letter = 0;
                BOOL lost = FALSE;
                if (text[i] >= L' ' && text[i] != 0x7F
                    && WideCharToMultiByte(notices::kGameCodePage, WC_NO_BEST_FIT_CHARS, &text[i], 1, &letter, 1, nullptr, &lost) == 1
                    && !lost)
                    g_text += notices::Drawable(letter);
            }
        }

        void Paste()
        {
            if (!OpenClipboard(nullptr))
                return;
            const HANDLE data = GetClipboardData(CF_UNICODETEXT);
            if (const auto* text = data ? static_cast<const wchar_t*>(GlobalLock(data)) : nullptr)
            {
                Add(text, wcsnlen(text, GlobalSize(data) / sizeof(wchar_t)));
                GlobalUnlock(data);
            }
            CloseClipboard();
        }

        // What the key types in the player's own layout, whatever the system's code page is
        void Type(WPARAM key, LPARAM info)
        {
            BYTE keys[256];
            wchar_t wide[8];
            if (!GetKeyboardState(keys))
                return;
            constexpr UINT kKeepState = 4;  // a dead key is not spent here
            const int count = ToUnicodeEx(static_cast<UINT>(key), (info >> 16) & 0xFF, keys, wide, 8, kKeepState, GetKeyboardLayout(0));
            if (count > 0)
                Add(wide, std::min(count, 8));
        }

        // True: the key was the chat's
        bool OnKey(WPARAM key, LPARAM info)
        {
            const bool repeated = (info & (1 << 30)) != 0;
            if (!g_open)
            {
                if (key != g_key || repeated || !CanType())
                    return false;
                g_open = true;
                g_at = g_sent.size();
                return true;
            }
            if (key == VK_RETURN)
            {
                if (!repeated)
                    Send();
            }
            else if (key == VK_ESCAPE)
            {
                g_text.clear();
                Close();
            }
            else if (key == VK_BACK)
            {
                if (!g_text.empty())
                    g_text.pop_back();
            }
            else if (key == VK_UP || key == VK_DOWN)
                GoThroughSent(key == VK_UP);
            else if (key == 'V' && (GetKeyState(VK_CONTROL) & 0x8000) && !(GetKeyState(VK_MENU) & 0x8000))
                Paste();
            else if (key == VK_SHIFT || key == VK_CONTROL || key == VK_CAPITAL)
                return false;  // the layout's switch among others
            else
                Type(key, info);
            return true;
        }

        // The window's messages as the game takes them out of the queue
        LRESULT CALLBACK MessageHook(int code, WPARAM removed, LPARAM pointer)
        {
            auto* const message = reinterpret_cast<MSG*>(pointer);
            if (code == HC_ACTION && removed == PM_REMOVE && message->message == WM_KEYDOWN && OnKey(message->wParam, message->lParam))
                message->message = WM_NULL;
            return CallNextHookEx(nullptr, code, removed, pointer);
        }

        // One hook for every reader of the keys: the game loop (Esc: the menu) and the menus' own
        using ReadKeyFn = uint32_t(__stdcall*)(void*);
        ReadKeyFn g_readKey = nullptr;

        uint32_t __stdcall ReadKeyHook(void* graph)
        {
            const uint32_t key = g_readKey(graph);
            if (Listening())
                return 0;
            return key ? key : dev::TakeMenuKey();
        }

        using UpdateControlsFn = void(__fastcall*)(void*, void*, int);
        UpdateControlsFn g_updateControls = nullptr;

        // The mouse still turns the camera; its buttons and the wheel shoot and change weapons
        bool Looks(const game::ControlBinding& binding)
        {
            return binding.device == game::kDeviceMouse && (binding.code == game::kMouseX || binding.code == game::kMouseY);
        }

        void __fastcall UpdateControlsHook(void* controls, void* edx, int updateInput)
        {
            g_updateControls(controls, edx, updateInput);
            if (!Listening())
                return;
            const auto* const bindings = Field<const game::ControlBinding*>(controls, game::kInputBindings);
            const int bound = bindings ? static_cast<int>(Field<const game::ControlBinding*>(controls, game::kInputBindings + 4) - bindings) : 0;
            using GetStateFn = int(__fastcall*)(void*, void*, float**, bool);
            for (const bool pressedOnly : {false, true})
            {
                float* values = nullptr;
                const int count = reinterpret_cast<GetStateFn>(game::kInputGetState)(controls, nullptr, &values, pressedOnly);
                for (int i = 0; values && i < count; ++i)
                    if (i >= bound || !Looks(bindings[i]))
                        values[i] = 0.0f;
            }
        }

        // The line being typed is one more of the game's, only while the HUD is drawn
        game::HudConsole g_saved;
        bool g_borrowed = false;

        bool MapShown() { return net::IsActive() && hud::Shows(game::kHudMap) && Field<uint8_t>(Hud(), game::kHudMapEnabled); }

        // Who the marks on the city's map are: over it, where the console's lines are, which it covers half of
        void DrawRoster()
        {
            constexpr float kLeft = 9.0f, kBottom = 495.0f, kLine = 16.0f;
            const std::vector<roster::Line> lines = roster::Lines();
            float y = kBottom - kLine * static_cast<float>(lines.size() + (g_open ? 1 : 0));
            for (const roster::Line& line : lines)
            {
                hud::Text({kLeft, y}, line.text.c_str(), line.color);
                y += kLine;
            }
        }

        void BeforeHud()
        {
            const bool map = MapShown();
            if (!g_open && !map)
                return;
            auto& console = Field<game::HudConsole>(Hud(), game::kHudConsole);
            g_saved = console;
            g_borrowed = true;
            if (map)
                console.first = console.count = 0;
            if (!g_open)
                return;
            if (console.count == game::kHudConsoleLines)
                console.first = (console.first + 1) % game::kHudConsoleLines;
            else
                ++console.count;
            const uint32_t line = (console.first + console.count - 1) % game::kHudConsoleLines;
            // Neither the nick nor the player's colour: those come once it is sent, and so it is seen that it was
            std::string text = "> " + g_text + "_";
            if (text.size() > notices::kLineLength)  // its end is what is being typed
                text.erase(0, text.size() - notices::kLineLength);
            strcpy(console.texts[line], text.c_str());
            console.colors[line] = kTypedColor;
            console.seconds[line] = 1.0f;
        }

        void AfterHud()
        {
            if (g_borrowed)
                Field<game::HudConsole>(Hud(), game::kHudConsole) = g_saved;
            g_borrowed = false;
            if (MapShown())
                DrawRoster();
        }

        std::string Clean(const char* received)
        {
            std::string text(received, strnlen(received, kMaxText));
            for (char& letter : text)
                if (static_cast<unsigned char>(letter) < ' ')
                    letter = ' ';
            return text;
        }

        std::string ActionOf(const char* nick, const std::string& text) { return "* " + notices::ToGameText(nick) + " " + text; }

        void OnPrivateChat(const net::PrivateChatMsg& msg)
        {
            Show(msg.id, notices::ToGameText(players::NickOf(msg.id)) + notices::ToGameText(language::Pick(" лично вам: ", " to you only: "))
                + Clean(msg.text));
        }

        void OnChat(const net::ChatMsg& msg)
        {
            const std::string text = Clean(msg.text);
            LOG_IF(Net, "chat: %u letters from player %u", static_cast<unsigned>(text.size()), msg.id);
            const char* const nick = players::NickOf(msg.id);
            Show(msg.id, msg.action ? ActionOf(nick, text) : LineOf(nick, text));
        }

        bool Init()
        {
            net::On<net::ChatMsg>(OnChat);
            net::On<net::PrivateChatMsg>(OnPrivateChat);
            hud::OnDraw(BeforeHud, AfterHud);
            const auto engine = reinterpret_cast<uintptr_t>(GetModuleHandleA("LS3DF.dll"));
            return engine && game::Hook(engine + game::kReadKeyInEngine, &ReadKeyHook, &g_readKey)
                && game::Hook(game::kInputUpdate, &UpdateControlsHook, &g_updateControls);
        }

        void Tick(float)
        {
            // Not in Init: the window's thread is the one that ticks
            static const HHOOK hook = SetWindowsHookExA(WH_GETMESSAGE, MessageHook, nullptr, GetCurrentThreadId());
            static bool told = false;
            if (!hook && !told)
                LOG("chat: no keyboard, error %lu", GetLastError());
            told = true;
            if (g_open && !CanType())
                Close();  // the text stays for the next time
        }
    }

    void Say(const std::string& text, bool action)
    {
        net::ChatMsg msg;
        msg.action = action;
        strncpy(msg.text, text.c_str(), kMaxText);
        net::Send(msg);
        Show(net::LocalId(), action ? ActionOf(net::LocalNick(), text) : LineOf(net::LocalNick(), text));
    }

    void SayTo(uint8_t player, const std::string& text)
    {
        net::PrivateChatMsg msg;
        msg.to = player;
        strncpy(msg.text, text.c_str(), kMaxText);
        net::Send(msg);
        Show(net::LocalId(), notices::ToGameText(language::Pick("Лично, кому: ", "Only to ")) + notices::ToGameText(players::NickOf(player)) + ": " + text);
    }

    void SetKey(const std::string& name)
    {
        if (name.size() == 1 && isalnum(static_cast<unsigned char>(name[0])))
            g_key = toupper(static_cast<unsigned char>(name[0]));
        else if (_stricmp(name.c_str(), "Enter") != 0)
            LOG("[Chat] Key=%s: only Enter, a letter or a digit; Enter it is", name.c_str());
    }

    const Module kModule = {"chat", Init, Tick, nullptr, nullptr};
}
