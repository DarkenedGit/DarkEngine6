#pragma once
#include "Core/Utf16.h"

#include <cstdint>

struct HWND__;

namespace Dark
{

    class Input;

    // Optional early message hook (e.g. ImGui). Return true if the message was handled.
    using WindowMessageHook = bool (*)(void* hwnd, unsigned msg, unsigned long long wParam, long long lParam, void* user);

    class Window
    {
    public:
        Window(const char* title, uint32_t width, uint32_t height);
        ~Window();

        bool     shouldClose() const;
        void     pollEvents();
        double   getTime() const; // seconds since window creation; double so frame deltas stay exact after hours

        uint32_t width()  const { return m_width; }
        uint32_t height() const { return m_height; }
        // Physical-pixel scale (96 DPI = 1.0). Valid after construction.
        float    dpiScale() const { return m_dpiScale; }
        // True if WM_SIZE changed the client area since the last call.
        bool     takeSizeChanged();
        // True if WM_DPICHANGED wrote m_dpiScale since the last call.
        bool     takeDpiChanged();
        bool     isMinimized() const { return m_minimized; }
        bool     isFocused() const { return m_focused; }
        void*    nativeHandle() const; // HWND on Win32

        // Keyboard / focus events are forwarded to this Input (optional).
        void setInput(Input* input) { m_input = input; }
        Input* input() const { return m_input; }

        void setCursorCaptured(bool capture);
        bool cursorCaptured() const { return m_cursorCaptured; }

        // Called on WM_CLOSE (the X button, Alt+F4, taskbar close). Return false to keep the window open;
        // the owner then closes it later with requestClose(). Runs on the thread that pumps messages.
        using WindowCloseHook = bool (*)(void* user);
        void setCloseHook(WindowCloseHook hook, void* user = nullptr)
        {
            m_closeHook     = hook;
            m_closeHookUser = user;
        }

        void setMessageHook(WindowMessageHook hook, void* user = nullptr)
        {
            m_msgHook = hook;
            m_msgHookUser = user;
        }

    private:
        static long long __stdcall wndProc(HWND__* hwnd, unsigned msg, unsigned long long wp, long long lp);
        static void enableProcessDpiAwareness();
        void recenterCapturedCursor();

        HWND__*  m_hwnd   = nullptr;
        uint32_t m_width  = 0;
        uint32_t m_height = 0;
        float    m_dpiScale = 1.0f;
        bool     m_closed = false;
        bool     m_sizeChanged = false;
        bool     m_dpiChanged  = false;
        bool     m_minimized = false;
        bool     m_focused = true;
        bool     m_cursorCaptured = false;
        Input*   m_input  = nullptr;
        // Joins the two WM_CHAR messages of a surrogate pair.
        Utf16Assembler m_charAssembler;

        WindowCloseHook   m_closeHook     = nullptr;
        void*             m_closeHookUser = nullptr;
        WindowMessageHook m_msgHook     = nullptr;
        void*             m_msgHookUser = nullptr;
    };

} // namespace Dark

