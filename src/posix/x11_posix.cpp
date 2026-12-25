// X11 window, keyboard and mouse for the POSIX build. Xlib is loaded with
// dlopen and its types and entry points are declared here, so the binary links
// against libc and libm only and still starts on a machine with no X server.
#include "windows.h"

#include <dlfcn.h>

#include <chrono>
#include <cstdio>
#include <cstring>
#include <deque>
#include <string>
#include <vector>

namespace {

// ------------------------------------------------------------- Xlib subset
using XDisplay = void *;
using XWindow = unsigned long;
using XKeySym = unsigned long;
using XAtom = unsigned long;
using XBool = int;

struct XKeyEvent {
    int type;
    unsigned long serial;
    XBool send_event;
    XDisplay *display;
    XWindow window, root, subwindow;
    unsigned long time;
    int x, y, x_root, y_root;
    unsigned int state;
    unsigned int keycode;
    XBool same_screen;
};

struct XButtonEvent {
    int type;
    unsigned long serial;
    XBool send_event;
    XDisplay *display;
    XWindow window, root, subwindow;
    unsigned long time;
    int x, y, x_root, y_root;
    unsigned int state;
    unsigned int button;
    XBool same_screen;
};

struct XClientMessageEvent {
    int type;
    unsigned long serial;
    XBool send_event;
    XDisplay *display;
    XWindow window;
    XAtom message_type;
    int format;
    long data[5];
};

struct XEvent {
    int type;
    unsigned long pad[23];
};

struct XSetWindowAttributes {
    long background_pixmap;
    unsigned long background_pixel;
    long border_pixmap;
    unsigned long border_pixel;
    int bit_gravity;
    int win_gravity;
    int backing_store;
    unsigned long backing_planes;
    unsigned long backing_pixel;
    XBool save_under;
    long event_mask;
    long do_not_propagate_mask;
    XBool override_redirect;
    void *colormap;
    void *cursor;
};

struct Xlib {
    bool tried = false, available = false;
    void *library = nullptr;
    XDisplay *(*openDisplay)(const char *) = nullptr;
    int (*defaultScreen)(XDisplay *) = nullptr;
    XWindow (*rootWindow)(XDisplay *, int) = nullptr;
    XWindow (*createSimpleWindow)(XDisplay *, XWindow, int, int, unsigned int, unsigned int, unsigned int,
                                  unsigned long, unsigned long) = nullptr;
    int (*storeName)(XDisplay *, XWindow, const char *) = nullptr;
    int (*mapWindow)(XDisplay *, XWindow) = nullptr;
    int (*unmapWindow)(XDisplay *, XWindow) = nullptr;
    int (*destroyWindow)(XDisplay *, XWindow) = nullptr;
    int (*flush)(XDisplay *) = nullptr;
    int (*pending)(XDisplay *) = nullptr;
    int (*nextEvent)(XDisplay *, XEvent *) = nullptr;
    int (*lookupString)(XKeyEvent *, char *, int, XKeySym *, void *) = nullptr;
    XAtom (*internAtom)(XDisplay *, const char *, XBool) = nullptr;
    int (*setWMProtocols)(XDisplay *, XWindow, XAtom *, int) = nullptr;
    int (*sendEvent)(XDisplay *, XWindow, XBool, long, XEvent *) = nullptr;
    int (*queryPointer)(XDisplay *, XWindow, XWindow *, XWindow *, int *, int *, int *, int *, unsigned int *) = nullptr;
    int (*setInputFocus)(XDisplay *, XWindow, int, unsigned long) = nullptr;
    int (*raiseWindow)(XDisplay *, XWindow) = nullptr;
    XWindow (*getFocus)(XDisplay *) = nullptr;

    static Xlib &instance() {
        static Xlib xlib;
        if (!xlib.tried) {
            xlib.tried = true;
            xlib.library = dlopen("libX11.so.6", RTLD_NOW);
            if (!xlib.library)
                xlib.library = dlopen("libX11.so", RTLD_NOW);
            if (xlib.library) {
                auto load = [&](const char *name) { return dlsym(xlib.library, name); };
                xlib.openDisplay = reinterpret_cast<XDisplay *(*)(const char *)>(load("XOpenDisplay"));
                xlib.defaultScreen = reinterpret_cast<int (*)(XDisplay *)>(load("XDefaultScreen"));
                xlib.rootWindow = reinterpret_cast<XWindow (*)(XDisplay *, int)>(load("XRootWindow"));
                xlib.createSimpleWindow =
                    reinterpret_cast<XWindow (*)(XDisplay *, XWindow, int, int, unsigned int, unsigned int,
                                                 unsigned int, unsigned long, unsigned long)>(
                        load("XCreateSimpleWindow"));
                xlib.storeName = reinterpret_cast<int (*)(XDisplay *, XWindow, const char *)>(load("XStoreName"));
                xlib.mapWindow = reinterpret_cast<int (*)(XDisplay *, XWindow)>(load("XMapWindow"));
                xlib.unmapWindow = reinterpret_cast<int (*)(XDisplay *, XWindow)>(load("XUnmapWindow"));
                xlib.destroyWindow = reinterpret_cast<int (*)(XDisplay *, XWindow)>(load("XDestroyWindow"));
                xlib.flush = reinterpret_cast<int (*)(XDisplay *)>(load("XFlush"));
                xlib.pending = reinterpret_cast<int (*)(XDisplay *)>(load("XPending"));
                xlib.nextEvent = reinterpret_cast<int (*)(XDisplay *, XEvent *)>(load("XNextEvent"));
                xlib.lookupString = reinterpret_cast<int (*)(XKeyEvent *, char *, int, XKeySym *, void *)>(
                    load("XLookupString"));
                xlib.internAtom = reinterpret_cast<XAtom (*)(XDisplay *, const char *, XBool)>(load("XInternAtom"));
                xlib.setWMProtocols =
                    reinterpret_cast<int (*)(XDisplay *, XWindow, XAtom *, int)>(load("XSetWMProtocols"));
                xlib.sendEvent =
                    reinterpret_cast<int (*)(XDisplay *, XWindow, XBool, long, XEvent *)>(load("XSendEvent"));
                xlib.queryPointer = reinterpret_cast<int (*)(XDisplay *, XWindow, XWindow *, XWindow *, int *, int *,
                                                             int *, int *, unsigned int *)>(load("XQueryPointer"));
                xlib.setInputFocus =
                    reinterpret_cast<int (*)(XDisplay *, XWindow, int, unsigned long)>(load("XSetInputFocus"));
                xlib.raiseWindow = reinterpret_cast<int (*)(XDisplay *, XWindow)>(load("XRaiseWindow"));
                xlib.getFocus = reinterpret_cast<XWindow (*)(XDisplay *)>(load("XGetInputFocus"));
                xlib.available = xlib.openDisplay && xlib.defaultScreen && xlib.rootWindow && xlib.createSimpleWindow &&
                                 xlib.mapWindow && xlib.flush && xlib.pending && xlib.nextEvent;
            }
        }
        return xlib;
    }
};

// keysyms (X11 keysymdef.h values) to DirectInput scancodes, which are the
// numbers BGT's KEY_* constants carry.
struct KeyMap {
    unsigned long keysym;
    unsigned char code;
};

const KeyMap keyMap[] = {
    {0xFF1B, 0x01}, {0x0031, 0x02}, {0x0032, 0x03}, {0x0033, 0x04}, {0x0034, 0x05}, {0x0035, 0x06},
    {0x0036, 0x07}, {0x0037, 0x08}, {0x0038, 0x09}, {0x0039, 0x0A}, {0x0030, 0x0B}, {0x002D, 0x0C},
    {0x003D, 0x0D}, {0xFF08, 0x0E}, {0xFF09, 0x0F}, {0x0071, 0x10}, {0x0077, 0x11}, {0x0065, 0x12},
    {0x0072, 0x13}, {0x0074, 0x14}, {0x0079, 0x15}, {0x0075, 0x16}, {0x0069, 0x17}, {0x006F, 0x18},
    {0x0070, 0x19}, {0x005B, 0x1A}, {0x005D, 0x1B}, {0xFF0D, 0x1C}, {0xFFE3, 0x1D}, {0x0061, 0x1E},
    {0x0073, 0x1F}, {0x0064, 0x20}, {0x0066, 0x21}, {0x0067, 0x22}, {0x0068, 0x23}, {0x006A, 0x24},
    {0x006B, 0x25}, {0x006C, 0x26}, {0x003B, 0x27}, {0x0027, 0x28}, {0x0060, 0x29}, {0xFFE1, 0x2A},
    {0x005C, 0x2B}, {0x007A, 0x2C}, {0x0078, 0x2D}, {0x0063, 0x2E}, {0x0076, 0x2F}, {0x0062, 0x30},
    {0x006E, 0x31}, {0x006D, 0x32}, {0x002C, 0x33}, {0x002E, 0x34}, {0x002F, 0x35}, {0xFFE2, 0x36},
    {0xFFAA, 0x37}, {0xFFE9, 0x38}, {0x0020, 0x39}, {0xFFE5, 0x3A}, {0xFFBE, 0x3B}, {0xFFBF, 0x3C},
    {0xFFC0, 0x3D}, {0xFFC1, 0x3E}, {0xFFC2, 0x3F}, {0xFFC3, 0x40}, {0xFFC4, 0x41}, {0xFFC5, 0x42},
    {0xFFC6, 0x43}, {0xFFC7, 0x44}, {0xFF7F, 0x45}, {0xFF14, 0x46}, {0xFFB7, 0x47}, {0xFFB8, 0x48},
    {0xFFB9, 0x49}, {0xFFAD, 0x4A}, {0xFFB4, 0x4B}, {0xFFB5, 0x4C}, {0xFFB6, 0x4D}, {0xFFAB, 0x4E},
    {0xFFB1, 0x4F}, {0xFFB2, 0x50}, {0xFFB3, 0x51}, {0xFFB0, 0x52}, {0xFFAE, 0x53}, {0xFFC8, 0x57},
    {0xFFC9, 0x58}, {0xFFFF, 0xD3}, {0xFF50, 0xC7}, {0xFF52, 0xC8}, {0xFF55, 0xC9}, {0xFF51, 0xCB},
    {0xFF53, 0xCD}, {0xFF57, 0xCF}, {0xFF54, 0xD0}, {0xFF56, 0xD1}, {0xFF63, 0xD2}, {0xFFEB, 0xDB},
    {0xFFEC, 0xDC}, {0xFF67, 0xDD}, {0xFF13, 0xC5}, {0xFFE4, 0x9D}, {0xFFEA, 0xB8}, {0xFFAF, 0xB5},
    {0xFF91, 0x3B}, {0xFF95, 0xC7}, {0xFF9C, 0x4F}, {0xFF97, 0xC8}, {0xFF9E, 0x50}, {0xFF9D, 0xD0},
    {0xFF9F, 0xD1}, {0xFF9A, 0xCB}, {0xFF98, 0xCD}, {0xFF9B, 0xD3}, {0xFF9D, 0xD0},
};

struct State {
    XDisplay *display = nullptr;
    XWindow window = 0;
    bool open = false;
    std::string title;
    LRESULT (*procedure)(HWND, UINT, WPARAM, LPARAM) = nullptr;
    std::deque<MSG> queue;
    std::vector<bool> keys = std::vector<bool>(256, false);
    std::vector<bool> edges = std::vector<bool>(256, false);
    int mouseX = 0, mouseY = 0;
    bool mouseButtons[3]{false, false, false};
    XAtom deleteAtom = 0;
    bool warnedNoDisplay = false;
};

State &state() {
    static State value;
    return value;
}

unsigned char translate(XKeySym keysym) {
    for (const auto &entry : keyMap)
        if (entry.keysym == keysym)
            return entry.code;
    return 0;
}

void ensureDisplay() {
    auto &s = state();
    if (s.open || s.display)
        return;
    auto &xlib = Xlib::instance();
    if (!xlib.available)
        return;
    if (!std::getenv("DISPLAY")) {
        if (!s.warnedNoDisplay) {
            s.warnedNoDisplay = true;
            std::fprintf(stderr,
                         "bgt-next: no DISPLAY set, so there is no window and no keyboard; scripts run headless "
                         "and only forced key state is available\n");
        }
        return;
    }
    s.display = xlib.openDisplay(nullptr);
    if (s.display)
        s.open = true;
}

void pushKey(unsigned char code, bool down, const char *characters) {
    auto &s = state();
    if (code)
        s.keys[code] = down;
    if (down && characters && *characters) {
        std::wstring text;
        for (const unsigned char *at = reinterpret_cast<const unsigned char *>(characters); *at; ++at)
            text.push_back(static_cast<wchar_t>(*at));
        for (wchar_t c : text) {
            MSG message{};
            message.hwnd = reinterpret_cast<HWND>(s.window);
            message.message = WM_CHAR;
            message.wParam = static_cast<WPARAM>(c);
            s.queue.push_back(message);
        }
    }
}

void pump() {
    auto &s = state();
    ensureDisplay();
    if (!s.display)
        return;
    auto &xlib = Xlib::instance();
    while (xlib.pending(s.display) > 0) {
        XEvent event{};
        xlib.nextEvent(s.display, &event);
        switch (event.type) {
        case 2: { // KeyPress
            auto *key = reinterpret_cast<XKeyEvent *>(&event);
            char buffer[32]{};
            XKeySym keysym = 0;
            int count = xlib.lookupString ? xlib.lookupString(key, buffer, sizeof(buffer) - 1, &keysym, nullptr) : 0;
            if (count < 0)
                count = 0;
            buffer[count] = 0;
            pushKey(translate(keysym), true, buffer);
            break;
        }
        case 3: { // KeyRelease
            auto *key = reinterpret_cast<XKeyEvent *>(&event);
            char buffer[32]{};
            XKeySym keysym = 0;
            int count = xlib.lookupString ? xlib.lookupString(key, buffer, sizeof(buffer) - 1, &keysym, nullptr) : 0;
            if (count < 0)
                count = 0;
            pushKey(translate(keysym), false, nullptr);
            break;
        }
        case 4: { // ButtonPress
            auto *button = reinterpret_cast<XButtonEvent *>(&event);
            s.mouseX = button->x;
            s.mouseY = button->y;
            if (button->button >= 1 && button->button <= 3)
                s.mouseButtons[button->button - 1] = true;
            break;
        }
        case 5: { // ButtonRelease
            auto *button = reinterpret_cast<XButtonEvent *>(&event);
            s.mouseX = button->x;
            s.mouseY = button->y;
            if (button->button >= 1 && button->button <= 3)
                s.mouseButtons[button->button - 1] = false;
            break;
        }
        case 6: { // MotionNotify
            auto *motion = reinterpret_cast<XButtonEvent *>(&event);
            s.mouseX = motion->x;
            s.mouseY = motion->y;
            break;
        }
        case 33: { // ClientMessage
            auto *message = reinterpret_cast<XClientMessageEvent *>(&event);
            if (message->data[0] == static_cast<long>(s.deleteAtom)) {
                MSG queued{};
                queued.hwnd = reinterpret_cast<HWND>(s.window);
                queued.message = WM_CLOSE;
                s.queue.push_back(queued);
            }
            break;
        }
        default:
            break;
        }
    }
}

} // namespace

extern "C" {

ATOM RegisterClassW(const WNDCLASSW *type) {
    if (!type)
        return 0;
    auto &s = state();
    s.procedure = type->lpfnWndProc;
    return 1;
}

HWND CreateWindowExW(DWORD extendedStyle, LPCWSTR className, LPCWSTR title, DWORD style, int x, int y, int width,
                     int height, HWND parent, HMENU menu, HINSTANCE instance, LPVOID parameter) {
    (void)extendedStyle;
    (void)className;
    (void)style;
    (void)x;
    (void)y;
    (void)parent;
    (void)menu;
    (void)instance;
    (void)parameter;
    auto &s = state();
    ensureDisplay();
    if (!s.display) {
        // Headless: hand back a handle so the script keeps running, but there is
        // no window and no keyboard behind it.
        s.window = 1;
        return reinterpret_cast<HWND>(s.window);
    }
    auto &xlib = Xlib::instance();
    int screen = xlib.defaultScreen(s.display);
    auto root = xlib.rootWindow(s.display, screen);
    auto text = title ? std::wstring(title) : std::wstring();
    std::string narrow;
    for (wchar_t c : text)
        narrow.push_back(static_cast<char>(c));
    s.window = xlib.createSimpleWindow(s.display, root, 0, 0, width > 0 ? width : 640, height > 0 ? height : 360, 0,
                                       0, 0xFFFFFF);
    s.title = narrow;
    if (xlib.storeName)
        xlib.storeName(s.display, s.window, narrow.c_str());
    if (xlib.internAtom && xlib.setWMProtocols) {
        s.deleteAtom = xlib.internAtom(s.display, "WM_DELETE_WINDOW", 0);
        XAtom atoms[1] = {s.deleteAtom};
        xlib.setWMProtocols(s.display, s.window, atoms, 1);
    }
    xlib.mapWindow(s.display, s.window);
    xlib.flush(s.display);
    return reinterpret_cast<HWND>(s.window);
}

LRESULT DefWindowProcW(HWND window, UINT message, WPARAM wparam, LPARAM lparam) {
    (void)window;
    (void)message;
    (void)wparam;
    (void)lparam;
    return 0;
}

BOOL DestroyWindow(HWND window) {
    auto &s = state();
    if (s.display && s.window) {
        Xlib::instance().destroyWindow(s.display, s.window);
        Xlib::instance().flush(s.display);
    }
    s.window = 0;
    (void)window;
    return TRUE;
}

BOOL ShowWindow(HWND window, int command) {
    (void)window;
    auto &s = state();
    if (!s.display)
        return TRUE;
    if (command == SW_HIDE)
        Xlib::instance().unmapWindow(s.display, s.window);
    else
        Xlib::instance().mapWindow(s.display, s.window);
    Xlib::instance().flush(s.display);
    return TRUE;
}

BOOL SetWindowTextW(HWND window, LPCWSTR title) {
    (void)window;
    auto &s = state();
    std::string narrow;
    for (const wchar_t *at = title; at && *at; ++at)
        narrow.push_back(static_cast<char>(*at));
    s.title = narrow;
    if (s.display && s.window && Xlib::instance().storeName) {
        Xlib::instance().storeName(s.display, s.window, narrow.c_str());
        Xlib::instance().flush(s.display);
    }
    return TRUE;
}

int GetWindowTextW(HWND window, LPWSTR text, int size) {
    (void)window;
    auto &s = state();
    auto count = std::min<std::size_t>(s.title.size(), static_cast<std::size_t>(size - 1));
    for (std::size_t i = 0; i < count; ++i)
        text[i] = static_cast<wchar_t>(s.title[i]);
    text[count] = 0;
    return static_cast<int>(count);
}

int GetWindowTextLengthW(HWND window) {
    (void)window;
    return static_cast<int>(state().title.size());
}

LONG_PTR GetWindowLongPtrW(HWND window, int index) {
    (void)window;
    (void)index;
    return 0;
}

LONG_PTR SetWindowLongPtrW(HWND window, int index, LONG_PTR value) {
    (void)window;
    (void)index;
    (void)value;
    return 0;
}

BOOL PeekMessageW(MSG *message, HWND window, UINT filterMin, UINT filterMax, UINT remove) {
    (void)window;
    (void)filterMin;
    (void)filterMax;
    (void)remove;
    auto &s = state();
    pump();
    if (s.queue.empty())
        return FALSE;
    if (message)
        *message = s.queue.front();
    s.queue.pop_front();
    return TRUE;
}

BOOL TranslateMessage(const MSG *message) {
    (void)message;
    return TRUE;
}

LRESULT DispatchMessageW(const MSG *message) {
    auto &s = state();
    if (!message)
        return 0;
    if (s.procedure && message->message != WM_CHAR)
        return s.procedure(message->hwnd, message->message, message->wParam, message->lParam);
    if (message->message == WM_CHAR && s.procedure)
        return s.procedure(message->hwnd, message->message, message->wParam, message->lParam);
    return 0;
}

BOOL IsDialogMessageW(HWND window, MSG *message) {
    (void)window;
    (void)message;
    return FALSE;
}

BOOL PostMessageW(HWND window, UINT message, WPARAM wparam, LPARAM lparam) {
    MSG value{};
    value.hwnd = window;
    value.message = message;
    value.wParam = wparam;
    value.lParam = lparam;
    state().queue.push_back(value);
    return TRUE;
}

LRESULT SendMessageW(HWND window, UINT message, WPARAM wparam, LPARAM lparam) {
    auto &s = state();
    if (s.procedure)
        return s.procedure(window, message, wparam, lparam);
    return 0;
}

HWND GetForegroundWindow() {
    auto &s = state();
    if (!s.display)
        return reinterpret_cast<HWND>(s.window ? s.window : 1);
    auto &xlib = Xlib::instance();
    if (!xlib.getFocus)
        return reinterpret_cast<HWND>(s.window);
    XWindow focus = 0;
    int revert = 0;
    // XGetInputFocus takes an int* for revert
    using GetFocusFn = int (*)(XDisplay *, XWindow *, int *);
    auto getFocus = reinterpret_cast<GetFocusFn>(dlsym(xlib.library, "XGetInputFocus"));
    if (!getFocus)
        return reinterpret_cast<HWND>(s.window);
    getFocus(s.display, &focus, &revert);
    if (focus == s.window || focus == 1 /*PointerRoot*/)
        return reinterpret_cast<HWND>(s.window);
    return reinterpret_cast<HWND>(focus);
}

BOOL SetForegroundWindow(HWND window) {
    auto &s = state();
    if (!s.display)
        return TRUE;
    auto &xlib = Xlib::instance();
    if (xlib.setInputFocus)
        xlib.setInputFocus(s.display, static_cast<XWindow>(reinterpret_cast<std::intptr_t>(window)), 1, 0);
    if (xlib.raiseWindow)
        xlib.raiseWindow(s.display, s.window);
    xlib.flush(s.display);
    return TRUE;
}

HWND FindWindowW(LPCWSTR className, LPCWSTR title) {
    (void)className;
    (void)title;
    auto &s = state();
    return reinterpret_cast<HWND>(s.window);
}

HWND GetDesktopWindow() { return nullptr; }

BOOL EnableWindow(HWND window, BOOL enable) {
    (void)window;
    (void)enable;
    return TRUE;
}

HWND SetFocus(HWND window) {
    SetForegroundWindow(window);
    return window;
}

HCURSOR LoadCursor(HINSTANCE instance, LPCWSTR name) {
    (void)instance;
    (void)name;
    return nullptr;
}

BOOL GetCursorPos(POINT *point) {
    auto &s = state();
    if (point) {
        point->x = s.mouseX;
        point->y = s.mouseY;
    }
    return TRUE;
}

BOOL ScreenToClient(HWND window, POINT *point) {
    (void)window;
    (void)point;
    return TRUE;
}

short GetAsyncKeyState(int key) {
    auto &s = state();
    pump();
    auto index = key & 0xFF;
    bool down = s.keys[index];
    bool edge = s.edges[index];
    s.edges[index] = false;
    short result = 0;
    if (down)
        result = static_cast<short>(result | static_cast<short>(0x8000));
    if (edge)
        result = static_cast<short>(result | 1);
    return result;
}

UINT MapVirtualKeyW(UINT code, UINT mapType) {
    if (mapType == MAPVK_VSC_TO_VK_EX)
        return code; // the X11 table is indexed by scan code, so pass it back
    return code;
}

HHOOK SetWindowsHookExW(int type, LRESULT (*procedure)(int, WPARAM, LPARAM), HINSTANCE instance, DWORD thread) {
    (void)type;
    (void)procedure;
    (void)instance;
    (void)thread;
    static int token = 0;
    return reinterpret_cast<HHOOK>(++token);
}

BOOL UnhookWindowsHookEx(HHOOK hook) {
    (void)hook;
    return TRUE;
}

LRESULT CallNextHookEx(HHOOK hook, int code, WPARAM wparam, LPARAM lparam) {
    (void)hook;
    (void)code;
    (void)wparam;
    (void)lparam;
    return 0;
}

int MessageBoxW(HWND window, LPCWSTR text, LPCWSTR title, UINT type) {
    (void)window;
    (void)type;
    std::string narrow;
    for (const wchar_t *at = title; at && *at; ++at)
        narrow.push_back(static_cast<char>(*at));
    std::string body;
    for (const wchar_t *at = text; at && *at; ++at)
        body.push_back(static_cast<char>(*at));
    std::fprintf(stderr, "bgt-next message box: %s: %s\n", narrow.c_str(), body.c_str());
    return IDNO;
}

int GetSystemMetrics(int index) {
    (void)index;
    return 0;
}

} // extern "C"
