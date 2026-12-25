#include "runtime.hpp"
#include <windows.h>
#undef GetObject
#include <algorithm>
#include <array>
#include <cstring>
#include <regex>
#include <scriptdictionary/scriptdictionary.h>
#include <sstream>

extern "C" std::uint64_t bgt_invoke_native(void *, const std::uint64_t *, std::uint32_t, std::uint64_t *,
                                           std::uint32_t);
namespace bgt {
namespace {
std::string trim(std::string value) {
    auto first = value.find_first_not_of(" \t\r\n"), last = value.find_last_not_of(" \t\r\n");
    return first == std::string::npos ? "" : value.substr(first, last - first + 1);
}
struct NativeType {
    enum Kind { Void, Integer, Float, Double, Text, WideText } kind = Integer;
    int bytes = 4;
    bool unsignedValue = false, pointer = false;
};
NativeType parseType(std::string value) {
    value = trim(value);
    NativeType type;
    if (value.rfind("const ", 0) == 0)
        value = value.substr(6);
    if (!value.empty() && value.back() == '*') {
        type.pointer = true;
        value = trim(value.substr(0, value.size() - 1));
    }
    if (value.find('*') != std::string::npos)
        throw std::runtime_error("Only one pointer level is supported");
    if (type.pointer && value == "char") {
        type.kind = NativeType::Text;
        return type;
    }
    if (type.pointer && value == "wchar_t") {
        type.kind = NativeType::WideText;
        return type;
    }
    if (value.rfind("unsigned ", 0) == 0) {
        type.unsignedValue = true;
        value = value.substr(9);
    }
    if (value == "void") {
        type.kind = NativeType::Void;
        type.bytes = 8;
    } else if (value == "float") {
        type.kind = NativeType::Float;
        type.bytes = 4;
    } else if (value == "double") {
        type.kind = NativeType::Double;
        type.bytes = 8;
    } else if (value == "char" || value == "int8" || value == "uint8" || value == "bool")
        type.bytes = 1;
    else if (value == "short" || value == "int16" || value == "uint16")
        type.bytes = 2;
    else if (value == "int" || value == "long" || value == "uint" || value == "uint32" || value == "int32" ||
             value == "BOOL" || value == "DWORD")
        type.bytes = 4;
    else if (value == "int64" || value == "uint64" || value == "long long" || value == "size_t" ||
             value == "intptr_t" || value == "uintptr_t" || value == "HANDLE" || value == "HWND")
        type.bytes = 8;
    else
        throw std::runtime_error("Unsupported native type: " + value);
    if (value.rfind("uint", 0) == 0 || value == "size_t" || value == "uintptr_t" || value == "DWORD")
        type.unsignedValue = true;
    return type;
}
long double numeric(void *value, int type) {
    if (!value || type == asTYPEID_VOID)
        return 0;
    switch (type) {
    case asTYPEID_BOOL:
        return *static_cast<bool *>(value);
    case asTYPEID_INT8:
        return *static_cast<signed char *>(value);
    case asTYPEID_UINT8:
        return *static_cast<unsigned char *>(value);
    case asTYPEID_INT16:
        return *static_cast<short *>(value);
    case asTYPEID_UINT16:
        return *static_cast<unsigned short *>(value);
    case asTYPEID_INT32:
        return *static_cast<int *>(value);
    case asTYPEID_UINT32:
        return *static_cast<unsigned *>(value);
    case asTYPEID_INT64:
        return static_cast<long double>(*static_cast<asINT64 *>(value));
    case asTYPEID_UINT64:
        return static_cast<long double>(*static_cast<asQWORD *>(value));
    case asTYPEID_FLOAT:
        return *static_cast<float *>(value);
    case asTYPEID_DOUBLE:
        return *static_cast<double *>(value);
    default:
        if (!(type & asTYPEID_MASK_OBJECT))
            return *static_cast<int *>(value);
        throw std::runtime_error("Native argument requires a primitive number");
    }
}
class Library {
    mutable std::atomic<int> refs{1};
    HMODULE module = nullptr;

  public:
    ~Library() {
        unload();
    }
    void addRef() const {
        ++refs;
    }
    void release() const {
        if (--refs == 0)
            delete this;
    }
    bool load(const std::string &path) {
        unload();
        auto name = wide(path);
        // Go through the byte path and back: building a std::filesystem::path
        // from a wstring converts with the global locale, which rejects any
        // non-ASCII library path.
        if (path.find('/') != std::string::npos || path.find('\\') != std::string::npos)
            name = wide(fs::absolute(fs::path(path)).string());
        module = LoadLibraryExW(name.c_str(), nullptr, LOAD_LIBRARY_SEARCH_DEFAULT_DIRS);
        if (!module)
            setError(GetLastError(), "Cannot load library: " + path);
        return module != nullptr;
    }
    bool unload() {
        if (module)
            FreeLibrary(module);
        module = nullptr;
        return true;
    }
    bool activeLibrary() const {
        return module != nullptr;
    }
    CScriptDictionary *call(asIScriptGeneric *g) {
        auto *result = CScriptDictionary::Create(active->engine);
        if (!module) {
            setError(-1, "Library is not loaded");
            return result;
        }
        try {
            auto declaration = *static_cast<std::string *>(g->GetArgObject(0));
            std::smatch match;
            static const std::regex signature(R"(^\s*(.*?)\s+([A-Za-z_][A-Za-z0-9_]*)\s*\((.*?)\)\s*;?\s*$)");
            if (!std::regex_match(declaration, match, signature))
                throw std::runtime_error("Invalid native function signature");
            auto returnType = parseType(match[1]);
            auto address = GetProcAddress(module, match[2].str().c_str());
            if (!address) {
                setError(GetLastError(), "Native export not found");
                return result;
            }
            std::vector<NativeType> types;
            std::string parameters = trim(match[3]);
            if (!parameters.empty() && parameters != "void") {
                std::istringstream list(parameters);
                std::string item;
                while (std::getline(list, item, ','))
                    types.push_back(parseType(item));
            }
            if (types.size() > 10)
                throw std::runtime_error("At most 10 native arguments are supported");
            std::array<std::uint64_t, 16> arguments{}, storage{};
            std::array<std::string, 10> strings;
            std::array<std::wstring, 10> wideStrings;
            int stringType = active->engine->GetTypeIdByDecl("string");
            for (size_t i = 0; i < types.size(); ++i) {
                auto type = types[i];
                int actual = g->GetArgTypeId(static_cast<asUINT>(i + 1));
                void *value = g->GetArgAddress(static_cast<asUINT>(i + 1));
                if (type.kind == NativeType::Text || type.kind == NativeType::WideText) {
                    if (actual != stringType)
                        throw std::runtime_error("Character pointer argument requires string");
                    strings[i] = *static_cast<std::string *>(value);
                    if (type.kind == NativeType::WideText) {
                        wideStrings[i] = wide(strings[i]);
                        arguments[i] = reinterpret_cast<std::uint64_t>(wideStrings[i].data());
                    } else
                        arguments[i] = reinterpret_cast<std::uint64_t>(strings[i].data());
                } else {
                    long double number = numeric(value, actual);
                    if (type.kind == NativeType::Float) {
                        float f = static_cast<float>(number);
                        std::memcpy(&storage[i], &f, 4);
                    } else if (type.kind == NativeType::Double) {
                        double f = static_cast<double>(number);
                        std::memcpy(&storage[i], &f, 8);
                    } else
                        storage[i] = type.unsignedValue
                                         ? static_cast<std::uint64_t>(number)
                                         : static_cast<std::uint64_t>(static_cast<std::int64_t>(number));
                    arguments[i] = type.pointer && type.kind != NativeType::Void
                                       ? reinterpret_cast<std::uint64_t>(&storage[i])
                                       : storage[i];
                }
            }
            std::uint64_t floating = 0;
            std::uint32_t floatingMask = 0;
            for (std::size_t i = 0; i < types.size(); ++i)
                if (types[i].kind == NativeType::Float || types[i].kind == NativeType::Double)
                    floatingMask |= 1u << i;
            auto returned = bgt_invoke_native(reinterpret_cast<void *>(address), arguments.data(),
                                              static_cast<std::uint32_t>(types.size()), &floating, floatingMask);
            auto putNumber = [&](const std::string &key, NativeType type, std::uint64_t bits) {
                if (type.kind == NativeType::Float) {
                    float number = 0;
                    std::memcpy(&number, &bits, 4);
                    result->Set(key, static_cast<double>(number));
                } else if (type.kind == NativeType::Double) {
                    double number = 0;
                    std::memcpy(&number, &bits, 8);
                    result->Set(key, number);
                } else {
                    asINT64 number = 0;
                    if (type.pointer || type.bytes == 8)
                        number = static_cast<asINT64>(bits);
                    else if (type.bytes == 1)
                        number = type.unsignedValue ? static_cast<unsigned char>(bits)
                                                    : static_cast<signed char>(bits);
                    else if (type.bytes == 2)
                        number =
                            type.unsignedValue ? static_cast<unsigned short>(bits) : static_cast<short>(bits);
                    else
                        number = type.unsignedValue ? static_cast<asINT64>(static_cast<std::uint32_t>(bits))
                                                    : static_cast<std::int32_t>(bits);
                    result->Set(key, number);
                }
            };
            putNumber("0", returnType,
                      (returnType.kind == NativeType::Float || returnType.kind == NativeType::Double)
                          ? floating
                          : returned);
            for (size_t i = 0; i < types.size(); ++i) {
                auto key = std::to_string(i + 1);
                if (types[i].kind == NativeType::Text || types[i].kind == NativeType::WideText) {
                    auto value = types[i].kind == NativeType::WideText ? utf8(wideStrings[i]) : strings[i];
                    result->Set(key, &value, stringType);
                } else {
                    auto type = types[i];
                    type.pointer = false;
                    putNumber(key, type, storage[i]);
                }
            }
        } catch (const std::exception &error) {
            result->DeleteAll();
            exception(error.what());
        }
        return result;
    }
};
Library *factory() {
    return new Library;
}
void dispatch(asIScriptGeneric *g) {
    g->SetReturnAddress(static_cast<Library *>(g->GetObject())->call(g));
}
} // namespace
void registerLibrary(asIScriptEngine *e) {
    checked(e->RegisterObjectType("library", 0, asOBJ_REF), "library");
    checked(e->RegisterObjectBehaviour("library", asBEHAVE_FACTORY, "library@ f()", asFUNCTION(factory),
                                       asCALL_CDECL),
            "library factory");
    checked(e->RegisterObjectBehaviour("library", asBEHAVE_ADDREF, "void f()", asMETHOD(Library, addRef),
                                       asCALL_THISCALL),
            "library addref");
    checked(e->RegisterObjectBehaviour("library", asBEHAVE_RELEASE, "void f()", asMETHOD(Library, release),
                                       asCALL_THISCALL),
            "library release");
    checked(e->RegisterObjectMethod("library", "bool load(const string &in)", asMETHOD(Library, load),
                                    asCALL_THISCALL),
            "library load");
    checked(e->RegisterObjectMethod("library", "bool unload()", asMETHOD(Library, unload), asCALL_THISCALL),
            "library unload");
    checked(e->RegisterObjectMethod("library", "bool get_active() const property",
                                    asMETHOD(Library, activeLibrary), asCALL_THISCALL),
            "library active");
    std::string declaration = "dictionary@ call(const string &in";
    for (int i = 1; i <= 10; ++i)
        declaration += ", const ?&in param" + std::to_string(i) + "=null";
    declaration += ")";
    checked(e->RegisterObjectMethod("library", declaration.c_str(), asFUNCTION(dispatch), asCALL_GENERIC),
            "library call");
}
} // namespace bgt
