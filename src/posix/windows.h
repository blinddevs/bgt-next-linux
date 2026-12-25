// POSIX stand-in for <windows.h>: the small Win32 subset bgt-next actually uses.
// Declarations only; implementations live in platform_posix.cpp, bcrypt_posix.cpp,
// winhttp_posix.cpp and x11_window.cpp. This header is only on the include path
// for non-Windows builds (see CMakeLists.txt).
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>

// ---------------------------------------------------------------- basic types
using BOOL = int;
using BOOLEAN = unsigned char;
using BYTE = unsigned char;
using WORD = unsigned short;
using DWORD = unsigned int;
using ULONG = unsigned long;
using LONG = long;
using UINT = unsigned int;
using INT = int;
using WCHAR = wchar_t;
using CHAR = char;
using LPSTR = char *;
using LPCSTR = const char *;
using LPWSTR = wchar_t *;
using LPCWSTR = const wchar_t *;
using LPVOID = void *;
using LPCVOID = const void *;
using SIZE_T = std::size_t;
using UINT_PTR = std::uintptr_t;
using INT_PTR = std::intptr_t;
using LONG_PTR = std::intptr_t;
using ULONG_PTR = std::uintptr_t;
using WPARAM = std::uintptr_t;
using LPARAM = std::intptr_t;
using LRESULT = std::intptr_t;
using HRESULT = long;
using NTSTATUS = long;
using PUCHAR = unsigned char *;
using USHORT = unsigned short;
using SHORT = short;
using ATOM = unsigned short;
using FLOAT = float;
using DOUBLE = double;
using UINT64 = std::uint64_t;
using INT64 = std::int64_t;

using HANDLE = void *;
using HWND = void *;
using HINSTANCE = void *;
using HMODULE = void *;
using HHOOK = void *;
using HKEY = void *;
using HICON = void *;
using HCURSOR = void *;
using HBRUSH = void *;
using HMENU = void *;
using FARPROC = void *;

#define CALLBACK
#define WINAPI
#define APIENTRY
#define STDAPICALLTYPE
#define CONST const
#define VOID void

#define TRUE 1
#define FALSE 0

#define MAX_PATH 260

struct GUID {
    std::uint32_t Data1;
    std::uint16_t Data2;
    std::uint16_t Data3;
    std::uint8_t Data4[8];
};

struct POINT {
    LONG x;
    LONG y;
};

struct RECT {
    LONG left;
    LONG top;
    LONG right;
    LONG bottom;
};

struct LARGE_INTEGER {
    union {
        struct {
            DWORD LowPart;
            LONG HighPart;
        };
        long long QuadPart;
    };
};

union ULARGE_INTEGER {
    struct {
        DWORD LowPart;
        DWORD HighPart;
    };
    unsigned long long QuadPart;
};

struct FILETIME {
    DWORD dwLowDateTime;
    DWORD dwHighDateTime;
};

struct SYSTEMTIME {
    WORD wYear;
    WORD wMonth;
    WORD wDayOfWeek;
    WORD wDay;
    WORD wHour;
    WORD wMinute;
    WORD wSecond;
    WORD wMilliseconds;
};

struct KBDLLHOOKSTRUCT {
    DWORD vkCode;
    DWORD scanCode;
    DWORD flags;
    DWORD time;
    ULONG_PTR dwExtraInfo;
};

struct MSG {
    HWND hwnd;
    UINT message;
    WPARAM wParam;
    LPARAM lParam;
    DWORD time;
    POINT pt;
};

struct WNDCLASSW {
    UINT style;
    LRESULT (*lpfnWndProc)(HWND, UINT, WPARAM, LPARAM);
    int cbClsExtra;
    int cbWndExtra;
    HINSTANCE hInstance;
    HICON hIcon;
    HCURSOR hCursor;
    HBRUSH hbrBackground;
    LPCWSTR lpszMenuName;
    LPCWSTR lpszClassName;
};

struct WIN32_FIND_DATAW {
    DWORD dwFileAttributes;
    FILETIME ftCreationTime;
    FILETIME ftLastAccessTime;
    FILETIME ftLastWriteTime;
    DWORD nFileSizeHigh;
    DWORD nFileSizeLow;
    DWORD dwReserved0;
    DWORD dwReserved1;
    wchar_t cFileName[MAX_PATH];
    wchar_t cAlternateFileName[14];
};

struct STARTUPINFOW {
    DWORD cb;
    DWORD dwFlags;
    WORD wShowWindow;
};

struct DISK_GEOMETRY {
    LARGE_INTEGER Cylinders;
    DWORD MediaType;
    DWORD TracksPerCylinder;
    DWORD SectorsPerTrack;
    DWORD BytesPerSector;
};

struct PROCESS_INFORMATION {
    HANDLE hProcess;
    HANDLE hThread;
    DWORD dwProcessId;
    DWORD dwThreadId;
};

struct MEMORYSTATUSEX {
    DWORD dwLength;
    DWORD dwMemoryLoad;
    unsigned long long ullTotalPhys;
    unsigned long long ullAvailPhys;
    unsigned long long ullTotalPageFile;
    unsigned long long ullAvailPageFile;
    unsigned long long ullTotalVirtual;
    unsigned long long ullAvailVirtual;
    unsigned long long ullAvailExtendedVirtual;
};

struct SECURITY_ATTRIBUTES {
    DWORD nLength;
    LPVOID lpSecurityDescriptor;
    BOOL bInheritHandle;
};

struct OVERLAPPED {
    ULONG_PTR Internal;
    ULONG_PTR InternalHigh;
    DWORD Offset;
    DWORD OffsetHigh;
    HANDLE hEvent;
};

struct MEMORY_BASIC_INFORMATION {
    LPVOID BaseAddress;
    LPVOID AllocationBase;
    DWORD AllocationProtect;
    SIZE_T RegionSize;
    DWORD State;
    DWORD Protect;
    DWORD Type;
};

// ------------------------------------------------------------- constants used
#define INVALID_HANDLE_VALUE ((HANDLE)(std::intptr_t)-1)
#define INVALID_FILE_ATTRIBUTES ((DWORD)-1)

#define GENERIC_READ 0x80000000u
#define GENERIC_WRITE 0x40000000u
#define FILE_SHARE_READ 0x00000001u
#define FILE_SHARE_WRITE 0x00000002u
#define CREATE_NEW 1u
#define CREATE_ALWAYS 2u
#define OPEN_EXISTING 3u
#define OPEN_ALWAYS 4u
#define TRUNCATE_EXISTING 5u
#define FILE_ATTRIBUTE_READONLY 0x1u
#define FILE_ATTRIBUTE_HIDDEN 0x2u
#define FILE_ATTRIBUTE_DIRECTORY 0x10u
#define FILE_ATTRIBUTE_NORMAL 0x80u
#define FILE_ATTRIBUTE_TEMPORARY 0x100u
#define FILE_BEGIN 0u
#define FILE_CURRENT 1u
#define FILE_END 2u
#define MOVEFILE_REPLACE_EXISTING 0x1u
#define MOVEFILE_WRITE_THROUGH 0x8u
#define CREATE_NO_WINDOW 0x08000000u
#define LOAD_LIBRARY_SEARCH_DEFAULT_DIRS 0x00001000u
#define LOAD_WITH_ALTERED_SEARCH_PATH 0x00000008u
#define MEM_COMMIT 0x1000u
#define PAGE_NOACCESS 0x01u
#define PAGE_GUARD 0x100u
#define PAGE_READONLY 0x02u
#define PAGE_READWRITE 0x04u
#define MB_OK 0x0u
#define MB_ICONQUESTION 0x20u
#define MB_YESNOCANCEL 0x3u
#define IDYES 6
#define IDNO 7
#define IDCANCEL 2
#define MB_ERR_INVALID_CHARS 0x8u
#define ERROR_SUCCESS 0L
#define ERROR_FILE_NOT_FOUND 2L
#define ERROR_PATH_NOT_FOUND 3L
#define ERROR_ACCESS_DENIED 5L
#define ERROR_INVALID_HANDLE 6L
#define ERROR_NOT_ENOUGH_MEMORY 8L
#define ERROR_INVALID_PARAMETER 87L
#define ERROR_ALREADY_EXISTS 183L
#define ERROR_INSUFFICIENT_BUFFER 122L
#define ERROR_MORE_DATA 234L
#define ERROR_NO_MORE_FILES 18L
#define ERROR_NOT_FOUND 1168L
#define REG_SZ 1u
#define REG_EXPAND_SZ 2u
#define REG_BINARY 3u
#define REG_DWORD 4u
#define KEY_READ 0x20019u
#define KEY_WRITE 0x20006u
#define KEY_ALL_ACCESS 0xF003Fu
#define KEY_WOW64_32KEY 0x0200u
#define HKEY_CURRENT_USER ((HKEY)(std::intptr_t)-1)
#define HKEY_LOCAL_MACHINE ((HKEY)(std::intptr_t)-2)
#define CSIDL_APPDATA 0x001a
#define CSIDL_LOCAL_APPDATA 0x001c
#define CSIDL_COMMON_APPDATA 0x0023
#define CSIDL_PERSONAL 0x0005
#define CSIDL_DESKTOPDIRECTORY 0x0010
#define CF_UNICODETEXT 13u
#define GMEM_MOVEABLE 0x0002u
#define GMEM_FIXED 0x0000u
#define IDC_ARROW ((LPCWSTR)32512)
#define WM_CREATE 0x0001u
#define WM_DESTROY 0x0002u
#define WM_CLOSE 0x0010u
#define WM_QUIT 0x0012u
#define WM_COMMAND 0x0111u
#define WM_NCCREATE 0x0081u
#define WM_KEYDOWN 0x0100u
#define WM_KEYUP 0x0101u
#define WM_CHAR 0x0102u
#define WM_MOUSEMOVE 0x0200u
#define WM_LBUTTONDOWN 0x0201u
#define WM_LBUTTONUP 0x0202u
#define WM_RBUTTONDOWN 0x0204u
#define WM_RBUTTONUP 0x0205u
#define WM_MBUTTONDOWN 0x0207u
#define WM_MBUTTONUP 0x0208u
#define WM_MOUSEWHEEL 0x020Au
#define WM_SYSKEYDOWN 0x0104u
#define WM_SYSKEYUP 0x0105u
#define PM_NOREMOVE 0x0000u
#define PM_REMOVE 0x0001u
#define SW_HIDE 0
#define SW_SHOWNORMAL 1
#define SW_SHOW 5
#define WS_OVERLAPPEDWINDOW 0x00CF0000u
#define WS_VISIBLE 0x10000000u
#define CW_USEDEFAULT ((int)0x80000000)
#define WH_KEYBOARD_LL 13
#define HC_ACTION 0
#define LLKHF_ALTDOWN 0x20u
#define MAPVK_VK_TO_VSC 0
#define MAPVK_VSC_TO_VK 1
#define MAPVK_VK_TO_CHAR 2
#define MAPVK_VSC_TO_VK_EX 3
#define VK_LBUTTON 0x01
#define VK_RBUTTON 0x02
#define VK_CANCEL 0x03
#define VK_MBUTTON 0x04
#define VK_XBUTTON1 0x05
#define VK_XBUTTON2 0x06
#define VK_BACK 0x08
#define VK_TAB 0x09
#define VK_RETURN 0x0D
#define VK_SHIFT 0x10
#define VK_CONTROL 0x11
#define VK_MENU 0x12
#define VK_PAUSE 0x13
#define VK_CAPITAL 0x14
#define VK_ESCAPE 0x1B
#define VK_SPACE 0x20
#define VK_PRIOR 0x21
#define VK_NEXT 0x22
#define VK_END 0x23
#define VK_HOME 0x24
#define VK_LEFT 0x25
#define VK_UP 0x26
#define VK_RIGHT 0x27
#define VK_DOWN 0x28
#define VK_INSERT 0x2D
#define VK_DELETE 0x2E
#define VK_LWIN 0x5B
#define VK_RWIN 0x5C
#define VK_NUMPAD0 0x60
#define VK_F1 0x70
#define VK_NUMLOCK 0x90
#define VK_SCROLL 0x91
#define VK_OEM_1 0xBA

#define LOWORD(l) ((WORD)(((std::uintptr_t)(l)) & 0xffff))
#define HIWORD(l) ((WORD)((((std::uintptr_t)(l)) >> 16) & 0xffff))
#define GET_WHEEL_DELTA_WPARAM(w) ((short)HIWORD(w))
#define MAKELONG(a, b) ((LONG)(((WORD)(a)) | ((DWORD)((WORD)(b))) << 16))

#define SUCCEEDED(hr) (((HRESULT)(hr)) >= 0)
#define FAILED(hr) (((HRESULT)(hr)) < 0)

// ------------------------------------------------------------- API functions
extern "C" {
// error state
DWORD GetLastError();
void SetLastError(DWORD value);
void Sleep(DWORD milliseconds);
DWORD GetTickCount();
void GetLocalTime(SYSTEMTIME *value);
DWORD GetCurrentProcessId();

// text conversion
int MultiByteToWideChar(UINT codePage, DWORD flags, LPCSTR text, int size, LPWSTR out, int outSize);
int WideCharToMultiByte(UINT codePage, DWORD flags, LPCWSTR text, int size, LPSTR out, int outSize,
                        LPCSTR defaultChar, BOOL *usedDefault);
#define CP_UTF8 65001u
#define CP_ACP 0u

// modules and environment
HMODULE GetModuleHandleW(LPCWSTR name);
HMODULE LoadLibraryExW(LPCWSTR name, HANDLE file, DWORD flags);
FARPROC GetProcAddress(HMODULE module, LPCSTR name);
BOOL FreeLibrary(HMODULE module);
DWORD GetModuleFileNameW(HMODULE module, LPWSTR buffer, DWORD size);
DWORD GetEnvironmentVariableW(LPCWSTR name, LPWSTR buffer, DWORD size);
DWORD GetTempPathW(DWORD size, LPWSTR buffer);
BOOL GetVolumeInformationW(LPCWSTR root, LPWSTR volume, DWORD volumeSize, DWORD *serial, DWORD *maxLength,
                           DWORD *flags, LPWSTR fileSystem, DWORD fileSystemSize);
BOOL GlobalMemoryStatusEx(MEMORYSTATUSEX *status);
BOOL DeviceIoControl(HANDLE device, DWORD code, LPVOID inBuffer, DWORD inSize, LPVOID outBuffer, DWORD outSize,
                     DWORD *returned, OVERLAPPED *overlapped);
SIZE_T VirtualQuery(LPCVOID address, MEMORY_BASIC_INFORMATION *information, SIZE_T size);
BOOL MoveFileExW(LPCWSTR from, LPCWSTR to, DWORD flags);
BOOL DeleteFileW(LPCWSTR path);
BOOL CreateDirectoryW(LPCWSTR path, SECURITY_ATTRIBUTES *attributes);
BOOL RemoveDirectoryW(LPCWSTR path);
BOOL SHGetFolderPathW(HWND owner, int folder, HANDLE token, DWORD flags, LPWSTR path);

// handles, processes, mutexes
BOOL CloseHandle(HANDLE handle);
HANDLE CreateMutexW(SECURITY_ATTRIBUTES *attributes, BOOL initial, LPCWSTR name);
BOOL CreateProcessW(LPCWSTR application, LPWSTR commandLine, SECURITY_ATTRIBUTES *processAttributes,
                    SECURITY_ATTRIBUTES *threadAttributes, BOOL inherit, DWORD flags, LPVOID environment,
                    LPCWSTR directory, STARTUPINFOW *startup, PROCESS_INFORMATION *process);
DWORD WaitForSingleObject(HANDLE handle, DWORD milliseconds);
BOOL CheckTokenMembership(HANDLE token, void *sid, BOOL *isMember);
BOOL AllocateAndInitializeSid(void *authority, BYTE count, DWORD a, DWORD b, DWORD c, DWORD d, DWORD e, DWORD f,
                              DWORD g, DWORD h, void **sid);
void *FreeSid(void *sid);

// files
HANDLE CreateFileW(LPCWSTR path, DWORD access, DWORD share, SECURITY_ATTRIBUTES *attributes, DWORD creation,
                   DWORD flags, HANDLE templateFile);
BOOL ReadFile(HANDLE file, LPVOID buffer, DWORD size, DWORD *read, OVERLAPPED *overlapped);
BOOL WriteFile(HANDLE file, LPCVOID buffer, DWORD size, DWORD *written, OVERLAPPED *overlapped);
BOOL SetFilePointerEx(HANDLE file, LARGE_INTEGER distance, LARGE_INTEGER *position, DWORD method);
BOOL GetFileSizeEx(HANDLE file, LARGE_INTEGER *size);
HANDLE FindFirstFileW(LPCWSTR pattern, WIN32_FIND_DATAW *data);
BOOL FindNextFileW(HANDLE find, WIN32_FIND_DATAW *data);
BOOL FindClose(HANDLE find);

// registry
LONG RegCreateKeyExW(HKEY root, LPCWSTR path, DWORD reserved, LPWSTR className, DWORD options, DWORD access,
                     SECURITY_ATTRIBUTES *attributes, HKEY *key, DWORD *disposition);
LONG RegOpenKeyExW(HKEY root, LPCWSTR path, DWORD options, DWORD access, HKEY *key);
LONG RegSetValueExW(HKEY key, LPCWSTR name, DWORD reserved, DWORD type, const BYTE *data, DWORD size);
LONG RegQueryValueExW(HKEY key, LPCWSTR name, DWORD *reserved, DWORD *type, BYTE *data, DWORD *size);
LONG RegDeleteValueW(HKEY key, LPCWSTR name);
LONG RegDeleteTreeW(HKEY key, LPCWSTR subKey);
LONG RegDeleteKeyExW(HKEY root, LPCWSTR path, DWORD view, DWORD reserved);
LONG RegCloseKey(HKEY key);

// window, message loop, input
ATOM RegisterClassW(const WNDCLASSW *type);
HWND CreateWindowExW(DWORD extendedStyle, LPCWSTR className, LPCWSTR title, DWORD style, int x, int y, int width,
                     int height, HWND parent, HMENU menu, HINSTANCE instance, LPVOID parameter);
LRESULT DefWindowProcW(HWND window, UINT message, WPARAM wparam, LPARAM lparam);
BOOL DestroyWindow(HWND window);
BOOL ShowWindow(HWND window, int command);
BOOL SetWindowTextW(HWND window, LPCWSTR title);
int GetWindowTextW(HWND window, LPWSTR text, int size);
int GetWindowTextLengthW(HWND window);
LONG_PTR GetWindowLongPtrW(HWND window, int index);
LONG_PTR SetWindowLongPtrW(HWND window, int index, LONG_PTR value);
BOOL PeekMessageW(MSG *message, HWND window, UINT filterMin, UINT filterMax, UINT remove);
BOOL TranslateMessage(const MSG *message);
LRESULT DispatchMessageW(const MSG *message);
BOOL IsDialogMessageW(HWND window, MSG *message);
BOOL PostMessageW(HWND window, UINT message, WPARAM wparam, LPARAM lparam);
LRESULT SendMessageW(HWND window, UINT message, WPARAM wparam, LPARAM lparam);
HWND GetForegroundWindow();
BOOL SetForegroundWindow(HWND window);
HWND FindWindowW(LPCWSTR className, LPCWSTR title);
HWND GetDesktopWindow();
BOOL EnableWindow(HWND window, BOOL enable);
HWND SetFocus(HWND window);
HCURSOR LoadCursor(HINSTANCE instance, LPCWSTR name);
BOOL GetCursorPos(POINT *point);
BOOL ScreenToClient(HWND window, POINT *point);
short GetAsyncKeyState(int key);
UINT MapVirtualKeyW(UINT code, UINT mapType);
HHOOK SetWindowsHookExW(int type, LRESULT (*procedure)(int, WPARAM, LPARAM), HINSTANCE instance, DWORD thread);
BOOL UnhookWindowsHookEx(HHOOK hook);
LRESULT CallNextHookEx(HHOOK hook, int code, WPARAM wparam, LPARAM lparam);
int MessageBoxW(HWND window, LPCWSTR text, LPCWSTR title, UINT type);
int GetSystemMetrics(int index);

// memory
HANDLE GlobalAlloc(UINT flags, SIZE_T size);
LPVOID GlobalLock(HANDLE memory);
BOOL GlobalUnlock(HANDLE memory);
HANDLE GlobalFree(HANDLE memory);

// clipboard
BOOL OpenClipboard(HWND window);
BOOL EmptyClipboard();
HANDLE SetClipboardData(UINT format, HANDLE memory);
HANDLE GetClipboardData(UINT format);
BOOL CloseClipboard();
}

// The two text helpers the engine declares in runtime.hpp are implemented in
// core.cpp on top of MultiByteToWideChar/WideCharToMultiByte, so nothing extra
// is needed here.

// ------------------------------------------------- extra bits the engine uses
struct SID_IDENTIFIER_AUTHORITY {
    BYTE Value[6];
};
using PSID = void *;
#define SECURITY_NT_AUTHORITY {0, 0, 0, 0, 0, 5}
#define SECURITY_BUILTIN_DOMAIN_RID 0x00000020u
#define DOMAIN_ALIAS_RID_ADMINS 0x00000220u
#define SHGFP_TYPE_CURRENT 0
#define GWLP_USERDATA -21
#define STARTF_USESHOWWINDOW 0x00000001u
#define WAIT_TIMEOUT 258u
#define IOCTL_DISK_GET_DRIVE_GEOMETRY 0x00070000u

static inline std::size_t strnlen_s(const char *text, std::size_t limit) {
    if (!text)
        return 0;
    std::size_t length = 0;
    while (length < limit && text[length])
        ++length;
    return length;
}

extern "C" {
DWORD SearchPathW(LPCWSTR path, LPCWSTR file, LPCWSTR extension, DWORD size, LPWSTR buffer, LPWSTR *part);
}

// The engine opens files with the wide CRT entry points.
#include <cstdio>
extern "C" {
std::FILE *_wfopen(const wchar_t *path, const wchar_t *mode);
long long _ftelli64(std::FILE *file);
int _fseeki64(std::FILE *file, long long offset, int origin);
}
