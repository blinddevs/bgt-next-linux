#include "runtime.hpp"
#include <algorithm>
#include <cstring>
#include <windows.h>

namespace bgt {
namespace {
class Settings {
    mutable std::atomic<int> refs{1};
    mutable HKEY key = nullptr;
    mutable HKEY root = HKEY_CURRENT_USER;
    mutable std::wstring productPath;

  public:
    ~Settings() {
        close();
    }
    void addRef() const {
        ++refs;
    }
    void release() const {
        if (--refs == 0)
            delete this;
    }
    bool setup(const std::string &company, const std::string &product, bool all) const {
        close();
        auto valid = [](const std::string &text, bool optional) {
            if (text.empty())
                return optional;
            return text.size() <= 128 && text.find_first_of("/\\") == std::string::npos &&
                   std::all_of(text.begin(), text.end(), [](unsigned char c) { return c >= 32; }) &&
                   std::any_of(text.begin(), text.end(),
                               [](unsigned char c) { return std::isalpha(c) != 0; });
        };
        if (!valid(company, true) || !valid(product, false))
            return false;
        auto path = wide("Software\\Games\\" + (company.empty() ? "" : company + "\\") + product);
        root = all ? HKEY_LOCAL_MACHINE : HKEY_CURRENT_USER;
        productPath = path;
        auto status = RegCreateKeyExW(root, path.c_str(), 0, nullptr, 0,
                                      KEY_READ | KEY_WRITE | KEY_WOW64_32KEY, nullptr, &key, nullptr);
        if (status != ERROR_SUCCESS) {
            key = nullptr;
            setError(status, "Cannot open settings registry key");
        }
        return key != nullptr;
    }
    bool close() const {
        if (key)
            RegCloseKey(key);
        key = nullptr;
        return true;
    }
    bool valid() const {
        return key != nullptr;
    }
    bool removeProduct() const {
        if (!key)
            return false;
        if (RegDeleteTreeW(key, nullptr) != ERROR_SUCCESS)
            return false;
        auto status = RegDeleteKeyExW(root, productPath.c_str(), KEY_WOW64_32KEY, 0);
        close();
        return status == ERROR_SUCCESS;
    }
    std::string readString(const std::string &name) const {
        if (!key)
            return {};
        DWORD type = 0, size = 0;
        auto value = wide(name);
        if (RegQueryValueExW(key, value.c_str(), nullptr, &type, nullptr, &size) != ERROR_SUCCESS)
            return {};
        if (type == REG_SZ || type == REG_EXPAND_SZ) {
            std::wstring result(size / 2, L'\0');
            if (RegQueryValueExW(key, value.c_str(), nullptr, nullptr,
                                 reinterpret_cast<BYTE *>(result.data()), &size) != ERROR_SUCCESS)
                return {};
            while (!result.empty() && result.back() == 0)
                result.pop_back();
            return utf8(result);
        }
        if (type == REG_BINARY) {
            std::string result(size, '\0');
            if (RegQueryValueExW(key, value.c_str(), nullptr, nullptr,
                                 reinterpret_cast<BYTE *>(result.data()), &size) != ERROR_SUCCESS)
                return {};
            return result;
        }
        return {};
    }
    double readNumber(const std::string &name) const {
        auto value = readString(name);
        if (value.size() == sizeof(double)) {
            double result = 0;
            std::memcpy(&result, value.data(), sizeof(result));
            return result;
        }
        try {
            return std::stod(value);
        } catch (...) {
            return 0;
        }
    }
    bool writeString(const std::string &name, const std::string &value) const {
        return key && RegSetValueExW(key, wide(name).c_str(), 0, REG_BINARY,
                                     reinterpret_cast<const BYTE *>(value.data()),
                                     static_cast<DWORD>(value.size())) == ERROR_SUCCESS;
    }
    bool writeNumber(const std::string &name, double value) const {
        return writeString(name, std::string(reinterpret_cast<char *>(&value), sizeof(value)));
    }
    bool remove(const std::string &name) const {
        return key && RegDeleteValueW(key, wide(name).c_str()) == ERROR_SUCCESS;
    }
    bool exists(const std::string &name) const {
        return key &&
               RegQueryValueExW(key, wide(name).c_str(), nullptr, nullptr, nullptr, nullptr) == ERROR_SUCCESS;
    }
};
Settings *factory() {
    return new Settings;
}
class Instance {
    mutable std::atomic<int> refs{1};
    HANDLE mutex = nullptr;
    bool already = false;

  public:
    explicit Instance(const std::string &name) {
        if (!active->compiled)
            return;
        std::string identity = name.empty() ? active->executable.string() : name;
        if (identity.size() > 100)
            identity = hashBytes(identity, 1);
        auto digest = hashBytes(identity, 1);
        std::wstring key = L"BGT-Next-";
        static const wchar_t hex[] = L"0123456789abcdef";
        for (unsigned char byte : digest) {
            key += hex[byte >> 4];
            key += hex[byte & 15];
        }
        mutex = CreateMutexW(nullptr, false, key.c_str());
        already = mutex && GetLastError() == ERROR_ALREADY_EXISTS;
    }
    ~Instance() {
        if (mutex)
            CloseHandle(mutex);
    }
    void addRef() const {
        ++refs;
    }
    void release() const {
        if (--refs == 0)
            delete this;
    }
    bool isRunning() const {
        return already;
    }
};
Instance *newInstance(const std::string &name) {
    return new Instance(name);
}
} // namespace
void registerSettings(asIScriptEngine *e) {
    checked(e->RegisterObjectType("settings", 0, asOBJ_REF), "settings");
    checked(e->RegisterObjectBehaviour("settings", asBEHAVE_FACTORY, "settings@ f()", asFUNCTION(factory),
                                       asCALL_CDECL),
            "settings factory");
    checked(e->RegisterObjectBehaviour("settings", asBEHAVE_ADDREF, "void f()", asMETHOD(Settings, addRef),
                                       asCALL_THISCALL),
            "settings addref");
    checked(e->RegisterObjectBehaviour("settings", asBEHAVE_RELEASE, "void f()", asMETHOD(Settings, release),
                                       asCALL_THISCALL),
            "settings release");
    auto method = [&](const char *d, asSFuncPtr f) {
        checked(e->RegisterObjectMethod("settings", d, f, asCALL_THISCALL), d);
    };
    method("bool setup(const string &in,const string &in,bool all_users=false) const",
           asMETHOD(Settings, setup));
    method("bool close() const", asMETHOD(Settings, close));
    method("string read_string(const string &in) const", asMETHOD(Settings, readString));
    method("double read_number(const string &in) const", asMETHOD(Settings, readNumber));
    method("bool write_string(const string &in,const string &in) const", asMETHOD(Settings, writeString));
    method("bool write_number(const string &in,double) const", asMETHOD(Settings, writeNumber));
    method("bool remove_value(const string &in) const", asMETHOD(Settings, remove));
    method("bool exists(const string &in) const", asMETHOD(Settings, exists));
    method("bool get_valid() const property", asMETHOD(Settings, valid));
    method("bool remove_product() const", asMETHOD(Settings, removeProduct));
    checked(e->RegisterObjectType("instance", 0, asOBJ_REF), "instance");
    checked(e->RegisterObjectBehaviour("instance", asBEHAVE_FACTORY,
                                       "instance@ f(const string &in name=\"\")", asFUNCTION(newInstance),
                                       asCALL_CDECL),
            "instance factory");
    checked(e->RegisterObjectBehaviour("instance", asBEHAVE_ADDREF, "void f()", asMETHOD(Instance, addRef),
                                       asCALL_THISCALL),
            "instance addref");
    checked(e->RegisterObjectBehaviour("instance", asBEHAVE_RELEASE, "void f()", asMETHOD(Instance, release),
                                       asCALL_THISCALL),
            "instance release");
    checked(e->RegisterObjectMethod("instance", "bool get_is_already_running() const property",
                                    asMETHOD(Instance, isRunning), asCALL_THISCALL),
            "instance running");
}
} // namespace bgt
