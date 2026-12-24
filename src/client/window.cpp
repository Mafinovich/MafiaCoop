#include "window.h"

#define DIRECTINPUT_VERSION 0x0800
#include <Windows.h>
#include <dinput.h>
#include <MinHook.h>
#include <cstring>

#include "log.h"

namespace coop::window
{
    namespace
    {
        constexpr DWORD kStyle = WS_OVERLAPPEDWINDOW;
        constexpr DWORD kExStyle = WS_EX_APPWINDOW;
        constexpr UINT kFillMonitor = WM_APP + 0x4D43;  // ours: the picture over the whole borderless window

        // Vtable slots of IDirectInput8A / IDirectInputDevice8A
        constexpr int kCreateDeviceSlot = 3;
        constexpr int kGetDeviceStateSlot = 9;
        constexpr int kGetDeviceDataSlot = 10;
        constexpr int kSetCooperativeLevelSlot = 13;

        using CreateWindowExAFn = HWND(WINAPI*)(DWORD, LPCSTR, LPCSTR, DWORD, int, int, int, int, HWND, HMENU, HINSTANCE, LPVOID);
        using SetFocusFn = HWND(WINAPI*)(HWND);
        using ClipCursorFn = BOOL(WINAPI*)(const RECT*);
        using SetCursorPosFn = BOOL(WINAPI*)(int, int);
        using DirectInput8CreateFn = HRESULT(WINAPI*)(HINSTANCE, DWORD, REFIID, LPVOID*, LPUNKNOWN);
        using CreateDeviceFn = HRESULT(STDMETHODCALLTYPE*)(IDirectInput8A*, REFGUID, LPDIRECTINPUTDEVICE8A*, LPUNKNOWN);
        using GetDeviceStateFn = HRESULT(STDMETHODCALLTYPE*)(IDirectInputDevice8A*, DWORD, LPVOID);
        using GetDeviceDataFn = HRESULT(STDMETHODCALLTYPE*)(IDirectInputDevice8A*, DWORD, LPDIDEVICEOBJECTDATA, LPDWORD, DWORD);
        using SetCooperativeLevelFn = HRESULT(STDMETHODCALLTYPE*)(IDirectInputDevice8A*, HWND, DWORD);

        CreateWindowExAFn g_createWindowExA = nullptr;
        SetFocusFn g_setFocus = nullptr;
        ClipCursorFn g_clipCursor = nullptr;
        SetCursorPosFn g_setCursorPos = nullptr;
        DirectInput8CreateFn g_directInput8Create = nullptr;
        CreateDeviceFn g_createDevice = nullptr;
        GetDeviceStateFn g_getDeviceState = nullptr;
        GetDeviceDataFn g_getDeviceData = nullptr;
        SetCooperativeLevelFn g_setCooperativeLevel = nullptr;

        display::Config g_config;
        HWND g_window = nullptr;        // the engine's top-level "LS3D" window
        HWND g_renderWindow = nullptr;  // its child that Direct3D renders into
        WNDPROC g_gameWndProc = nullptr;
        WNDPROC g_gameRenderWndProc = nullptr;
        IDirectInputDevice8A* g_mouse = nullptr;
        IDirectInputDevice8A* g_keyboard = nullptr;

        bool g_captured = false;        // the game owns the mouse
        bool g_swallowClick = false;    // the click that captured the mouse must not reach the game
        bool g_wasMuted = true;
        bool g_releasePending = false;  // muting began: the game must still see the held buttons go up
        int g_cursorShowCount = 0;      // ShowCursor(TRUE) calls we made to reveal the cursor
        bool g_inSizeMove = false;

        template <typename T>
        bool Hook(void* target, T* detour, T** original)
        {
            return MH_CreateHook(target, reinterpret_cast<LPVOID>(detour), reinterpret_cast<LPVOID*>(original)) == MH_OK
                && MH_EnableHook(target) == MH_OK;
        }

        template <typename T>
        bool HookApi(const wchar_t* module, const char* name, T* detour, T** original)
        {
            LPVOID target = nullptr;
            return MH_CreateHookApiEx(module, name, reinterpret_cast<LPVOID>(detour),
                       reinterpret_cast<LPVOID*>(original), &target) == MH_OK
                && MH_EnableHook(target) == MH_OK;
        }

        void* VtableEntry(void* object, int slot)
        {
            return (*reinterpret_cast<void***>(object))[slot];
        }

        bool IsEngineClass(LPCSTR className)
        {
            return className && !IS_INTRESOURCE(className) && strcmp(className, "LS3D") == 0;
        }

        // GM_Menu integrates DirectInput deltas into this cursor position (back buffer pixels)
        constexpr uintptr_t kMenuMouseX = 0x006BD8A0;
        constexpr uintptr_t kMenuMouseY = 0x006BD8A4;

        // While the mouse was free the game cursor stood still; put it where the Windows cursor is now
        void SyncMenuCursor()
        {
            POINT cursor;
            RECT client;
            if (!g_renderWindow || !GetCursorPos(&cursor) || !ScreenToClient(g_renderWindow, &cursor)
                || !GetClientRect(g_renderWindow, &client) || client.right <= 0 || client.bottom <= 0)
                return;

            *reinterpret_cast<int*>(kMenuMouseX) = cursor.x * g_config.width / client.right;
            *reinterpret_cast<int*>(kMenuMouseY) = cursor.y * g_config.height / client.bottom;
        }

        // Keeps the hidden Windows cursor inside the picture so a stray click can't land on another window
        void ClipToRenderWindow()
        {
            RECT rect;
            if (g_renderWindow && GetClientRect(g_renderWindow, &rect))
            {
                MapWindowPoints(g_renderWindow, nullptr, reinterpret_cast<POINT*>(&rect), 2);
                g_clipCursor(&rect);
            }
        }

        // Runs on the game's window thread only (window procedures)
        void SetCaptured(bool captured)
        {
            if (captured == g_captured)
                return;
            g_captured = captured;

            if (captured)
            {
                g_swallowClick = true;
                SyncMenuCursor();
                ClipToRenderWindow();
                SetCursor(nullptr);
                for (; g_cursorShowCount > 0; --g_cursorShowCount)
                    ShowCursor(FALSE);
            }
            else
            {
                g_clipCursor(nullptr);
                // The engine hides the cursor with ShowCursor(FALSE); bring it back while the mouse is free
                while (g_cursorShowCount < 16 && ShowCursor(TRUE) < 0)
                    ++g_cursorShowCount;
            }
        }

        bool MouseBelongsToGame()
        {
            return g_captured && !g_inSizeMove && GetForegroundWindow() == g_window;
        }

        // Windows does not always say WM_ACTIVATE when the window comes to the front, and ignores the clipping done before that
        void NoticeFront()
        {
            static bool was = false;
            const bool front = GetForegroundWindow() == g_window;
            if (front && !was)
                PostMessageA(g_window, kFillMonitor, 0, 0);
            was = front;
        }

        bool MuteMouse()
        {
            if (g_config.borderless)
                NoticeFront();
            if (g_swallowClick && !(GetAsyncKeyState(VK_LBUTTON) & 0x8000) && !(GetAsyncKeyState(VK_RBUTTON) & 0x8000))
                g_swallowClick = false;
            const bool muted = !MouseBelongsToGame() || g_swallowClick;
            if (muted && !g_wasMuted)
                g_releasePending = true;
            g_wasMuted = muted;
            return muted;
        }

        // Synthetic "button up" events: otherwise a button held while the window lost focus stays
        // pressed for the game forever (endless fire, endless aim)
        DWORD WriteButtonReleases(LPDIDEVICEOBJECTDATA objects, DWORD objectSize, DWORD capacity)
        {
            DWORD written = 0;
            for (DWORD button = 0; button < 3 && written < capacity; ++button, ++written)
            {
                auto* event = reinterpret_cast<DIDEVICEOBJECTDATA*>(reinterpret_cast<BYTE*>(objects) + written * objectSize);
                memset(event, 0, objectSize);
                event->dwOfs = DIMOFS_BUTTON0 + button;
                event->dwData = 0;
                event->dwTimeStamp = GetTickCount();
            }
            return written;
        }

        // Over the picture: the arrow while the mouse is free, nothing while the game draws its own cursor
        LRESULT SetClientCursor()
        {
            SetCursor(g_captured ? nullptr : LoadCursorA(nullptr, IDC_ARROW));
            return TRUE;
        }

        LRESULT CALLBACK WndProcHook(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
        {
            switch (msg)
            {
            case kFillMonitor:
            {
                RECT client;
                if (g_renderWindow && GetClientRect(hwnd, &client))
                    SetWindowPos(g_renderWindow, nullptr, 0, 0, client.right, client.bottom, SWP_NOZORDER | SWP_NOACTIVATE);
                if (GetForegroundWindow() == hwnd)
                {
                    SetCaptured(true);
                    ClipToRenderWindow();
                }
                return 0;
            }

            // Window management goes straight to Windows; the engine never expected a resizable window
            case WM_NCHITTEST:
            case WM_NCLBUTTONDOWN:
            case WM_NCLBUTTONDBLCLK:
            case WM_NCLBUTTONUP:
            case WM_GETMINMAXINFO:
            case WM_SIZING:
            case WM_MOVING:
            case WM_WINDOWPOSCHANGING:
            case WM_WINDOWPOSCHANGED:
                return DefWindowProcA(hwnd, msg, wParam, lParam);

            case WM_ENTERSIZEMOVE:
                g_inSizeMove = true;
                return DefWindowProcA(hwnd, msg, wParam, lParam);

            case WM_EXITSIZEMOVE:
                g_inSizeMove = false;
                if (g_captured)
                    ClipToRenderWindow();
                return DefWindowProcA(hwnd, msg, wParam, lParam);

            case WM_SYSCOMMAND:
                switch (wParam & 0xFFF0)
                {
                case SC_MOVE:
                case SC_SIZE:
                case SC_MAXIMIZE:
                case SC_MINIMIZE:
                case SC_RESTORE:
                    return DefWindowProcA(hwnd, msg, wParam, lParam);
                case SC_KEYMENU:
                    return 0;  // Alt is a game key, it must not open the system menu
                }
                break;

            case WM_SETCURSOR:
                return LOWORD(lParam) == HTCLIENT ? SetClientCursor() : DefWindowProcA(hwnd, msg, wParam, lParam);

            // Whenever the window is (de)activated the mouse is free until the player clicks into the picture.
            // Over the whole monitor there is nothing else to click: it is the game's at once.
            case WM_ACTIVATE:
                SetCaptured(g_config.borderless && LOWORD(wParam) != WA_INACTIVE);
                break;

            // Direct3D stretches the back buffer to whatever size the render window has; the engine needs not know
            case WM_SIZE:
                if (wParam != SIZE_MINIMIZED && g_renderWindow)
                {
                    SetWindowPos(g_renderWindow, nullptr, 0, 0, LOWORD(lParam), HIWORD(lParam), SWP_NOZORDER | SWP_NOACTIVATE);
                    if (g_captured)
                        ClipToRenderWindow();
                }
                return 0;
            case WM_MOVE:
                return 0;
            }
            return CallWindowProcA(g_gameWndProc, hwnd, msg, wParam, lParam);
        }

        LRESULT CALLBACK RenderWndProcHook(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
        {
            switch (msg)
            {
            case WM_LBUTTONDOWN:
            case WM_RBUTTONDOWN:
                if (!g_captured)
                {
                    SetCaptured(true);
                    return 0;
                }
                break;

            case WM_SETCURSOR:
                return SetClientCursor();
            }
            return CallWindowProcA(g_gameRenderWndProc, hwnd, msg, wParam, lParam);
        }

        HWND WINAPI CreateWindowExAHook(DWORD exStyle, LPCSTR className, LPCSTR title, DWORD style,
            int x, int y, int width, int height, HWND parent, HMENU menu, HINSTANCE instance, LPVOID param)
        {
            if (!IsEngineClass(className) || (style & WS_CHILD) || g_window)
            {
                HWND created = g_createWindowExA(exStyle, className, title, style, x, y, width, height, parent, menu, instance, param);
                if (created && IsEngineClass(className) && (style & WS_CHILD) && g_window && parent == g_window)
                {
                    g_renderWindow = created;
                    g_gameRenderWndProc = reinterpret_cast<WNDPROC>(
                        SetWindowLongPtrA(created, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(&RenderWndProcHook)));
                    // The back buffer takes this window's size when the device is made, so it has to be the picture's until then.
                    // The game reads its messages only after that.
                    if (g_config.borderless)
                        PostMessageA(g_window, kFillMonitor, 0, 0);
                }
                return created;
            }

            // Outer size that gives the requested client area, centered in the work area
            RECT rect = {0, 0, g_config.width, g_config.height};
            AdjustWindowRectEx(&rect, kStyle, FALSE, kExStyle);
            int outerWidth = rect.right - rect.left;
            int outerHeight = rect.bottom - rect.top;

            RECT work;
            SystemParametersInfoA(SPI_GETWORKAREA, 0, &work, 0);
            int left = work.left + ((work.right - work.left) - outerWidth) / 2;
            int top = work.top + ((work.bottom - work.top) - outerHeight) / 2;
            if (g_config.borderless)
            {
                left = top = 0;  // the main monitor's corner
                outerWidth = GetSystemMetrics(SM_CXSCREEN);
                outerHeight = GetSystemMetrics(SM_CYSCREEN);
            }

            const DWORD newStyle = (g_config.borderless ? WS_POPUP : kStyle) | (g_config.background ? 0 : style & WS_VISIBLE);
            g_window = g_createWindowExA(kExStyle, className, title, newStyle, left, top, outerWidth, outerHeight,
                parent, menu, instance, param);
            if (g_window)
            {
                g_gameWndProc = reinterpret_cast<WNDPROC>(
                    SetWindowLongPtrA(g_window, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(&WndProcHook)));
                LOG("game window: %s, picture %dx%d, %dx%d at (%d, %d), was style %08lX", g_config.borderless ? "borderless" : "resizable",
                    g_config.width, g_config.height, outerWidth, outerHeight, left, top, style);
                if (g_config.background)
                    SetWindowPos(g_window, HWND_BOTTOM, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
            }
            return g_window;
        }

        // The engine takes the focus when it sets up the picture, and the window would come to the front with it
        HWND WINAPI SetFocusHook(HWND hwnd)
        {
            DWORD process = 0;
            GetWindowThreadProcessId(GetForegroundWindow(), &process);
            return g_config.background && process != GetCurrentProcessId() ? nullptr : g_setFocus(hwnd);
        }

        BOOL WINAPI ClipCursorHook(const RECT* rect)
        {
            if (rect && !MouseBelongsToGame())
                return g_clipCursor(nullptr);
            return g_clipCursor(rect);
        }

        BOOL WINAPI SetCursorPosHook(int x, int y)
        {
            if (!MouseBelongsToGame())
                return TRUE;
            return g_setCursorPos(x, y);
        }

        HRESULT STDMETHODCALLTYPE SetCooperativeLevelHook(IDirectInputDevice8A* device, HWND hwnd, DWORD flags)
        {
            if (device == g_mouse && (flags & DISCL_EXCLUSIVE))
            {
                // Exclusive mode makes Windows hide and trap the cursor by itself
                LOG("mouse cooperative level %08lX -> non-exclusive", flags);
                flags = (flags & ~DISCL_EXCLUSIVE) | DISCL_NONEXCLUSIVE;
            }
            else if (device == g_keyboard && (flags & DISCL_EXCLUSIVE))
            {
                // The chat needs the window's own key messages and the layout's switch. The Windows key stays off.
                flags = (flags & ~DISCL_EXCLUSIVE) | DISCL_NONEXCLUSIVE | DISCL_NOWINKEY;
            }
            return g_setCooperativeLevel(device, hwnd, flags);
        }

        HRESULT STDMETHODCALLTYPE GetDeviceStateHook(IDirectInputDevice8A* device, DWORD size, LPVOID data)
        {
            const HRESULT result = g_getDeviceState(device, size, data);
            if (device == g_mouse && SUCCEEDED(result) && data && MuteMouse())
                memset(data, 0, size);
            return result;
        }

        HRESULT STDMETHODCALLTYPE GetDeviceDataHook(IDirectInputDevice8A* device, DWORD objectSize,
            LPDIDEVICEOBJECTDATA objects, LPDWORD count, DWORD flags)
        {
            const DWORD capacity = count ? *count : 0;
            const HRESULT result = g_getDeviceData(device, objectSize, objects, count, flags);
            if (device != g_mouse || FAILED(result) || !count || !MuteMouse())
                return result;

            // The buffered events are consumed and dropped, except for the release of held buttons
            *count = 0;
            if (g_releasePending && objects && objectSize >= sizeof(DIDEVICEOBJECTDATA) && !(flags & DIGDD_PEEK))
            {
                *count = WriteButtonReleases(objects, objectSize, capacity);
                g_releasePending = false;
            }
            return result;
        }

        HRESULT STDMETHODCALLTYPE CreateDeviceHook(IDirectInput8A* input, REFGUID guid, LPDIRECTINPUTDEVICE8A* device, LPUNKNOWN outer)
        {
            const HRESULT result = g_createDevice(input, guid, device, outer);
            const bool mouse = IsEqualGUID(guid, GUID_SysMouse), keyboard = IsEqualGUID(guid, GUID_SysKeyboard);
            if (SUCCEEDED(result) && device && *device && (mouse || keyboard))
            {
                (mouse ? g_mouse : g_keyboard) = *device;
                if (!g_setCooperativeLevel)  // both have the same functions
                {
                    Hook(VtableEntry(*device, kSetCooperativeLevelSlot), &SetCooperativeLevelHook, &g_setCooperativeLevel);
                    Hook(VtableEntry(*device, kGetDeviceStateSlot), &GetDeviceStateHook, &g_getDeviceState);
                    Hook(VtableEntry(*device, kGetDeviceDataSlot), &GetDeviceDataHook, &g_getDeviceData);
                    LOG("input devices hooked");
                }
            }
            return result;
        }

        HRESULT WINAPI DirectInput8CreateHook(HINSTANCE instance, DWORD version, REFIID iid, LPVOID* out, LPUNKNOWN outer)
        {
            const HRESULT result = g_directInput8Create(instance, version, iid, out, outer);
            if (SUCCEEDED(result) && out && *out && !g_createDevice)
                Hook(VtableEntry(*out, kCreateDeviceSlot), &CreateDeviceHook, &g_createDevice);
            return result;
        }
    }

    bool InstallHooks(const display::Config& config)
    {
        if (!config.windowed)
            return true;

        g_config = config;
        // Sizes in real pixels: at a scale of 150% Windows would enlarge the window and blur the picture
        SetProcessDPIAware();
        return HookApi(L"user32", "CreateWindowExA", &CreateWindowExAHook, &g_createWindowExA)
            && HookApi(L"user32", "SetFocus", &SetFocusHook, &g_setFocus)
            && HookApi(L"user32", "ClipCursor", &ClipCursorHook, &g_clipCursor)
            && HookApi(L"user32", "SetCursorPos", &SetCursorPosHook, &g_setCursorPos)
            && HookApi(L"dinput8", "DirectInput8Create", &DirectInput8CreateHook, &g_directInput8Create);
    }
}
