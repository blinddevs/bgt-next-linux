// POSIX implementation of the Win32 subset declared in src/posix/windows.h.
// The window, keyboard and mouse parts live in x11_posix.cpp.
#include "windows.h"

#include <dirent.h>
#include <dlfcn.h>
#include <sys/wait.h>
#include <fcntl.h>
#include <pthread.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/types.h>
#include <unistd.h>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <fstream>
#include <map>
#include <mutex>
#include <string>
#include <atomic>
#include <csignal>
#include <mutex>
#include <set>
#include <sys/wait.h>
#include <thread>
#include <vector>

namespace {

thread_local DWORD lastError = 0;

// Children nobody waits for. A signal handler may only set a flag; the set of
// pids and the waitpid calls are touched from ordinary code.
std::mutex childMutex;
std::set<pid_t> detachedChildren;
volatile std::sig_atomic_t childExited = 0;

void bgtChildExited(int) {
    // Async-signal-safe: a plain store to a sig_atomic_t.
    childExited = 1;
}

void installChildHandler() {
    static std::once_flag once;
    std::call_once(once, [] {
        struct sigaction action {};
        action.sa_handler = bgtChildExited;
        action.sa_flags = SA_NOCLDSTOP | SA_RESTART;
        sigemptyset(&action.sa_mask);
        sigaction(SIGCHLD, &action, nullptr);
    });
}

void detachChild(pid_t pid) {
    installChildHandler();
    std::lock_guard<std::mutex> lock(childMutex);
    detachedChildren.insert(pid);
}

void adoptChild(pid_t pid) {
    std::lock_guard<std::mutex> lock(childMutex);
    detachedChildren.erase(pid);
}

std::string narrow(const wchar_t *text, std::size_t length) {
    std::string result;
    for (std::size_t i = 0; i < length; ++i) {
        unsigned int c = static_cast<unsigned int>(text[i]);
        if (c < 0x80) {
            result.push_back(static_cast<char>(c));
        } else if (c < 0x800) {
            result.push_back(static_cast<char>(0xC0 | (c >> 6)));
            result.push_back(static_cast<char>(0x80 | (c & 0x3F)));
        } else if (c < 0x10000) {
            result.push_back(static_cast<char>(0xE0 | (c >> 12)));
            result.push_back(static_cast<char>(0x80 | ((c >> 6) & 0x3F)));
            result.push_back(static_cast<char>(0x80 | (c & 0x3F)));
        } else {
            result.push_back(static_cast<char>(0xF0 | (c >> 18)));
            result.push_back(static_cast<char>(0x80 | ((c >> 12) & 0x3F)));
            result.push_back(static_cast<char>(0x80 | ((c >> 6) & 0x3F)));
            result.push_back(static_cast<char>(0x80 | (c & 0x3F)));
        }
    }
    return result;
}

std::wstring widen(const char *text, std::size_t length) {
    std::wstring result;
    for (std::size_t i = 0; i < length;) {
        unsigned char c = static_cast<unsigned char>(text[i]);
        unsigned int code = 0;
        int extra = 0;
        if (c < 0x80) {
            code = c;
        } else if ((c & 0xE0) == 0xC0) {
            code = c & 0x1F;
            extra = 1;
        } else if ((c & 0xF0) == 0xE0) {
            code = c & 0x0F;
            extra = 2;
        } else if ((c & 0xF8) == 0xF0) {
            code = c & 0x07;
            extra = 3;
        } else {
            code = 0xFFFD;
        }
        ++i;
        for (int j = 0; j < extra && i < length; ++j, ++i)
            code = (code << 6) | (static_cast<unsigned char>(text[i]) & 0x3F);
        result.push_back(static_cast<wchar_t>(code));
    }
    return result;
}

std::string narrowString(const wchar_t *text) {
    return text ? narrow(text, std::wcslen(text)) : std::string{};
}

std::wstring widenString(const std::string &text) { return widen(text.data(), text.size()); }

// --------------------------------------------------------------- registry
// BGT's settings object is the Windows registry. On POSIX it is a small
// directory tree under $XDG_CONFIG_HOME/bgt-next/registry, one file per value.
std::string registryRoot() {
    const char *base = std::getenv("XDG_CONFIG_HOME");
    std::string root = base && *base ? std::string(base) : std::string(std::getenv("HOME") ? std::getenv("HOME") : "/tmp") + "/.config";
    return root + "/bgt-next/registry";
}

std::string registryPath(HKEY root, const std::string &sub) {
    const char *prefix = root == HKEY_LOCAL_MACHINE ? "machine/" : "user/";
    return registryRoot() + "/" + prefix + sub;
}

bool makeDirectories(const std::string &path) {
    std::string current;
    for (char c : path) {
        current.push_back(c);
        if (c == '/' && current.size() > 1)
            ::mkdir(current.c_str(), 0755);
    }
    ::mkdir(path.c_str(), 0755);
    struct stat info{};
    return ::stat(path.c_str(), &info) == 0 && S_ISDIR(info.st_mode);
}

std::string sanitize(const std::string &name) {
    std::string result;
    for (char c : name)
        result.push_back(c == '/' || c == '\\' ? '%' : c);
    return result;
}

struct KeyHandle {
    std::string path;
};

// ------------------------------------------------------------------ files
struct FileHandle {
    int fd = -1;
    // A process handle is a FileHandle with no descriptor and a pid, so that
    // CloseHandle can delete it safely instead of treating a pid as a pointer.
    int pid = -1;
};

std::string errnoToWin32(int value) {
    switch (value) {
    case ENOENT:
        return "file not found";
    case EACCES:
        return "access denied";
    default:
        return std::strerror(value);
    }
}

} // namespace

extern "C" {

DWORD GetLastError() { return lastError; }
void SetLastError(DWORD value) { lastError = value; }

void Sleep(DWORD milliseconds) { std::this_thread::sleep_for(std::chrono::milliseconds(milliseconds)); }

DWORD GetTickCount() {
    using namespace std::chrono;
    static const auto start = steady_clock::now();
    return static_cast<DWORD>(duration_cast<milliseconds>(steady_clock::now() - start).count());
}

void GetLocalTime(SYSTEMTIME *value) {
    if (!value)
        return;
    std::time_t now = std::time(nullptr);
    std::tm parts{};
    localtime_r(&now, &parts);
    value->wYear = static_cast<WORD>(parts.tm_year + 1900);
    value->wMonth = static_cast<WORD>(parts.tm_mon + 1);
    value->wDayOfWeek = static_cast<WORD>(parts.tm_wday);
    value->wDay = static_cast<WORD>(parts.tm_mday);
    value->wHour = static_cast<WORD>(parts.tm_hour);
    value->wMinute = static_cast<WORD>(parts.tm_min);
    value->wSecond = static_cast<WORD>(parts.tm_sec);
    value->wMilliseconds = 0;
}

DWORD GetCurrentProcessId() { return static_cast<DWORD>(::getpid()); }

int MultiByteToWideChar(UINT codePage, DWORD flags, LPCSTR text, int size, LPWSTR out, int outSize) {
    (void)codePage;
    (void)flags;
    if (!text)
        return 0;
    auto length = size < 0 ? static_cast<int>(std::strlen(text)) : size;
    auto converted = widen(text, static_cast<std::size_t>(length));
    if (!out || outSize <= 0)
        return static_cast<int>(converted.size());
    auto count = std::min<std::size_t>(converted.size(), static_cast<std::size_t>(outSize));
    std::memcpy(out, converted.data(), count * sizeof(wchar_t));
    return static_cast<int>(count);
}

int WideCharToMultiByte(UINT codePage, DWORD flags, LPCWSTR text, int size, LPSTR out, int outSize, LPCSTR defaultChar,
                        BOOL *usedDefault) {
    (void)codePage;
    (void)flags;
    (void)defaultChar;
    if (usedDefault)
        *usedDefault = FALSE;
    if (!text)
        return 0;
    auto length = size < 0 ? static_cast<int>(std::wcslen(text)) : size;
    auto converted = narrow(text, static_cast<std::size_t>(length));
    if (!out || outSize <= 0)
        return static_cast<int>(converted.size());
    auto count = std::min<std::size_t>(converted.size(), static_cast<std::size_t>(outSize));
    std::memcpy(out, converted.data(), count);
    return static_cast<int>(count);
}

// --------------------------------------------------------------- modules
HMODULE GetModuleHandleW(LPCWSTR name) {
    if (!name)
        return reinterpret_cast<HMODULE>(1);
    return nullptr;
}

HMODULE LoadLibraryExW(LPCWSTR name, HANDLE file, DWORD flags) {
    (void)file;
    (void)flags;
    auto path = narrowString(name);
    void *handle = ::dlopen(path.c_str(), RTLD_NOW | RTLD_LOCAL);
    if (!handle && path.find('/') == std::string::npos)
        handle = ::dlopen(("./" + path).c_str(), RTLD_NOW | RTLD_LOCAL);
    if (!handle)
        SetLastError(ERROR_FILE_NOT_FOUND);
    return handle;
}

FARPROC GetProcAddress(HMODULE module, LPCSTR name) {
    if (!module || !name)
        return nullptr;
    return reinterpret_cast<FARPROC>(::dlsym(module, name));
}

BOOL FreeLibrary(HMODULE module) { return module ? (::dlclose(module) == 0 ? TRUE : FALSE) : FALSE; }

DWORD GetModuleFileNameW(HMODULE module, LPWSTR buffer, DWORD size) {
    (void)module;
    if (!buffer || !size)
        return 0;
    char path[4096];
    auto length = ::readlink("/proc/self/exe", path, sizeof(path) - 1);
    if (length <= 0)
        return 0;
    path[length] = '\0';
    auto converted = widen(path, static_cast<std::size_t>(length));
    auto count = std::min<std::size_t>(converted.size(), size - 1);
    std::memcpy(buffer, converted.data(), count * sizeof(wchar_t));
    buffer[count] = 0;
    return static_cast<DWORD>(count);
}

DWORD GetEnvironmentVariableW(LPCWSTR name, LPWSTR buffer, DWORD size) {
    auto key = narrowString(name);
    auto *value = std::getenv(key.c_str());
    if (!value)
        return 0;
    auto converted = widenString(value);
    if (!buffer || size == 0)
        return static_cast<DWORD>(converted.size() + 1);
    auto count = std::min<std::size_t>(converted.size(), size - 1);
    std::memcpy(buffer, converted.data(), count * sizeof(wchar_t));
    buffer[count] = 0;
    return static_cast<DWORD>(count);
}

DWORD GetTempPathW(DWORD size, LPWSTR buffer) {
    const char *value = std::getenv("TMPDIR");
    std::string path = value && *value ? value : "/tmp";
    if (path.empty() || path.back() != '/')
        path.push_back('/');
    auto converted = widenString(path);
    if (!buffer || size < converted.size() + 1)
        return static_cast<DWORD>(converted.size() + 1);
    std::memcpy(buffer, converted.c_str(), (converted.size() + 1) * sizeof(wchar_t));
    return static_cast<DWORD>(converted.size());
}

BOOL GetVolumeInformationW(LPCWSTR root, LPWSTR volume, DWORD volumeSize, DWORD *serial, DWORD *maxLength,
                           DWORD *flags, LPWSTR fileSystem, DWORD fileSystemSize) {
    (void)root;
    if (volume && volumeSize) {
        volume[0] = 0;
    }
    if (serial) {
        static DWORD value = 0x4254474E;
        *serial = value;
    }
    if (maxLength)
        *maxLength = 255;
    if (flags)
        *flags = 0;
    if (fileSystem && fileSystemSize) {
        const wchar_t *name = L"ext4";
        auto count = std::min<std::size_t>(4, fileSystemSize - 1);
        std::memcpy(fileSystem, name, count * sizeof(wchar_t));
        fileSystem[count] = 0;
    }
    return TRUE;
}

BOOL GlobalMemoryStatusEx(MEMORYSTATUSEX *status) {
    if (!status)
        return FALSE;
    status->dwMemoryLoad = 50;
    auto readValue = [](const char *key, unsigned long long fallback) {
        std::ifstream file("/proc/meminfo");
        std::string line;
        while (std::getline(file, line)) {
            if (line.rfind(key, 0) == 0) {
                auto value = std::strtoull(line.c_str() + std::strlen(key), nullptr, 10);
                return static_cast<unsigned long long>(value) * 1024ull;
            }
        }
        return fallback;
    };
    status->ullTotalPhys = readValue("MemTotal:", 8ull << 30);
    status->ullAvailPhys = readValue("MemAvailable:", 4ull << 30);
    status->ullTotalPageFile = status->ullTotalPhys;
    status->ullAvailPageFile = status->ullAvailPhys;
    status->ullTotalVirtual = status->ullTotalPhys;
    status->ullAvailVirtual = status->ullAvailPhys;
    status->ullAvailExtendedVirtual = 0;
    return TRUE;
}

BOOL DeviceIoControl(HANDLE device, DWORD code, LPVOID inBuffer, DWORD inSize, LPVOID outBuffer, DWORD outSize,
                     DWORD *returned, OVERLAPPED *overlapped) {
    (void)device;
    if (code == IOCTL_DISK_GET_DRIVE_GEOMETRY && outBuffer && outSize >= sizeof(DISK_GEOMETRY)) {
        struct statvfs info{};
        auto *geometry = static_cast<DISK_GEOMETRY *>(outBuffer);
        std::memset(geometry, 0, sizeof(*geometry));
        if (::statvfs("/", &info) == 0) {
            unsigned long long total = static_cast<unsigned long long>(info.f_blocks) * info.f_frsize;
            unsigned long long sectors = total / 512ull;
            geometry->BytesPerSector = 512;
            geometry->SectorsPerTrack = 63;
            geometry->TracksPerCylinder = 255;
            auto perCylinder = 512ull * 63ull * 255ull;
            geometry->Cylinders.QuadPart = static_cast<long long>(sectors / (63ull * 255ull));
            (void)perCylinder;
        }
        if (returned)
            *returned = sizeof(*geometry);
        return TRUE;
    }
    (void)inBuffer;
    (void)inSize;
    (void)outBuffer;
    (void)outSize;
    (void)overlapped;
    if (returned)
        *returned = 0;
    SetLastError(ERROR_INVALID_PARAMETER);
    return FALSE;
}

SIZE_T VirtualQuery(LPCVOID address, MEMORY_BASIC_INFORMATION *information, SIZE_T size) {
    (void)address;
    if (!information || size < sizeof(*information))
        return 0;
    std::memset(information, 0, sizeof(*information));
    information->State = MEM_COMMIT;
    information->Protect = PAGE_READWRITE;
    information->RegionSize = 4096;
    return sizeof(*information);
}

BOOL MoveFileExW(LPCWSTR from, LPCWSTR to, DWORD flags) {
    (void)flags;
    auto source = narrowString(from), destination = narrowString(to);
    if (::rename(source.c_str(), destination.c_str()) == 0)
        return TRUE;
    SetLastError(ERROR_ACCESS_DENIED);
    return FALSE;
}

BOOL DeleteFileW(LPCWSTR path) {
    if (::unlink(narrowString(path).c_str()) == 0)
        return TRUE;
    SetLastError(ERROR_FILE_NOT_FOUND);
    return FALSE;
}

BOOL CreateDirectoryW(LPCWSTR path, SECURITY_ATTRIBUTES *attributes) {
    (void)attributes;
    return ::mkdir(narrowString(path).c_str(), 0755) == 0 ? TRUE : FALSE;
}

BOOL RemoveDirectoryW(LPCWSTR path) { return ::rmdir(narrowString(path).c_str()) == 0 ? TRUE : FALSE; }

BOOL SHGetFolderPathW(HWND owner, int folder, HANDLE token, DWORD flags, LPWSTR path) {
    (void)owner;
    (void)token;
    (void)flags;
    const char *home = std::getenv("HOME");
    std::string value = home ? home : "/tmp";
    switch (folder) {
    case CSIDL_APPDATA:
    case CSIDL_LOCAL_APPDATA:
        if (const char *config = std::getenv("XDG_CONFIG_HOME"))
            value = config;
        else
            value += "/.config";
        break;
    case CSIDL_COMMON_APPDATA:
        value = "/usr/local/share";
        break;
    case CSIDL_PERSONAL:
    case CSIDL_DESKTOPDIRECTORY:
        value += "/Documents";
        break;
    default:
        break;
    }
    auto converted = widenString(value);
    std::memcpy(path, converted.c_str(), (converted.size() + 1) * sizeof(wchar_t));
    return TRUE;
}

// ------------------------------------------------- handles and processes
BOOL CloseHandle(HANDLE handle) {
    if (!handle || handle == INVALID_HANDLE_VALUE)
        return FALSE;
    auto *file = static_cast<FileHandle *>(handle);
    if (file->fd >= 0)
        ::close(file->fd);
    delete file;
    return TRUE;
}

HANDLE CreateMutexW(SECURITY_ATTRIBUTES *attributes, BOOL initial, LPCWSTR name) {
    (void)attributes;
    (void)initial;
    auto key = "/tmp/bgt-next-mutex-" + std::to_string(std::hash<std::string>{}(narrowString(name)));
    auto fd = ::open(key.c_str(), O_CREAT | O_EXCL | O_RDWR, 0600);
    auto *handle = new FileHandle;
    if (fd < 0) {
        handle->fd = ::open(key.c_str(), O_RDWR);
        SetLastError(ERROR_ALREADY_EXISTS);
        return handle;
    }
    handle->fd = fd;
    SetLastError(ERROR_SUCCESS);
    return handle;
}

BOOL CreateProcessW(LPCWSTR application, LPWSTR commandLine, SECURITY_ATTRIBUTES *processAttributes,
                    SECURITY_ATTRIBUTES *threadAttributes, BOOL inherit, DWORD flags, LPVOID environment,
                    LPCWSTR directory, STARTUPINFOW *startup, PROCESS_INFORMATION *process) {
    (void)processAttributes;
    (void)threadAttributes;
    (void)inherit;
    (void)flags;
    (void)environment;
    (void)startup;
    auto command = application ? narrowString(application) : std::string{};
    if (commandLine)
        command = narrowString(commandLine);
    if (command.empty())
        return FALSE;
    std::string line = command;
    if (directory) {
        auto where = narrowString(directory);
        if (!where.empty())
            line = "cd '" + where + "' && " + line;
    }
    auto pid = ::fork();
    if (pid < 0)
        return FALSE;
    if (pid == 0) {
        ::execl("/bin/sh", "sh", "-c", line.c_str(), static_cast<char *>(nullptr));
        ::_exit(127);
    }
    if (pid > 0)
        detachChild(pid);
    if (process) {
        auto *handle = new FileHandle;
        handle->fd = -1;
        handle->pid = pid;
        process->hProcess = handle;
        process->hThread = nullptr;
        process->dwProcessId = static_cast<DWORD>(pid);
        process->dwThreadId = 0;
    }
    return TRUE;
}

DWORD WaitForSingleObject(HANDLE handle, DWORD milliseconds) {
    (void)milliseconds;
    if (!handle || handle == INVALID_HANDLE_VALUE)
        return static_cast<DWORD>(-1);
    auto *file = static_cast<FileHandle *>(handle);
    if (file->pid <= 0)
        return static_cast<DWORD>(-1);
    adoptChild(static_cast<pid_t>(file->pid));
    int status = 0;
    while (::waitpid(static_cast<pid_t>(file->pid), &status, 0) < 0) {
        if (errno != EINTR)
            return static_cast<DWORD>(-1);
    }
    file->pid = -1;
    return 0;
}

BOOL CheckTokenMembership(HANDLE token, void *sid, BOOL *isMember) {
    (void)token;
    (void)sid;
    if (isMember)
        *isMember = ::geteuid() == 0 ? TRUE : FALSE;
    return TRUE;
}

BOOL AllocateAndInitializeSid(void *authority, BYTE count, DWORD a, DWORD b, DWORD c, DWORD d, DWORD e, DWORD f,
                              DWORD g, DWORD h, void **sid) {
    (void)authority;
    (void)count;
    (void)a;
    (void)b;
    (void)c;
    (void)d;
    (void)e;
    (void)f;
    (void)g;
    (void)h;
    if (sid)
        *sid = std::malloc(8);
    return TRUE;
}

void *FreeSid(void *sid) {
    std::free(sid);
    return nullptr;
}

// ------------------------------------------------------------------- files
HANDLE CreateFileW(LPCWSTR path, DWORD access, DWORD share, SECURITY_ATTRIBUTES *attributes, DWORD creation,
                   DWORD flags, HANDLE templateFile) {
    (void)share;
    (void)attributes;
    (void)flags;
    (void)templateFile;
    auto name = narrowString(path);
    if (name.rfind("\\\\.\\PhysicalDrive", 0) == 0) {
        auto *disk = new FileHandle;
        disk->fd = -1;
        return disk;
    }
    int mode = 0;
    if ((access & GENERIC_READ) && (access & GENERIC_WRITE))
        mode = O_RDWR;
    else if (access & GENERIC_WRITE)
        mode = O_WRONLY;
    else
        mode = O_RDONLY;
    int fd = -1;
    switch (creation) {
    case CREATE_ALWAYS:
        fd = ::open(name.c_str(), mode | O_CREAT | O_TRUNC, 0644);
        break;
    case CREATE_NEW:
        fd = ::open(name.c_str(), mode | O_CREAT | O_EXCL, 0644);
        break;
    case OPEN_ALWAYS:
        fd = ::open(name.c_str(), mode | O_CREAT, 0644);
        break;
    case TRUNCATE_EXISTING:
        fd = ::open(name.c_str(), mode | O_TRUNC, 0644);
        break;
    default:
        fd = ::open(name.c_str(), mode);
        break;
    }
    if (fd < 0) {
        SetLastError(errno == ENOENT ? ERROR_FILE_NOT_FOUND : ERROR_ACCESS_DENIED);
        return INVALID_HANDLE_VALUE;
    }
    auto *handle = new FileHandle;
    handle->fd = fd;
    return handle;
}

BOOL ReadFile(HANDLE file, LPVOID buffer, DWORD size, DWORD *read, OVERLAPPED *overlapped) {
    (void)overlapped;
    auto *handle = static_cast<FileHandle *>(file);
    if (!handle || handle->fd < 0)
        return FALSE;
    auto got = ::read(handle->fd, buffer, size);
    if (got < 0) {
        SetLastError(ERROR_ACCESS_DENIED);
        return FALSE;
    }
    if (read)
        *read = static_cast<DWORD>(got);
    return TRUE;
}

BOOL WriteFile(HANDLE file, LPCVOID buffer, DWORD size, DWORD *written, OVERLAPPED *overlapped) {
    (void)overlapped;
    auto *handle = static_cast<FileHandle *>(file);
    if (!handle || handle->fd < 0)
        return FALSE;
    std::size_t sent = 0;
    while (sent < size) {
        auto wrote = ::write(handle->fd, static_cast<const char *>(buffer) + sent, size - sent);
        if (wrote <= 0) {
            SetLastError(ERROR_ACCESS_DENIED);
            return FALSE;
        }
        sent += static_cast<std::size_t>(wrote);
    }
    if (written)
        *written = size;
    return TRUE;
}

BOOL SetFilePointerEx(HANDLE file, LARGE_INTEGER distance, LARGE_INTEGER *position, DWORD method) {
    auto *handle = static_cast<FileHandle *>(file);
    if (!handle || handle->fd < 0)
        return FALSE;
    int whence = method == FILE_BEGIN ? SEEK_SET : method == FILE_CURRENT ? SEEK_CUR : SEEK_END;
    auto result = ::lseek(handle->fd, distance.QuadPart, whence);
    if (result < 0)
        return FALSE;
    if (position)
        position->QuadPart = result;
    return TRUE;
}

BOOL GetFileSizeEx(HANDLE file, LARGE_INTEGER *size) {
    auto *handle = static_cast<FileHandle *>(file);
    if (!handle || handle->fd < 0 || !size)
        return FALSE;
    struct stat info{};
    if (::fstat(handle->fd, &info) != 0)
        return FALSE;
    size->QuadPart = info.st_size;
    return TRUE;
}

struct FindHandle {
    std::vector<WIN32_FIND_DATAW> entries;
    std::size_t position = 0;
};

HANDLE FindFirstFileW(LPCWSTR pattern, WIN32_FIND_DATAW *data) {
    auto text = narrowString(pattern);
    auto slash = text.find_last_of('/');
    std::string directory = slash == std::string::npos ? "." : text.substr(0, slash);
    if (directory.empty())
        directory = "/";
    auto mask = slash == std::string::npos ? text : text.substr(slash + 1);
    auto *handle = new FindHandle;
    if (DIR *dir = ::opendir(directory.c_str())) {
        while (dirent *entry = ::readdir(dir)) {
            std::string name = entry->d_name;
            if (name == "." || name == "..")
                continue;
            bool matches = mask == "*" || mask == "*.*";
            if (!matches) {
                auto star = mask.find('*');
                if (star == std::string::npos)
                    matches = name == mask;
                else
                    matches = name.rfind(mask.substr(0, star), 0) == 0;
            }
            if (!matches)
                continue;
            WIN32_FIND_DATAW item{};
            struct stat info{};
            auto full = directory + "/" + name;
            if (::stat(full.c_str(), &info) == 0) {
                item.dwFileAttributes = S_ISDIR(info.st_mode) ? FILE_ATTRIBUTE_DIRECTORY : FILE_ATTRIBUTE_NORMAL;
                item.nFileSizeLow = static_cast<DWORD>(info.st_size & 0xFFFFFFFF);
                item.nFileSizeHigh = static_cast<DWORD>(info.st_size >> 32);
            }
            auto wideName = widenString(name);
            std::memcpy(item.cFileName, wideName.c_str(),
                        std::min<std::size_t>(wideName.size() + 1, MAX_PATH - 1) * sizeof(wchar_t));
            handle->entries.push_back(item);
        }
        ::closedir(dir);
    }
    if (handle->entries.empty()) {
        delete handle;
        SetLastError(ERROR_NO_MORE_FILES);
        return INVALID_HANDLE_VALUE;
    }
    *data = handle->entries[0];
    handle->position = 1;
    return handle;
}

BOOL FindNextFileW(HANDLE find, WIN32_FIND_DATAW *data) {
    auto *handle = static_cast<FindHandle *>(find);
    if (!handle || handle->position >= handle->entries.size()) {
        SetLastError(ERROR_NO_MORE_FILES);
        return FALSE;
    }
    *data = handle->entries[handle->position++];
    return TRUE;
}

BOOL FindClose(HANDLE find) {
    delete static_cast<FindHandle *>(find);
    return TRUE;
}

// ---------------------------------------------------------------- registry
LONG RegCreateKeyExW(HKEY root, LPCWSTR path, DWORD reserved, LPWSTR className, DWORD options, DWORD access,
                     SECURITY_ATTRIBUTES *attributes, HKEY *key, DWORD *disposition) {
    (void)reserved;
    (void)className;
    (void)options;
    (void)access;
    (void)attributes;
    auto full = registryPath(root, narrowString(path));
    if (!makeDirectories(full))
        return ERROR_ACCESS_DENIED;
    if (key)
        *key = new KeyHandle{full};
    if (disposition)
        *disposition = 0;
    return ERROR_SUCCESS;
}

LONG RegOpenKeyExW(HKEY root, LPCWSTR path, DWORD options, DWORD access, HKEY *key) {
    (void)options;
    (void)access;
    auto full = registryPath(root, narrowString(path));
    struct stat info{};
    if (::stat(full.c_str(), &info) != 0)
        return ERROR_FILE_NOT_FOUND;
    if (key)
        *key = new KeyHandle{full};
    return ERROR_SUCCESS;
}

LONG RegSetValueExW(HKEY key, LPCWSTR name, DWORD reserved, DWORD type, const BYTE *data, DWORD size) {
    (void)reserved;
    auto *handle = static_cast<KeyHandle *>(key);
    if (!handle)
        return ERROR_INVALID_HANDLE;
    auto file = handle->path + "/" + sanitize(narrowString(name));
    std::ofstream out(file, std::ios::binary);
    if (!out)
        return ERROR_ACCESS_DENIED;
    out.write(reinterpret_cast<const char *>(&type), sizeof(type));
    out.write(reinterpret_cast<const char *>(&size), sizeof(size));
    if (data && size)
        out.write(reinterpret_cast<const char *>(data), size);
    return ERROR_SUCCESS;
}

LONG RegQueryValueExW(HKEY key, LPCWSTR name, DWORD *reserved, DWORD *type, BYTE *data, DWORD *size) {
    (void)reserved;
    auto *handle = static_cast<KeyHandle *>(key);
    if (!handle || !size)
        return ERROR_INVALID_HANDLE;
    auto file = handle->path + "/" + sanitize(narrowString(name));
    std::ifstream in(file, std::ios::binary);
    if (!in)
        return ERROR_FILE_NOT_FOUND;
    DWORD storedType = 0, storedSize = 0;
    in.read(reinterpret_cast<char *>(&storedType), sizeof(storedType));
    in.read(reinterpret_cast<char *>(&storedSize), sizeof(storedSize));
    if (type)
        *type = storedType;
    if (!data) {
        *size = storedSize;
        return ERROR_SUCCESS;
    }
    if (*size < storedSize)
        return ERROR_INSUFFICIENT_BUFFER;
    in.read(reinterpret_cast<char *>(data), storedSize);
    *size = storedSize;
    return ERROR_SUCCESS;
}

LONG RegDeleteValueW(HKEY key, LPCWSTR name) {
    auto *handle = static_cast<KeyHandle *>(key);
    if (!handle)
        return ERROR_INVALID_HANDLE;
    auto file = handle->path + "/" + sanitize(narrowString(name));
    return ::unlink(file.c_str()) == 0 ? ERROR_SUCCESS : ERROR_FILE_NOT_FOUND;
}

LONG RegDeleteTreeW(HKEY key, LPCWSTR subKey) {
    auto *handle = static_cast<KeyHandle *>(key);
    if (!handle)
        return ERROR_INVALID_HANDLE;
    auto path = handle->path;
    if (subKey)
        path += "/" + narrowString(subKey);
    struct Remover {
        static void clear(const std::string &target) {
            if (DIR *dir = ::opendir(target.c_str())) {
                while (dirent *entry = ::readdir(dir)) {
                    std::string name = entry->d_name;
                    if (name == "." || name == "..")
                        continue;
                    struct stat info{};
                    auto child = target + "/" + name;
                    if (::stat(child.c_str(), &info) == 0 && S_ISDIR(info.st_mode))
                        remove(child);
                    else
                        ::unlink(child.c_str());
                }
                ::closedir(dir);
            }
        }
        static void remove(const std::string &target) {
        if (DIR *dir = ::opendir(target.c_str())) {
            while (dirent *entry = ::readdir(dir)) {
                std::string name = entry->d_name;
                if (name == "." || name == "..")
                    continue;
                struct stat info{};
                auto child = target + "/" + name;
                if (::stat(child.c_str(), &info) == 0 && S_ISDIR(info.st_mode))
                    Remover::remove(child);
                else
                    ::unlink(child.c_str());
            }
            ::closedir(dir);
        }
        ::rmdir(target.c_str());
        }
    };
    // RegDeleteTreeW removes the values and subkeys and keeps the key itself.
    Remover::clear(path);
    return ERROR_SUCCESS;
}

LONG RegDeleteKeyExW(HKEY root, LPCWSTR path, DWORD view, DWORD reserved) {
    (void)view;
    (void)reserved;
    auto full = registryPath(root, narrowString(path));
    return ::rmdir(full.c_str()) == 0 ? ERROR_SUCCESS : ERROR_FILE_NOT_FOUND;
}

LONG RegCloseKey(HKEY key) {
    delete static_cast<KeyHandle *>(key);
    return ERROR_SUCCESS;
}

// ----------------------------------------------------------------- memory
HANDLE GlobalAlloc(UINT flags, SIZE_T size) {
    (void)flags;
    return std::malloc(size ? size : 1);
}

LPVOID GlobalLock(HANDLE memory) { return memory; }
BOOL GlobalUnlock(HANDLE memory) {
    (void)memory;
    return TRUE;
}
HANDLE GlobalFree(HANDLE memory) {
    std::free(memory);
    return nullptr;
}

// -------------------------------------------------------------- clipboard
namespace {
std::mutex clipboardMutex;
std::wstring clipboardText;
} // namespace

BOOL OpenClipboard(HWND window) {
    (void)window;
    return TRUE;
}

BOOL EmptyClipboard() {
    std::lock_guard<std::mutex> guard(clipboardMutex);
    clipboardText.clear();
    return TRUE;
}

BOOL CloseClipboard() { return TRUE; }

HANDLE SetClipboardData(UINT format, HANDLE memory) {
    if (format != CF_UNICODETEXT || !memory)
        return nullptr;
    auto *text = static_cast<const wchar_t *>(memory);
    {
        std::lock_guard<std::mutex> guard(clipboardMutex);
        clipboardText = text;
    }
    return memory;
}

HANDLE GetClipboardData(UINT format) {
    if (format != CF_UNICODETEXT)
        return nullptr;
    std::lock_guard<std::mutex> guard(clipboardMutex);
    if (clipboardText.empty())
        return nullptr;
    auto bytes = (clipboardText.size() + 1) * sizeof(wchar_t);
    auto *copy = static_cast<wchar_t *>(std::malloc(bytes));
    std::memcpy(copy, clipboardText.c_str(), bytes);
    return copy;
}

} // extern "C"

extern "C" {

DWORD SearchPathW(LPCWSTR path, LPCWSTR file, LPCWSTR extension, DWORD size, LPWSTR buffer, LPWSTR *part) {
    (void)path;
    (void)extension;
    (void)part;
    if (!file)
        return 0;
    auto name = narrowString(file);
    std::vector<std::string> candidates;
    if (name.find('/') != std::string::npos) {
        candidates.push_back(name);
    } else {
        const char *environment = std::getenv("PATH");
        std::string list = environment ? environment : "/usr/local/bin:/usr/bin:/bin";
        std::string current;
        for (char c : list + ":") {
            if (c == ':') {
                if (!current.empty())
                    candidates.push_back(current + "/" + name);
                current.clear();
            } else {
                current.push_back(c);
            }
        }
    }
    for (const auto &candidate : candidates) {
        if (::access(candidate.c_str(), X_OK) != 0)
            continue;
        auto converted = widenString(candidate);
        if (!buffer || size < converted.size() + 1)
            return static_cast<DWORD>(converted.size() + 1);
        std::memcpy(buffer, converted.c_str(), (converted.size() + 1) * sizeof(wchar_t));
        return static_cast<DWORD>(converted.size());
    }
    SetLastError(ERROR_FILE_NOT_FOUND);
    return 0;
}

std::FILE *_wfopen(const wchar_t *path, const wchar_t *mode) {
    auto name = narrowString(path), flags = narrowString(mode);
    return std::fopen(name.c_str(), flags.c_str());
}

long long _ftelli64(std::FILE *file) { return static_cast<long long>(::ftello(file)); }
int _fseeki64(std::FILE *file, long long offset, int origin) { return ::fseeko(file, offset, origin); }

} // extern "C"

// ------------------------------------------------------------------ base64
namespace {
const char base64Alphabet[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

std::string encodeBase64(const std::string &data, bool wrap) {
    std::string result;
    std::size_t column = 0;
    for (std::size_t i = 0; i < data.size(); i += 3) {
        unsigned int block = static_cast<unsigned char>(data[i]) << 16;
        if (i + 1 < data.size())
            block |= static_cast<unsigned char>(data[i + 1]) << 8;
        if (i + 2 < data.size())
            block |= static_cast<unsigned char>(data[i + 2]);
        result.push_back(base64Alphabet[(block >> 18) & 0x3F]);
        result.push_back(base64Alphabet[(block >> 12) & 0x3F]);
        result.push_back(i + 1 < data.size() ? base64Alphabet[(block >> 6) & 0x3F] : '=');
        result.push_back(i + 2 < data.size() ? base64Alphabet[block & 0x3F] : '=');
        column += 4;
        if (wrap && column >= 64 && i + 3 < data.size()) {
            result += "\r\n";
            column = 0;
        }
    }
    return result;
}

std::string decodeBase64(const std::string &text) {
    std::string result;
    unsigned int block = 0;
    int bits = 0;
    for (char c : text) {
        int value = -1;
        if (c >= 'A' && c <= 'Z')
            value = c - 'A';
        else if (c >= 'a' && c <= 'z')
            value = c - 'a' + 26;
        else if (c >= '0' && c <= '9')
            value = c - '0' + 52;
        else if (c == '+')
            value = 62;
        else if (c == '/')
            value = 63;
        else if (c == '=')
            break;
        else
            continue;
        block = (block << 6) | static_cast<unsigned int>(value);
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            result.push_back(static_cast<char>((block >> bits) & 0xFF));
        }
    }
    return result;
}
} // namespace

extern "C" {

BOOL CryptBinaryToStringA(const BYTE *binary, DWORD binarySize, DWORD flags, LPSTR text, DWORD *textSize) {
    if (!textSize)
        return FALSE;
    std::string data;
    if (binary && binarySize)
        data.assign(reinterpret_cast<const char *>(binary), binarySize);
    auto encoded = encodeBase64(data, (flags & 0x40000000u) == 0);
    auto needed = static_cast<DWORD>(encoded.size() + 1);
    if (!text) {
        *textSize = needed;
        return TRUE;
    }
    if (*textSize < needed)
        return FALSE;
    std::memcpy(text, encoded.c_str(), needed);
    *textSize = needed;
    return TRUE;
}

BOOL CryptStringToBinaryA(LPCSTR text, DWORD textSize, DWORD flags, BYTE *binary, DWORD *binarySize, DWORD *skip,
                          DWORD *flagsUsed) {
    (void)flags;
    if (skip)
        *skip = 0;
    if (flagsUsed)
        *flagsUsed = 0;
    if (!text || !binarySize)
        return FALSE;
    auto length = textSize ? textSize : static_cast<DWORD>(std::strlen(text));
    auto decoded = decodeBase64(std::string(text, length));
    if (!binary) {
        *binarySize = static_cast<DWORD>(decoded.size());
        return TRUE;
    }
    if (*binarySize < decoded.size())
        return FALSE;
    std::memcpy(binary, decoded.data(), decoded.size());
    *binarySize = static_cast<DWORD>(decoded.size());
    return TRUE;
}

} // extern "C"

namespace bgt {
// Reaps children that were started without anybody waiting for them. Called from
// the main loop when the SIGCHLD flag is set; never from the handler itself.
void reapFinishedChildren() {
    if (!childExited)
        return;
    childExited = 0;
    std::lock_guard<std::mutex> lock(childMutex);
    for (auto it = detachedChildren.begin(); it != detachedChildren.end();) {
        int status = 0;
        auto result = ::waitpid(*it, &status, WNOHANG);
        if (result == *it || (result < 0 && errno == ECHILD))
            it = detachedChildren.erase(it);
        else
            ++it;
    }
}
} // namespace bgt
