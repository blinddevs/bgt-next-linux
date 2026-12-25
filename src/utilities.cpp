#include "runtime.hpp"
#ifndef _WIN32
#include <sys/stat.h>
#include <unistd.h>
#include <cstdio>
#include <iostream>
#endif
#include <windows.h>
#include <array>
#include <bcrypt.h>
#include <cstring>
#include <ctime>
#include <fstream>
#include <intrin.h>
#include <map>
#include <memory>
#include <shlobj.h>
#include <winioctl.h>

namespace bgt {
namespace {
bool profiling = false;
std::map<std::string, std::pair<std::uint64_t, std::uint64_t>> measurements;
std::string previousFunction;
std::chrono::steady_clock::time_point previousTime;
bool startProfile() {
    measurements.clear();
    previousFunction.clear();
    previousTime = std::chrono::steady_clock::now();
    profiling = true;
    return true;
}
bool stopProfile() {
    if (profiling && !previousFunction.empty())
        measurements[previousFunction].second += std::chrono::duration_cast<std::chrono::nanoseconds>(
                                                     std::chrono::steady_clock::now() - previousTime)
                                                     .count();
    profiling = false;
    return true;
}
bool generateProfile(const std::string &filename) {
    std::ofstream output(fs::u8path(filename));
    if (!output)
        return false;
    output << "BGT Next profile: wall time sampled at script line "
              "boundaries\nfunction\tline_samples\twall_nanoseconds\n";
    for (const auto &[name, value] : measurements)
        output << name << '\t' << value.first << '\t' << value.second << '\n';
    return static_cast<bool>(output);
}
bool admin() {
    SID_IDENTIFIER_AUTHORITY authority = SECURITY_NT_AUTHORITY;
    PSID group = nullptr;
    BOOL member = false;
    if (AllocateAndInitializeSid(&authority, 2, SECURITY_BUILTIN_DOMAIN_RID, DOMAIN_ALIAS_RID_ADMINS, 0, 0, 0,
                                 0, 0, 0, &group)) {
        CheckTokenMembership(nullptr, group, &member);
        FreeSid(group);
    }
    return member != false;
}
std::string specialDirectory(int folder) {
    wchar_t name[MAX_PATH]{};
    return SUCCEEDED(SHGetFolderPathW(nullptr, folder, nullptr, SHGFP_TYPE_CURRENT, name)) ? utf8(name)
                                                                                           : std::string{};
}
std::string appdata() {
    return specialDirectory(CSIDL_APPDATA);
}
std::string commonAppdata() {
    return specialDirectory(CSIDL_COMMON_APPDATA);
}
std::string localAppdata() {
    return specialDirectory(CSIDL_LOCAL_APPDATA);
}
std::string desktop() {
    return specialDirectory(CSIDL_DESKTOPDIRECTORY);
}
std::string documents() {
    return specialDirectory(CSIDL_PERSONAL);
}
std::string executable() {
    auto value = active->executable.u8string();
    return std::string(reinterpret_cast<const char *>(value.data()), value.size());
}
asUINT runningMilliseconds() {
    return GetTickCount();
}
int timestamp() {
    return static_cast<int>(std::time(nullptr));
}
bool runProcess(const std::string &program, const std::string &arguments, bool wait, bool background) {
    auto name = wide(program);
    if (name.find_first_of(L"/\\") == std::wstring::npos) {
        auto size = SearchPathW(nullptr, name.c_str(), L".exe", 0, nullptr, nullptr);
        if (size) {
            std::wstring resolved(size, L'\0');
            auto count = SearchPathW(nullptr, name.c_str(), L".exe", size, resolved.data(), nullptr);
            if (count && count < size) {
                resolved.resize(count);
                name = std::move(resolved);
            }
        }
    }
    auto command = L"\"" + name + L"\" " + wide(arguments);
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    startup.dwFlags = STARTF_USESHOWWINDOW;
    startup.wShowWindow = background ? SW_HIDE : SW_SHOWNORMAL;
    PROCESS_INFORMATION child{};
    if (!CreateProcessW(name.c_str(), command.data(), nullptr, nullptr, false,
                        background ? CREATE_NO_WINDOW : 0, nullptr, nullptr, &startup, &child)) {
        setError(GetLastError(), "Cannot start process");
        return false;
    }
    CloseHandle(child.hThread);
    bool result = true;
    if (wait)
        while (WaitForSingleObject(child.hProcess, 10) == WAIT_TIMEOUT) {
            pumpMessages();
            if (active->hasDeadline && std::chrono::steady_clock::now() >= active->deadline) {
                asGetActiveContext()->Abort();
                result = false;
                break;
            }
        }
    CloseHandle(child.hProcess);
    return result;
}
std::string computerId(const std::string &application, bool hardwareOnly) {
    if (application.empty())
        return {};
    auto disk = CreateFileW(L"\\\\.\\PhysicalDrive0", 0, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                            OPEN_EXISTING, 0, nullptr);
    if (disk == INVALID_HANDLE_VALUE)
        return {};
    DISK_GEOMETRY geometry{};
    DWORD returned = 0;
    auto valid = DeviceIoControl(disk, IOCTL_DISK_GET_DRIVE_GEOMETRY, nullptr, 0, &geometry, sizeof(geometry),
                                 &returned, nullptr);
    CloseHandle(disk);
    if (!valid)
        return {};
    std::uint64_t cylinders = geometry.Cylinders.QuadPart, total = cylinders * geometry.TracksPerCylinder *
                                                                   geometry.SectorsPerTrack *
                                                                   geometry.BytesPerSector;
    std::string preimage = std::to_string(static_cast<std::int64_t>(total)) +
                           std::to_string(static_cast<std::uint32_t>(cylinders)) +
                           std::to_string(static_cast<std::uint32_t>(cylinders >> 32)) +
                           std::to_string(geometry.TracksPerCylinder) +
                           std::to_string(geometry.SectorsPerTrack);
    DWORD serial = 0;
    GetVolumeInformationW(L"C:\\", nullptr, 0, &serial, nullptr, nullptr, nullptr, 0);
    preimage += hardwareOnly ? " " : serial ? std::to_string(serial) : "";
    preimage += application;
    int registers[4]{};
    __cpuid(registers, 1);
    preimage += std::to_string(static_cast<std::uint32_t>(registers[0])) +
                std::to_string(static_cast<std::uint32_t>(registers[3]));
    MEMORYSTATUSEX memory{};
    memory.dwLength = sizeof(memory);
    GlobalMemoryStatusEx(&memory);
    preimage += std::to_string(static_cast<std::int64_t>(memory.ullTotalPhys));
    BCRYPT_ALG_HANDLE provider = nullptr;
    if (BCryptOpenAlgorithmProvider(&provider, BCRYPT_SHA1_ALGORITHM, nullptr, 0) < 0)
        return {};
    std::string digest(20, '\0');
    auto status =
        BCryptHash(provider, nullptr, 0, reinterpret_cast<PUCHAR>(preimage.data()),
                   static_cast<ULONG>(preimage.size()), reinterpret_cast<PUCHAR>(digest.data()), 20);
    BCryptCloseAlgorithmProvider(provider, 0);
    if (status < 0)
        return {};
    for (size_t i = 0; i < digest.size(); i += 4)
        std::reverse(digest.begin() + i, digest.begin() + i + 4);
    std::uint32_t seed = 0x7fff;
    for (size_t i = 0; i < digest.size(); ++i) {
        seed *= static_cast<std::int32_t>(static_cast<signed char>(digest[i]));
        if (i == 4)
            seed -= static_cast<std::int32_t>(static_cast<signed char>(digest[1]));
    }
    auto output = base64EncodeValue(digest);
    while (!output.empty() && output.back() == '=')
        output.pop_back();
    auto next = [&]() {
        seed = seed * 214013 + 2531011;
        return (seed >> 16) & 0x7fff;
    };
    for (int i = 0; i < 13; ++i)
        next();
    for (size_t i = 0; i < output.size(); ++i)
        if (next() % 10 + 1 > 6)
            std::swap(output[i], output[0]);
    return output;
}
std::string fromPointer(asQWORD pointer, asUINT size) {
    if (!pointer)
        return {};
    MEMORY_BASIC_INFORMATION region{};
    auto *value = reinterpret_cast<const char *>(pointer);
    if (!VirtualQuery(value, &region, sizeof(region)) || region.State != MEM_COMMIT ||
        region.Protect & (PAGE_GUARD | PAGE_NOACCESS)) {
        setError(-1, "Invalid memory pointer");
        return {};
    }
    auto available = region.RegionSize - (reinterpret_cast<std::uintptr_t>(value) -
                                          reinterpret_cast<std::uintptr_t>(region.BaseAddress));
    if (size > available || size > 256 * 1024 * 1024) {
        setError(-1, "Pointer read exceeds readable region");
        return {};
    }
    if (!size)
        size = static_cast<asUINT>(strnlen_s(value, std::min<size_t>(available, 256 * 1024 * 1024)));
    return std::string(value, size);
}
#ifdef _WIN32
struct Prompt {
    std::wstring message, text;
    HWND edit = nullptr;
    bool done = false, accepted = false;
};
LRESULT CALLBACK promptProcedure(HWND window, UINT message, WPARAM first, LPARAM second) {
    auto *state = reinterpret_cast<Prompt *>(GetWindowLongPtrW(window, GWLP_USERDATA));
    if (message == WM_NCCREATE) {
        state = static_cast<Prompt *>(reinterpret_cast<CREATESTRUCTW *>(second)->lpCreateParams);
        SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(state));
    }
    if (message == WM_CREATE && state) {
        auto instance = GetModuleHandleW(nullptr);
        CreateWindowExW(0, L"STATIC", state->message.c_str(), WS_CHILD | WS_VISIBLE, 15, 15, 450, 50, window,
                        nullptr, instance, nullptr);
        state->edit = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", state->text.c_str(),
                                      WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL, 15, 70, 450, 28,
                                      window, reinterpret_cast<HMENU>(100), instance, nullptr);
        CreateWindowExW(0, L"BUTTON", L"OK", WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_DEFPUSHBUTTON, 275, 115,
                        90, 30, window, reinterpret_cast<HMENU>(IDOK), instance, nullptr);
        CreateWindowExW(0, L"BUTTON", L"Cancel", WS_CHILD | WS_VISIBLE | WS_TABSTOP, 375, 115, 90, 30, window,
                        reinterpret_cast<HMENU>(IDCANCEL), instance, nullptr);
        return 0;
    }
    if (message == WM_COMMAND && state && (LOWORD(first) == IDOK || LOWORD(first) == IDCANCEL)) {
        state->accepted = LOWORD(first) == IDOK;
        if (state->accepted) {
            int size = GetWindowTextLengthW(state->edit);
            state->text.resize(static_cast<size_t>(size) + 1);
            GetWindowTextW(state->edit, state->text.data(), size + 1);
            state->text.resize(size);
        }
        state->done = true;
        return 0;
    }
    if (message == WM_CLOSE && state) {
        state->done = true;
        return 0;
    }
    return DefWindowProcW(window, message, first, second);
}
std::string inputBox(const std::string &title, const std::string &message, const std::string &initial) {
    Prompt state{wide(message), wide(initial)};
    WNDCLASSW type{};
    type.lpfnWndProc = promptProcedure;
    type.hInstance = GetModuleHandleW(nullptr);
    type.lpszClassName = L"BgtNextInputPrompt";
    type.hCursor = LoadCursor(nullptr, IDC_ARROW);
    type.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_BTNFACE + 1);
    RegisterClassW(&type);
    auto owner = static_cast<HWND>(gameWindowHandle());
    auto window = CreateWindowExW(WS_EX_DLGMODALFRAME, type.lpszClassName, wide(title).c_str(),
                                  WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU, CW_USEDEFAULT, CW_USEDEFAULT, 500,
                                  200, owner, nullptr, type.hInstance, &state);
    if (!window)
        return {};
    if (owner)
        EnableWindow(owner, false);
    ShowWindow(window, SW_SHOW);
    SetFocus(state.edit);
    SendMessageW(state.edit, EM_SETSEL, 0, -1);
    MSG event{};
    while (!state.done) {
        if (PeekMessageW(&event, nullptr, 0, 0, PM_REMOVE)) {
            if (event.message == WM_KEYDOWN && event.wParam == VK_ESCAPE) {
                state.done = true;
                break;
            }
            if (event.message == WM_KEYDOWN && event.wParam == VK_RETURN) {
                SendMessageW(window, WM_COMMAND, IDOK, 0);
                continue;
            }
            if (!IsDialogMessageW(window, &event)) {
                TranslateMessage(&event);
                DispatchMessageW(&event);
            }
        } else
            Sleep(1);
        if (active->hasDeadline && std::chrono::steady_clock::now() >= active->deadline) {
            asGetActiveContext()->Abort();
            break;
        }
    }
    DestroyWindow(window);
    if (owner) {
        EnableWindow(owner, true);
        SetForegroundWindow(owner);
    }
    return state.accepted ? utf8(state.text) : std::string{};
}
#else
namespace {
bool onPath(const char *name) {
    const char *environment = std::getenv("PATH");
    std::string list = environment ? environment : "/usr/local/bin:/usr/bin:/bin";
    std::string current;
    for (char c : list + ":") {
        if (c == ':') {
            if (!current.empty() && ::access((current + "/" + name).c_str(), X_OK) == 0)
                return true;
            current.clear();
        } else {
            current.push_back(c);
        }
    }
    return false;
}
std::string quoted(const std::string &text) {
    std::string result = "'";
    for (char c : text) {
        if (c == 0x27)
            result += "'\\''";
        else
            result.push_back(c);
    }
    result += "'";
    return result;
}
} // namespace

std::string inputBox(const std::string &title, const std::string &message, const std::string &initial) {
    // zenity is a GTK dialog, so Orca reads it: a blind user gets the same thing a
    // Windows user gets from BGT's edit control.
    if (std::getenv("DISPLAY") && onPath("zenity")) {
        auto command = "zenity --entry --title=" + quoted(title) + " --text=" + quoted(message) +
                       " --entry-text=" + quoted(initial);
        if (FILE *pipe = ::popen(command.c_str(), "r")) {
            std::string answer;
            char buffer[512];
            while (std::fgets(buffer, sizeof buffer, pipe))
                answer += buffer;
            auto status = ::pclose(pipe);
            while (!answer.empty() && (answer.back() == '\n' || answer.back() == '\r'))
                answer.pop_back();
            if (status == 0)
                return answer;
            setError(-1, "input_box cancelled");
            return {};
        }
    }
    // No display or no zenity: ask in the terminal. A game started from a desktop
    // has stdin on /dev/null, where the read fails at once, so this reports the
    // error instead of blocking.
    struct stat info {};
    if (::fstat(STDIN_FILENO, &info) == 0) {
        std::fprintf(stderr, "%s\n%s", message.c_str(), initial.empty() ? "" : (initial + " ").c_str());
        std::fflush(stderr);
        std::string line;
        char buffer[1024];
        while (line.empty()) {
            auto got = ::read(STDIN_FILENO, buffer, sizeof buffer);
            if (got <= 0)
                break;
            line.append(buffer, static_cast<std::size_t>(got));
        }
        while (!line.empty() && (line.back() == '\n' || line.back() == '\r'))
            line.pop_back();
        if (!line.empty() || !initial.empty())
            return line;
    }
    setError(-1, "input_box is not available on this platform");
    return {};
}
#endif
} // namespace
void profileLine(asIScriptContext *context) {
    if (!profiling)
        return;
    auto now = std::chrono::steady_clock::now();
    if (!previousFunction.empty())
        measurements[previousFunction].second +=
            std::chrono::duration_cast<std::chrono::nanoseconds>(now - previousTime).count();
    auto *function = context->GetFunction();
    previousFunction = function ? function->GetDeclaration() : "?";
    ++measurements[previousFunction].first;
    previousTime = now;
}
void shutdownUtilities() {
    profiling = false;
    measurements.clear();
}
void registerUtilities(asIScriptEngine *e) {
    global(e, "bool start_profiling()", startProfile);
    global(e, "bool stop_profiling()", stopProfile);
    global(e, "bool generate_profile(const string &in)", generateProfile);
    global(e, "bool is_admin()", admin);
    global(e, "string input_box(const string &in,const string &in,const string &in initial=\"\")", inputBox);
    global(e, "string get_DIRECTORY_APPDATA() property", appdata);
    global(e, "string get_DIRECTORY_COMMON_APPDATA() property", commonAppdata);
    global(e, "string get_DIRECTORY_LOCAL_APPDATA() property", localAppdata);
    global(e, "string get_DIRECTORY_DESKTOP() property", desktop);
    global(e, "string get_DIRECTORY_DESKTOP_VIRTUAL() property", desktop);
    global(e, "string get_DIRECTORY_MY_DOCUMENTS() property", documents);
    global(e, "string get_SCRIPT_EXECUTABLE() property", executable);
    global(e, "uint get_TIME_SYSTEM_RUNNING_MILLISECONDS() property", runningMilliseconds);
    global(e, "int get_TIME_STAMP() property", timestamp);
    global(e,
           "bool run(const string &in,const string &in,bool wait_for_completion=false,bool background=false)",
           runProcess);
    global(e, "string generate_computer_id(const string &in,bool hardware_only=false)", computerId);
    global(e, "string string_create_from_pointer(uint64,uint size=0)", fromPointer);
}
} // namespace bgt
