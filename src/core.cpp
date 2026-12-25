#include "runtime.hpp"
#include <windows.h>
#include <array>
#include <cmath>
#include <dinput.h>
#include <fstream>
#include <iostream>
#include <limits>
#include <map>
#include <mutex>
#include <random>
#include <scriptdictionary/scriptdictionary.h>
#include <scriptmath/scriptmath.h>
#include <scriptstdstring/scriptstdstring.h>
#include <sstream>

namespace bgt {
thread_local Runtime *active = nullptr;
namespace {
HWND gameWindow = nullptr;
std::wstring inputCharacters;
HHOOK keyboardHook = nullptr;
int wheel = 0;
std::array<signed char, 256> forced{};
std::array<bool, 256> pressedState{}, releasedState{};
std::mt19937 randomEngine(std::random_device{}());
std::map<std::string, int> constants;
double version = 1.3;
LRESULT CALLBACK windowProcedure(HWND window, UINT message, WPARAM wparam, LPARAM lparam) {
    if (message == WM_CHAR) {
        inputCharacters.push_back(static_cast<wchar_t>(wparam));
        return 0;
    }
    if (message == WM_MOUSEWHEEL) {
        wheel += GET_WHEEL_DELTA_WPARAM(wparam);
        return 0;
    }
    if (message == WM_CLOSE) {
        if (active)
            active->requestedExit = true;
        ShowWindow(window, SW_HIDE);
        return 0;
    }
    return DefWindowProcW(window, message, wparam, lparam);
}
void messages(const asSMessageInfo *message, void *) {
    const char *level = message->type == asMSGTYPE_ERROR     ? "error"
                        : message->type == asMSGTYPE_WARNING ? "warning"
                                                             : "info";
    std::cerr << message->section << ':' << message->row << ':' << message->col << ": " << level << ": "
              << message->message << '\n';
}
int includeFile(const char *requested, const char *from, CScriptBuilder *builder, void *parameter) {
    auto *runtime = static_cast<Runtime *>(parameter);
    fs::path name = fs::u8path(requested);
    std::vector<fs::path> candidates{fs::u8path(from).parent_path() / name};
    for (const auto &base : runtime->includePaths)
        candidates.push_back(base / name);
    for (const auto &path : candidates) {
        if (fs::is_regular_file(path)) {
            auto value = fs::absolute(path).generic_u8string();
            std::ifstream input(path, std::ios::binary);
            std::string source((std::istreambuf_iterator<char>(input)), {});
            if (source.rfind("SFPv", 0) == 0) {
                if (source.size() > 256 * 1024 * 1024) {
                    std::cerr << "Included pack exceeds 256 MiB\n";
                    return -1;
                }
                runtime->embeddedPacks[requested] = std::move(source);
                return 1;
            }
            return builder->AddSectionFromMemory(reinterpret_cast<const char *>(value.c_str()), source.data(),
                                                 static_cast<asUINT>(source.size()));
        }
    }
    std::cerr << "include not found: " << requested << '\n';
    return -1;
}
void lineCallback(asIScriptContext *context, void *) {
    profileLine(context);
    if (active && ((active->hasDeadline && std::chrono::steady_clock::now() >= active->deadline) ||
                   active->requestedExit))
        context->Abort();
}
void exitScript() {
    if (active)
        active->requestedExit = true;
    if (auto *context = asGetActiveContext())
        context->Abort();
}
void print(const std::string &value) {
    std::cout << value << '\n';
}
bool assertion(bool value) {
    if (!value)
        exception("Assertion failed");
    return value;
}
bool wait(int milliseconds) {
    if (milliseconds < 0) {
        setError(ERROR_INVALID_PARAMETER, "Negative wait duration");
        return false;
    }
    auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds(milliseconds);
    do {
        pumpMessages();
        if (active && active->requestedExit) {
            exitScript();
            return false;
        }
        if (active && active->hasDeadline && std::chrono::steady_clock::now() >= active->deadline) {
            asGetActiveContext()->Abort();
            return false;
        }
        if (milliseconds)
            Sleep(1);
    } while (std::chrono::steady_clock::now() < end);
    return true;
}
bool showWindow(const std::string &title) {
    if (!gameWindow) {
        WNDCLASSW type{};
        type.lpfnWndProc = windowProcedure;
        type.hInstance = GetModuleHandleW(nullptr);
        type.lpszClassName = L"BgtNextGameWindow";
        type.hCursor = LoadCursor(nullptr, IDC_ARROW);
        RegisterClassW(&type);
        gameWindow =
            CreateWindowExW(0, type.lpszClassName, wide(title).c_str(), WS_OVERLAPPEDWINDOW, CW_USEDEFAULT,
                            CW_USEDEFAULT, 640, 360, nullptr, nullptr, type.hInstance, nullptr);
        if (!gameWindow) {
            setError(GetLastError(), "Cannot create game window");
            return false;
        }
    }
    SetWindowTextW(gameWindow, wide(title).c_str());
    ShowWindow(gameWindow, SW_SHOW);
    SetForegroundWindow(gameWindow);
    return true;
}
bool setTitle(const std::string &value) {
    return gameWindow && SetWindowTextW(gameWindow, wide(value).c_str());
}
bool hideWindow() {
    if (!gameWindow)
        return false;
    ShowWindow(gameWindow, SW_HIDE);
    return true;
}
bool windowActive() {
    return gameWindow && GetForegroundWindow() == gameWindow;
}
std::string getCharacters() {
    pumpMessages();
    auto result = utf8(inputCharacters);
    inputCharacters.clear();
    return result;
}
LRESULT CALLBACK keyboardProcedure(int code, WPARAM event, LPARAM parameter) {
    if (code == HC_ACTION && gameWindow && GetForegroundWindow() == gameWindow) {
        auto *key = reinterpret_cast<KBDLLHOOKSTRUCT *>(parameter);
        if (key->vkCode == VK_LWIN || key->vkCode == VK_RWIN ||
            (key->vkCode == VK_TAB && (key->flags & LLKHF_ALTDOWN)))
            return 1;
    }
    return CallNextHookEx(keyboardHook, code, event, parameter);
}
bool installKeyhook() {
    if (!keyboardHook)
        keyboardHook = SetWindowsHookExW(WH_KEYBOARD_LL, keyboardProcedure, GetModuleHandleW(nullptr), 0);
    return keyboardHook != nullptr;
}
bool uninstallKeyhook() {
    if (!keyboardHook)
        return true;
    bool result = UnhookWindowsHookEx(keyboardHook);
    keyboardHook = nullptr;
    return result;
}
int mouseZ() {
    pumpMessages();
    int result = wheel;
    wheel = 0;
    return result;
}
bool alert(const std::string &title, const std::string &message) {
    MessageBoxW(gameWindow, wide(message).c_str(), wide(title).c_str(), MB_OK);
    return true;
}
int question(const std::string &title, const std::string &message) {
    return MessageBoxW(gameWindow, wide(message).c_str(), wide(title).c_str(),
                       MB_YESNOCANCEL | MB_ICONQUESTION) == IDYES
               ? 1
               : 0;
}
int virtualKey(int key) {
    UINT scan = key & 127;
    if (key & 128)
        scan |= 0xe000;
    return MapVirtualKeyW(scan, MAPVK_VSC_TO_VK_EX);
}
bool keyDown(int key) {
    pumpMessages();
    if (key < 0 || key > 255) {
        setError(ERROR_INVALID_PARAMETER, "Keyboard code out of range");
        return false;
    }
    if (forced[key])
        return forced[key] > 0;
    return (GetAsyncKeyState(virtualKey(key)) & 0x8000) != 0;
}
bool keyUp(int key) {
    return !keyDown(key);
}
bool keyPressed(int key) {
    if (key < 0 || key > 255)
        return false;
    bool state = keyDown(key), result = state && !pressedState[key];
    pressedState[key] = state;
    return result;
}
bool keyReleased(int key) {
    if (key < 0 || key > 255)
        return false;
    bool state = keyDown(key), result = !state && releasedState[key];
    releasedState[key] = state;
    return result;
}
bool forceDown(int key) {
    if (key < 0 || key > 255)
        return false;
    forced[key] = 1;
    return true;
}
bool forceUp(int key) {
    if (key < 0 || key > 255)
        return false;
    forced[key] = -1;
    return true;
}
bool resetForced(int key) {
    if (key < 0 || key > 255)
        return false;
    forced[key] = 0;
    return true;
}
bool resetAllForced() {
    forced.fill(0);
    return true;
}
CScriptArray *keys(bool (*predicate)(int)) {
    auto *type = active->engine->GetTypeInfoByDecl("array<int>");
    auto *result = CScriptArray::Create(type);
    for (int i = 0; i < 256; ++i)
        if (predicate(i))
            result->InsertLast(&i);
    return result;
}
CScriptArray *keysDown() {
    return keys(keyDown);
}
CScriptArray *keysUp() {
    return keys(keyUp);
}
CScriptArray *keysPressed() {
    return keys(keyPressed);
}
CScriptArray *keysReleased() {
    return keys(keyReleased);
}
int mouseX() {
    POINT point{};
    GetCursorPos(&point);
    if (gameWindow)
        ScreenToClient(gameWindow, &point);
    return point.x;
}
int mouseY() {
    POINT point{};
    GetCursorPos(&point);
    if (gameWindow)
        ScreenToClient(gameWindow, &point);
    return point.y;
}
bool mouseDown(int button) {
    const int codes[] = {VK_LBUTTON, VK_RBUTTON, VK_MBUTTON, VK_XBUTTON1, VK_XBUTTON2};
    return button >= 0 && button < 5 && (GetAsyncKeyState(codes[button]) & 0x8000);
}
bool mousePressed(int button) {
    static std::array<bool, 5> previous{};
    if (button < 0 || button >= 5)
        return false;
    bool value = mouseDown(button), result = value && !previous[button];
    previous[button] = value;
    return result;
}
bool mouseUpdate() {
    pumpMessages();
    return true;
}
bool clipboardCopy(const std::string &text) {
    auto value = wide(text);
    if (!OpenClipboard(gameWindow))
        return false;
    auto handle = GlobalAlloc(GMEM_MOVEABLE, (value.size() + 1) * sizeof(wchar_t));
    if (!handle) {
        CloseClipboard();
        return false;
    }
    auto *buffer = GlobalLock(handle);
    if (!buffer) {
        GlobalFree(handle);
        CloseClipboard();
        return false;
    }
    std::memcpy(buffer, value.c_str(), (value.size() + 1) * sizeof(wchar_t));
    GlobalUnlock(handle);
    bool result = EmptyClipboard() && SetClipboardData(CF_UNICODETEXT, handle);
    if (!result)
        GlobalFree(handle);
    CloseClipboard();
    return result;
}
std::string clipboardRead() {
    if (!OpenClipboard(gameWindow))
        return {};
    auto handle = GetClipboardData(CF_UNICODETEXT);
    std::string result;
    if (handle) {
        auto *text = static_cast<const wchar_t *>(GlobalLock(handle));
        if (text) {
            result = utf8(text);
            GlobalUnlock(handle);
        }
    }
    CloseClipboard();
    return result;
}
std::string environment(const std::string &name) {
    auto key = wide(name);
    auto size = GetEnvironmentVariableW(key.c_str(), nullptr, 0);
    if (!size)
        return {};
    std::wstring value(size, L'\0');
    auto count = GetEnvironmentVariableW(key.c_str(), value.data(), size);
    value.resize(count);
    return utf8(value);
}
std::string commandLine() {
    return active->commandLine;
}
std::string tempDirectory() {
    std::wstring path(32768, L'\0');
    auto count = GetTempPathW(static_cast<DWORD>(path.size()), path.data());
    if (!count || count >= path.size())
        return {};
    path.resize(count);
    return utf8(path);
}
bool scriptCompiled() {
    return active->compiled;
}
int currentLine() {
    return asGetActiveContext()->GetLineNumber();
}
std::string currentFile() {
    const char *section = nullptr;
    asGetActiveContext()->GetLineNumber(0, nullptr, &section);
    return section ? section : "";
}
std::string currentFunction() {
    auto *f = asGetActiveContext()->GetFunction();
    return f ? f->GetName() : "";
}
double stackSize() {
    return asGetActiveContext()->GetCallstackSize();
}
std::string callStack() {
    std::string result;
    auto *context = asGetActiveContext();
    for (asUINT i = 0; i < context->GetCallstackSize(); ++i) {
        auto *function = context->GetFunction(i);
        if (function)
            result += std::string(function->GetDeclaration()) + ":" +
                      std::to_string(context->GetLineNumber(i)) + "\n";
    }
    return result;
}
int lastError() {
    return active->lastError;
}
std::string errorText() {
    return active->lastErrorText;
}
bool errorOutput(const std::string &path) {
    active->errorOutput = path;
    return true;
}
void collect() {
    active->engine->GarbageCollect();
}
int randomNumber(int low, int high) {
    if (low > high) {
        setError(ERROR_INVALID_PARAMETER, "Invalid random range");
        return 0;
    }
    return std::uniform_int_distribution<int>(low, high)(randomEngine);
}
std::string randomState() {
    std::ostringstream out;
    out << randomEngine;
    return out.str();
}
bool randomSetState(const std::string &value) {
    std::istringstream in(value);
    std::mt19937 replacement;
    if (!(in >> replacement))
        return false;
    randomEngine = replacement;
    return true;
}
double rounded(double value, int places) {
    if (places < -308 || places > 308)
        return value;
    double scale = std::pow(10.0, places);
    return std::round(value * scale) / scale;
}
struct Timer {
    mutable std::atomic<int> refs{1};
    mutable std::chrono::steady_clock::time_point started = std::chrono::steady_clock::now();
    mutable double saved = 0;
    mutable bool paused = false;
    void addRef() const {
        ++refs;
    }
    void release() const {
        if (--refs == 0)
            delete this;
    }
    double elapsed() const {
        return saved +
               (paused ? 0
                       : std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started)
                             .count());
    }
    bool restart() const {
        started = std::chrono::steady_clock::now();
        saved = 0;
        paused = false;
        return true;
    }
    bool force(double value) const {
        if (!std::isfinite(value) || value < 0)
            return false;
        saved = value;
        started = std::chrono::steady_clock::now();
        return true;
    }
    bool pause() const {
        if (!paused) {
            saved = elapsed();
            paused = true;
        }
        return true;
    }
    bool resume() const {
        if (paused) {
            started = std::chrono::steady_clock::now();
            paused = false;
        }
        return true;
    }
    bool running() const {
        return !paused;
    }
};
Timer *newTimer() {
    return new Timer;
}
void arrayAliases(asIScriptEngine *e) {
    const auto method = [&](const char *declaration, asSFuncPtr function) {
        checked(e->RegisterObjectMethod("array<T>", declaration, function, asCALL_THISCALL), declaration);
    };
    method("void insert_at(uint, const T &in)", asMETHODPR(CScriptArray, InsertAt, (asUINT, void *), void));
    method("void insert_last(const T &in)", asMETHOD(CScriptArray, InsertLast));
    method("void remove_at(uint)", asMETHOD(CScriptArray, RemoveAt));
    method("void remove_last()", asMETHOD(CScriptArray, RemoveLast));
    method("void sort_ascending()", asMETHODPR(CScriptArray, SortAsc, (), void));
    method("void sort_ascending(uint,uint)", asMETHODPR(CScriptArray, SortAsc, (asUINT, asUINT), void));
    method("void sort_descending()", asMETHODPR(CScriptArray, SortDesc, (), void));
    method("void sort_descending(uint,uint)", asMETHODPR(CScriptArray, SortDesc, (asUINT, asUINT), void));
    method("bool is_empty() const", asMETHOD(CScriptArray, IsEmpty));
    method("int find_by_reference(const T &in) const",
           asMETHODPR(CScriptArray, FindByRef, (const void *) const, int));
    method("int find_by_reference(uint,const T &in) const",
           asMETHODPR(CScriptArray, FindByRef, (asUINT, const void *) const, int));
}
} // namespace
Runtime::~Runtime() {
    if (engine)
        engine->ShutDownAndRelease();
    uninstallKeyhook();
    shutdownUtilities();
    shutdownAudio();
    shutdownAssets();
    shutdownSpeech();
    if (gameWindow) {
        DestroyWindow(gameWindow);
        gameWindow = nullptr;
    }
    if (active == this)
        active = nullptr;
}
void *gameWindowHandle() {
    return gameWindow;
}
void checked(int result, const std::string &declaration) {
    if (result < 0)
        throw std::runtime_error("Cannot register " + declaration + " (" + std::to_string(result) + ")");
}
void exception(const std::string &message) {
    if (auto *context = asGetActiveContext())
        context->SetException(message.c_str());
}
void setError(int error, const std::string &message) {
    if (active) {
        active->lastError = error;
        active->lastErrorText = message;
    }
}
std::wstring wide(const std::string &text) {
    if (text.empty())
        return {};
    int count = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(), static_cast<int>(text.size()),
                                    nullptr, 0);
    if (!count) {
        exception("Invalid UTF-8");
        return {};
    }
    std::wstring value(count, L'\0');
    MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(), static_cast<int>(text.size()),
                        value.data(), count);
    return value;
}
std::string utf8(const std::wstring &text) {
    if (text.empty())
        return {};
    int count = WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0,
                                    nullptr, nullptr);
    std::string result(count, '\0');
    WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), result.data(), count, nullptr,
                        nullptr);
    return result;
}
CScriptArray *stringArray(const std::vector<std::string> &values) {
    auto *type = active->engine->GetTypeInfoByDecl("array<string>");
    auto *result = CScriptArray::Create(type, static_cast<asUINT>(values.size()));
    for (asUINT i = 0; i < result->GetSize(); ++i)
        *static_cast<std::string *>(result->At(i)) = values[i];
    return result;
}
void pumpMessages() {
#ifndef _WIN32
    // Children started with run(..., wait=false) are nobody's to wait for; the
    // signal handler only sets a flag and this is where it is read.
    reapFinishedChildren();
#endif
    MSG message{};
    while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) {
        TranslateMessage(&message);
        DispatchMessageW(&message);
    }
}
void initialize(Runtime &runtime) {
    active = &runtime;
    forced.fill(0);
    pressedState.fill(false);
    releasedState.fill(false);
    runtime.engine = asCreateScriptEngine();
    if (!runtime.engine)
        throw std::runtime_error("Cannot create AngelScript engine");
    auto *e = runtime.engine;
    checked(e->SetMessageCallback(asFUNCTION(messages), nullptr, asCALL_CDECL), "message callback");
    e->SetEngineProperty(asEP_ALLOW_UNSAFE_REFERENCES, true);
    e->SetEngineProperty(asEP_PROPERTY_ACCESSOR_MODE, 3);
    e->SetEngineProperty(asEP_ALLOW_IMPLICIT_HANDLE_TYPES, true);
    e->SetEngineProperty(asEP_INIT_GLOBAL_VARS_AFTER_BUILD, false);
    // bgt-next: BGT lets a script default-construct a class that only declares a
    // parameterised constructor, which decompiled games rely on.
    e->SetEngineProperty(asEP_ALWAYS_IMPL_DEFAULT_CONSTRUCT, true);
    checked(e->RegisterTypedef("long", "int"), "long");
    checked(e->RegisterTypedef("ulong", "uint"), "ulong");
    checked(e->RegisterTypedef("short", "int16"), "short");
    checked(e->RegisterTypedef("ushort", "uint16"), "ushort");
    RegisterStdString(e);
    RegisterScriptArray(e, true);
    // bgt-next: BGT lets scripts call the array accessors as plain methods, and
    // decompiled BGT games do (arr.get_length(), arr.set_length(n)). The add-on
    // registers them only as property accessors, which are not callable, so add
    // the callable forms here.
    checked(e->RegisterObjectMethod("array<T>", "uint get_length() const", asMETHOD(CScriptArray, GetSize),
                                    asCALL_THISCALL),
            "array get_length");
    checked(e->RegisterObjectMethod("array<T>", "void set_length(uint)",
                                    asMETHODPR(CScriptArray, Resize, (asUINT), void), asCALL_THISCALL),
            "array set_length");
    arrayAliases(e);
    RegisterStdStringUtils(e);
    RegisterScriptDictionary(e);
    RegisterScriptMath(e);
    registerCore(e);
    registerStrings(e);
    registerFiles(e);
    registerAudio(e);
    registerNetwork(e);
    registerMathTypes(e);
    registerSpeech(e);
    registerJoystick(e);
    registerTone(e);
    registerCrypto(e);
    registerHttp(e);
    registerSettings(e);
    registerAssets(e);
    registerAlgorithms(e);
    registerDictionaryCompat(e);
    registerLibrary(e);
    registerUtilities(e);
    runtime.includePaths = {runtime.executable.parent_path() / "include",
                            fs::current_path() / "original/bgt-1.3/app/include"};
}
int compile(Runtime &runtime, const fs::path &path) {
    if (!fs::is_regular_file(path)) {
        std::cerr << "Source does not exist: " << path.string() << '\n';
        return -1;
    }
    CScriptBuilder builder;
    builder.SetIncludeCallback(includeFile, &runtime);
    builder.DefineWord("BGT_NEXT");
    if (builder.StartNewModule(runtime.engine, "main") < 0)
        return -1;
    auto filename = path.generic_u8string();
    std::ifstream input(path, std::ios::binary);
    std::string source((std::istreambuf_iterator<char>(input)), {});
    if (builder.AddSectionFromMemory(reinterpret_cast<const char *>(filename.c_str()), source.data(),
                                     static_cast<asUINT>(source.size())) < 0 ||
        builder.BuildModule() < 0)
        return -1;
    if (!builder.GetModule()->GetFunctionByDecl("void main()") &&
        !builder.GetModule()->GetFunctionByDecl("int main()")) {
        std::cerr << "Script must declare void main() or int main()\n";
        return -1;
    }
    return 0;
}
int execute(Runtime &runtime) {
    auto *module = runtime.engine->GetModule("main");
    auto *function = module->GetFunctionByDecl("void main()");
    if (!function)
        function = module->GetFunctionByDecl("int main()");
    if (!function)
        throw std::runtime_error("No main entry point");
    auto *context = runtime.engine->CreateContext();
    if (context->Prepare(function) < 0) {
        context->Release();
        throw std::runtime_error("Cannot prepare main");
    }
    context->SetLineCallback(asFUNCTION(lineCallback), nullptr, asCALL_CDECL);
    int result;
    if (module->ResetGlobalVars(context) < 0)
        result = asEXECUTION_EXCEPTION;
    else {
        context->Prepare(function);
        result = context->Execute();
    }
    int code = 0;
    if (result == asEXECUTION_FINISHED) {
        if (function->GetReturnTypeId() == asTYPEID_INT32)
            code = static_cast<int>(context->GetReturnDWord());
    } else if (result == asEXECUTION_ABORTED && runtime.requestedExit)
        code = 0;
    else {
        code = 1;
        std::ostringstream text;
        text << "Script "
             << (result == asEXECUTION_ABORTED     ? "timed out"
                 : result == asEXECUTION_EXCEPTION ? context->GetExceptionString()
                                                   : "failed")
             << '\n';
        if (result == asEXECUTION_EXCEPTION) {
            auto *f = context->GetExceptionFunction();
            text << (f ? f->GetDeclaration() : "?") << ":" << context->GetExceptionLineNumber() << '\n';
        }
        std::cerr << text.str();
        if (!runtime.errorOutput.empty()) {
            std::ofstream output(fs::u8path(runtime.errorOutput), std::ios::app);
            output << text.str();
        }
    }
    context->Release();
    return code;
}
void registerCore(asIScriptEngine *e) {
    global(e, "void print(const string &in)", print);
    global(e, "bool assert(bool)", assertion);
    global(e, "void exit()", exitScript);
    global(e, "bool wait(int)", wait);
    global(e, "void garbage_collect()", collect);
    global(e, "bool show_game_window(const string &in)", showWindow);
    global(e, "bool set_game_window_title(const string &in)", setTitle);
    global(e, "bool alert(const string &in,const string &in)", alert);
    global(e, "int question(const string &in,const string &in)", question);
    global(e, "bool hide_game_window()", hideWindow);
    global(e, "bool is_game_window_active()", windowActive);
    global(e, "string get_characters()", getCharacters);
    global(e, "bool key_down(int)", keyDown);
    global(e, "bool key_up(int)", keyUp);
    global(e, "bool key_pressed(int)", keyPressed);
    global(e, "bool key_released(int)", keyReleased);
    global(e, "bool force_key_down(int)", forceDown);
    global(e, "bool force_key_up(int)", forceUp);
    global(e, "bool reset_forced_key(int)", resetForced);
    global(e, "bool reset_all_forced_keys()", resetAllForced);
    global(e, "int[]@ keys_down()", keysDown);
    global(e, "int[]@ keys_up()", keysUp);
    global(e, "int[]@ keys_pressed()", keysPressed);
    global(e, "int[]@ keys_released()", keysReleased);
    global(e, "int get_MOUSE_X() property", mouseX);
    global(e, "int get_MOUSE_Y() property", mouseY);
    global(e, "bool mouse_down(int)", mouseDown);
    global(e, "bool mouse_pressed(int)", mousePressed);
    global(e, "bool mouse_update()", mouseUpdate);
    global(e, "int get_MOUSE_Z() property", mouseZ);
    global(e, "bool install_keyhook()", installKeyhook);
    global(e, "bool uninstall_keyhook()", uninstallKeyhook);
    global(e, "bool clipboard_copy_text(const string &in)", clipboardCopy);
    global(e, "string clipboard_read_text()", clipboardRead);
    global(e, "string read_environment_variable(const string &in)", environment);
    global(e, "string get_DIRECTORY_TEMP() property", tempDirectory);
    global(e, "string get_COMMAND_LINE() property", commandLine);
    global(e, "bool get_SCRIPT_COMPILED() property", scriptCompiled);
    global(e, "int get_SCRIPT_CURRENT_LINE() property", currentLine);
    global(e, "string get_SCRIPT_CURRENT_FILE() property", currentFile);
    global(e, "string get_SCRIPT_CURRENT_FUNCTION() property", currentFunction);
    global(e, "double get_call_stack_size()", stackSize);
    global(e, "string get_call_stack()", callStack);
    global(e, "int get_last_error()", lastError);
    global(e, "string get_last_error_text()", errorText);
    global(e, "bool set_error_output(const string &in)", errorOutput);
    global(e, "long random(long,long)", randomNumber);
    global(e, "string random_get_state()", randomState);
    global(e, "bool random_set_state(const string &in)", randomSetState);
    global(e, "double round(double,int places=0)", rounded);
    global(e, "double absolute(double)", static_cast<double (*)(double)>(std::fabs));
    global(e, "double ceiling(double)", static_cast<double (*)(double)>(std::ceil));
    global(e, "double sine(double)", static_cast<double (*)(double)>(std::sin));
    global(e, "double cosine(double)", static_cast<double (*)(double)>(std::cos));
    global(e, "double tangent(double)", static_cast<double (*)(double)>(std::tan));
    global(e, "double arc_sine(double)", static_cast<double (*)(double)>(std::asin));
    global(e, "double arc_cosine(double)", static_cast<double (*)(double)>(std::acos));
    global(e, "double arc_tangent(double)", static_cast<double (*)(double)>(std::atan));
    global(e, "double square_root(double)", static_cast<double (*)(double)>(std::sqrt));
    global(e, "double power(double,double)", static_cast<double (*)(double, double)>(std::pow));
    global(e, "double exponent(double)", static_cast<double (*)(double)>(std::exp));
    checked(e->RegisterGlobalProperty("const double BGT_VERSION", &version), "BGT_VERSION");
    constants.clear();
#define BGT_KEY(name, value) constants.emplace(name, value);
#include "keyboard_constants.inc"
#undef BGT_KEY
    constants.emplace("SCREEN_READER_JAWS", 1);
    constants.emplace("SCREEN_READER_WINDOW_EYES", 2);
    constants.emplace("SCREEN_READER_NVDA", 4);
    constants.emplace("SCREEN_READER_SYSTEM_ACCESS", 3);
    constants.emplace("JAWS", 1);
    constants.emplace("WINDOW_EYES", 2);
    constants.emplace("SYSTEM_ACCESS", 3);
    constants.emplace("NVDA", 4);
    constants.emplace("BGT_REVISION", 2);
    for (auto &[name, value] : constants)
        checked(e->RegisterGlobalProperty(("const int " + name).c_str(), &value), name);
    checked(e->RegisterObjectType("timer", 0, asOBJ_REF), "timer");
    checked(e->RegisterObjectBehaviour("timer", asBEHAVE_FACTORY, "timer@ f()", asFUNCTION(newTimer),
                                       asCALL_CDECL),
            "timer factory");
    checked(e->RegisterObjectBehaviour("timer", asBEHAVE_ADDREF, "void f()", asMETHOD(Timer, addRef),
                                       asCALL_THISCALL),
            "timer addref");
    checked(e->RegisterObjectBehaviour("timer", asBEHAVE_RELEASE, "void f()", asMETHOD(Timer, release),
                                       asCALL_THISCALL),
            "timer release");
    checked(e->RegisterObjectMethod("timer", "double get_elapsed() const property", asMETHOD(Timer, elapsed),
                                    asCALL_THISCALL),
            "timer elapsed");
    checked(
        e->RegisterObjectMethod("timer", "bool restart() const", asMETHOD(Timer, restart), asCALL_THISCALL),
        "timer restart");
    checked(
        e->RegisterObjectMethod("timer", "bool force(double) const", asMETHOD(Timer, force), asCALL_THISCALL),
        "timer force");
    checked(e->RegisterObjectMethod("timer", "bool pause() const", asMETHOD(Timer, pause), asCALL_THISCALL),
            "timer pause");
    checked(e->RegisterObjectMethod("timer", "bool resume() const", asMETHOD(Timer, resume), asCALL_THISCALL),
            "timer resume");
    checked(e->RegisterObjectMethod("timer", "bool get_running() const property", asMETHOD(Timer, running),
                                    asCALL_THISCALL),
            "timer running");
}
} // namespace bgt
