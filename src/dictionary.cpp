#include "runtime.hpp"
#include <algorithm>
#include <charconv>
#include <iomanip>
#include <scriptdictionary/scriptdictionary.h>
#include <sstream>

namespace bgt {
namespace {
std::string serialize(CScriptDictionary *dictionary) {
    if (!dictionary)
        return {};
    std::string output;
    auto stringType = active->engine->GetTypeIdByDecl("string");
    for (auto entry : *dictionary) {
        auto type = entry.GetTypeId();
        std::string value;
        char kind = 0;
        if (type == asTYPEID_INT64) {
            asINT64 integer = 0;
            entry.GetValue(integer);
            value = std::to_string(integer);
            kind = 1;
        } else if (type == asTYPEID_DOUBLE) {
            double number = 0;
            entry.GetValue(number);
            std::ostringstream stream;
            stream << std::fixed << std::setprecision(6) << number;
            value = stream.str();
            kind = 2;
        } else if (type == asTYPEID_BOOL) {
            bool flag = *static_cast<const bool *>(entry.GetAddressOfValue());
            value = flag ? "1" : "0";
            kind = 4;
        } else if (type == stringType) {
            std::string text;
            entry.GetValue(&text, stringType);
            value = base64EncodeValue(text);
            kind = 3;
        } else {
            setError(-1, "Unsupported dictionary value in legacy serialization");
            return {};
        }
        output += base64EncodeValue(entry.GetKey());
        output.push_back(0);
        output.push_back(kind);
        output += value;
        output.push_back(0);
    }
    return output;
}
CScriptDictionary *deserialize(const std::string &value) {
    auto *result = CScriptDictionary::Create(active->engine);
    size_t position = 0;
    try {
        while (position < value.size()) {
            auto end = value.find('\0', position);
            if (end == std::string::npos || end + 1 >= value.size())
                throw std::runtime_error("Invalid dictionary record");
            auto key = base64DecodeValue(value.substr(position, end - position));
            char kind = value[end + 1];
            position = end + 2;
            end = value.find('\0', position);
            if (end == std::string::npos)
                throw std::runtime_error("Unterminated dictionary record");
            auto data = value.substr(position, end - position);
            position = end + 1;
            if (kind == 1) {
                asINT64 number = 0;
                auto parsed = std::from_chars(data.data(), data.data() + data.size(), number);
                if (parsed.ec != std::errc{})
                    throw std::runtime_error("Invalid dictionary integer");
                result->Set(key, number);
            } else if (kind == 2)
                result->Set(key, std::stod(data));
            else if (kind == 3) {
                auto text = base64DecodeValue(data);
                result->Set(key, &text, active->engine->GetTypeIdByDecl("string"));
            } else if (kind == 4) {
                bool flag = data != "0";
                result->Set(key, &flag, asTYPEID_BOOL);
            } else
                throw std::runtime_error("Unknown dictionary value type");
        }
    } catch (const std::exception &error) {
        result->DeleteAll();
        setError(-1, error.what());
    }
    return result;
}
asUINT stringSize(const std::string &self) {
    return static_cast<asUINT>(self.size());
}
void stringReserve(asUINT size, std::string &self) {
    if (size > 256 * 1024 * 1024) {
        exception("String reserve exceeds 256 MiB");
        return;
    }
    self.reserve(size);
}
bool stringEmpty(const std::string &self) {
    return self.empty();
}
} // namespace
void registerDictionaryCompat(asIScriptEngine *e) {
    auto method = [&](const char *d, asSFuncPtr f) {
        checked(e->RegisterObjectMethod("dictionary", d, f, asCALL_THISCALL), d);
    };
    method("string[]@ get_keys() const", asMETHOD(CScriptDictionary, GetKeys));
    method("bool is_empty() const", asMETHOD(CScriptDictionary, IsEmpty));
    method("uint get_size() const property", asMETHOD(CScriptDictionary, GetSize));
    method("void delete_all()", asMETHOD(CScriptDictionary, DeleteAll));
    checked(e->RegisterObjectMethod("string", "uint get_size() const property", asFUNCTION(stringSize),
                                    asCALL_CDECL_OBJLAST),
            "string size");
    checked(e->RegisterObjectMethod("string", "void reserve(uint)", asFUNCTION(stringReserve),
                                    asCALL_CDECL_OBJLAST),
            "string reserve");
    checked(e->RegisterObjectMethod("string", "bool is_empty() const", asFUNCTION(stringEmpty),
                                    asCALL_CDECL_OBJLAST),
            "string is_empty");
    global(e, "string serialize(dictionary@+)", serialize);
    global(e, "dictionary@ deserialize(const string &in)", deserialize);
}
} // namespace bgt
