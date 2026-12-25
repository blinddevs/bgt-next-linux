#include "runtime.hpp"
#include <cstdio>
#include <new>
#include <windows.h>
#include <algorithm>
#include <cctype>
#include <charconv>
#include <cmath>
#include <iomanip>
#include <limits>
#include <numeric>
#include <sstream>
#include <wincrypt.h>

namespace bgt {
namespace {
double length(const std::string &value) {
    return static_cast<double>(value.size());
}
std::string left(const std::string &value, asUINT count) {
    return value.substr(0, count);
}
std::string right(const std::string &value, asUINT count) {
    return value.substr(value.size() - std::min<size_t>(count, value.size()));
}
std::string mid(const std::string &value, asUINT start, asUINT count) {
    if (start > 0)
        --start;
    if (start > value.size())
        return {};
    return value.substr(start, count);
}
std::string trimLeft(const std::string &value, asUINT count) {
    return value.substr(std::min<size_t>(count, value.size()));
}
std::string trimRight(const std::string &value, asUINT count) {
    return value.substr(0, value.size() - std::min<size_t>(count, value.size()));
}
std::string reversed(std::string value) {
    std::reverse(value.begin(), value.end());
    return value;
}
std::string upper(std::string value) {
    for (char &byte : value)
        if (byte >= 'a' && byte <= 'z')
            byte -= 32;
    return value;
}
std::string lower(std::string value) {
    for (char &byte : value)
        if (byte >= 'A' && byte <= 'Z')
            byte += 32;
    return value;
}
int contains(const std::string &value, const std::string &query, int occurrence) {
    if (occurrence < 1 || query.empty())
        return -1;
    size_t offset = 0, result = std::string::npos;
    for (int i = 0; i < occurrence; ++i) {
        result = value.find(query, offset);
        if (result == std::string::npos)
            return -1;
        offset = result + query.size();
    }
    return static_cast<int>(result);
}
std::string replace(std::string value, const std::string &query, const std::string &replacement,
                    bool replaceAll) {
    if (query.empty())
        return value;
    size_t offset = 0;
    while ((offset = value.find(query, offset)) != std::string::npos) {
        value.replace(offset, query.size(), replacement);
        offset += replacement.size();
        if (!replaceAll)
            break;
    }
    return value;
}
template <int (*Predicate)(int)> bool classification(const std::string &value) {
    return !value.empty() &&
           std::all_of(value.begin(), value.end(), [](unsigned char byte) { return Predicate(byte) != 0; });
}
double toNumber(const std::string &value) {
    try {
        return std::stod(value);
    } catch (...) {
        return 0;
    }
}
std::string numberHex(double value) {
    if (!std::isfinite(value) || value < 0 ||
        value > static_cast<double>(std::numeric_limits<asQWORD>::max()))
        return {};
    std::ostringstream out;
    out << std::hex << static_cast<asQWORD>(value);
    return out.str();
}
double hexNumber(const std::string &value) {
    try {
        return static_cast<double>(std::stoull(value, nullptr, 16));
    } catch (...) {
        return 0;
    }
}
double ascii(const std::string &value) {
    return value.empty() ? 0 : static_cast<unsigned char>(value[0]);
}
std::string character(double value) {
    if (!std::isfinite(value) || value < 0 || value > 255)
        return {};
    return std::string(1, static_cast<char>(value));
}
std::string hex(const std::string &value) {
    const char digits[] = "0123456789ABCDEF";
    std::string result;
    result.reserve(value.size() * 2);
    for (unsigned char byte : value) {
        result.push_back(digits[byte >> 4]);
        result.push_back(digits[byte & 15]);
    }
    return result;
}
int nibble(char value) {
    if (value >= '0' && value <= '9')
        return value - '0';
    if (value >= 'a' && value <= 'f')
        return value - 'a' + 10;
    if (value >= 'A' && value <= 'F')
        return value - 'A' + 10;
    return -1;
}
std::string unhex(const std::string &value) {
    if (value.size() % 2)
        return {};
    std::string result;
    for (size_t i = 0; i < value.size(); i += 2) {
        int a = nibble(value[i]), b = nibble(value[i + 1]);
        if (a < 0 || b < 0)
            return {};
        result.push_back(static_cast<char>((a << 4) | b));
    }
    return result;
}
CScriptArray *split(const std::string &value, const std::string &delimiter, bool whole) {
    std::vector<std::string> result;
    if (delimiter.empty()) {
        result.push_back(value);
        return stringArray(result);
    }
    size_t start = 0, position;
    while ((position = whole ? value.find(delimiter, start) : value.find_first_of(delimiter, start)) !=
           std::string::npos) {
        result.push_back(value.substr(start, position - start));
        start = position + (whole ? delimiter.size() : 1);
    }
    result.push_back(value.substr(start));
    return stringArray(result);
}
int distance(const std::string &a, const std::string &b) {
    std::vector<int> row(b.size() + 1), next(b.size() + 1);
    std::iota(row.begin(), row.end(), 0);
    for (size_t i = 0; i < a.size(); ++i) {
        next[0] = static_cast<int>(i + 1);
        for (size_t j = 0; j < b.size(); ++j)
            next[j + 1] = std::min({next[j] + 1, row[j + 1] + 1, row[j] + (a[i] != b[j])});
        row.swap(next);
    }
    return row.back();
}
std::string base64Encode(const std::string &value) {
    DWORD count = 0;
    if (!CryptBinaryToStringA(reinterpret_cast<const BYTE *>(value.data()), static_cast<DWORD>(value.size()),
                              CRYPT_STRING_BASE64 | CRYPT_STRING_NOCRLF, nullptr, &count))
        return {};
    std::string result(count, '\0');
    if (!CryptBinaryToStringA(reinterpret_cast<const BYTE *>(value.data()), static_cast<DWORD>(value.size()),
                              CRYPT_STRING_BASE64 | CRYPT_STRING_NOCRLF, result.data(), &count))
        return {};
    if (count && result[count - 1] == '\0')
        --count;
    result.resize(count);
    return result;
}
std::string base64Decode(const std::string &value) {
    DWORD count = 0;
    if (!CryptStringToBinaryA(value.data(), static_cast<DWORD>(value.size()), CRYPT_STRING_BASE64, nullptr,
                              &count, nullptr, nullptr))
        return {};
    std::string result(count, '\0');
    if (!CryptStringToBinaryA(value.data(), static_cast<DWORD>(value.size()), CRYPT_STRING_BASE64,
                              reinterpret_cast<BYTE *>(result.data()), &count, nullptr, nullptr))
        return {};
    result.resize(count);
    return result;
}
asDWORD crc32(const std::string &value) {
    asDWORD result = 0xffffffff;
    for (unsigned char byte : value) {
        result ^= byte;
        for (int bit = 0; bit < 8; ++bit)
            result = (result >> 1) ^ (0xedb88320u & (0u - (result & 1)));
    }
    return ~result;
}
std::string words(int value, bool includeAnd) {
    static const char *small[] = {"zero",    "one",     "two",       "three",    "four",
                                  "five",    "six",     "seven",     "eight",    "nine",
                                  "ten",     "eleven",  "twelve",    "thirteen", "fourteen",
                                  "fifteen", "sixteen", "seventeen", "eighteen", "nineteen"};
    static const char *tens[] = {"",      "",      "twenty",  "thirty", "forty",
                                 "fifty", "sixty", "seventy", "eighty", "ninety"};
    if (value < 0)
        return "minus " + words(-value, includeAnd);
    if (value < 20)
        return small[value];
    if (value < 100)
        return std::string(tens[value / 10]) + (value % 10 ? " " + words(value % 10, includeAnd) : "");
    int scale = value >= 1000000 ? 1000000 : value >= 1000 ? 1000 : 100;
    const char *name = scale == 100 ? "hundred" : scale == 1000 ? "thousand" : "million";
    return words(value / scale, includeAnd) + " " + name +
           (value % scale
                ? ((includeAnd && value % scale < 100) ? " and " : " ") + words(value % scale, includeAnd)
                : "");
}
std::string numberWords(double value, bool includeAnd) {
    if (!std::isfinite(value) || value < -999999999 || value > 999999999)
        return {};
    return words(static_cast<int>(value), includeAnd);
}
std::string indexGet(asUINT index, const std::string &self) {
    if (index >= self.size()) {
        setError(-1, "String index out of range");
        return {};
    }
    return self.substr(index, 1);
}
void indexSet(asUINT index, const std::string &value, std::string &self) {
    if (index >= self.size()) {
        setError(-1, "String index out of range");
        return;
    }
    self[index] = value.empty() ? '\0' : value[0];
}
} // namespace
std::string base64EncodeValue(const std::string &data) {
    return base64Encode(data);
}
std::string base64DecodeValue(const std::string &data) {
    return base64Decode(data);
}
namespace {
// bgt-next: BGT accepts string(double) and string(uint) as constructors. They are
// not in the 1.3 reference but the shipped binary has them and real games use
// them, so the binary is the referee here.
void stringFromDouble(double value, std::string *self) {
    if (!self)
        return;
    char buffer[64];
    if (value == static_cast<double>(static_cast<long long>(value)))
        std::snprintf(buffer, sizeof(buffer), "%lld", static_cast<long long>(value));
    else
        std::snprintf(buffer, sizeof(buffer), "%.6g", value);
    new (self) std::string(buffer);
}
// bgt-next: BGT also accepts string(bool), which decompiled games use for
// boolean-to-text. BGT spells the result "true" and "false".
void stringFromBool(bool value, std::string *self) {
    if (!self)
        return;
    new (self) std::string(value ? "true" : "false");
}
void stringFromUInt(asQWORD value, std::string *self) {
    if (!self)
        return;
    char buffer[32];
    std::snprintf(buffer, sizeof(buffer), "%llu", static_cast<unsigned long long>(value));
    new (self) std::string(buffer);
}
} // namespace
void registerStrings(asIScriptEngine *e) {
    checked(e->RegisterObjectBehaviour("string", asBEHAVE_CONSTRUCT, "void f(double)", asFUNCTION(stringFromDouble),
                                       asCALL_CDECL_OBJLAST),
            "string(double)");
    checked(e->RegisterObjectBehaviour("string", asBEHAVE_CONSTRUCT, "void f(uint64)", asFUNCTION(stringFromUInt),
                                       asCALL_CDECL_OBJLAST),
            "string(uint)");
    checked(e->RegisterObjectBehaviour("string", asBEHAVE_CONSTRUCT, "void f(bool)", asFUNCTION(stringFromBool),
                                       asCALL_CDECL_OBJLAST),
            "string(bool)");
    checked(e->RegisterObjectMethod("string", "string get_opIndex(uint) const property", asFUNCTION(indexGet),
                                    asCALL_CDECL_OBJLAST),
            "string index get");
    checked(e->RegisterObjectMethod("string", "void set_opIndex(uint,const string &in) property",
                                    asFUNCTION(indexSet), asCALL_CDECL_OBJLAST),
            "string index set");
    global(e, "double string_len(const string &in)", length);
    global(e, "string string_left(const string &in,uint)", left);
    global(e, "string string_right(const string &in,uint)", right);
    global(e, "string string_mid(const string &in,uint,uint)", mid);
    global(e, "string string_trim_left(const string &in,uint)", trimLeft);
    global(e, "string string_trim_right(const string &in,uint)", trimRight);
    global(e, "string string_reverse(string)", reversed);
    global(e, "string string_to_upper_case(string)", upper);
    global(e, "string string_to_lower_case(string)", lower);
    global(e, "int string_contains(const string &in,const string &in,int occurrence=1)", contains);
    global(e, "string string_replace(string,const string &in,const string &in,bool replace_all=true)",
           replace);
    global(e, "bool string_is_digits(const string &in)", classification<std::isdigit>);
    global(e, "bool string_is_alphabetic(const string &in)", classification<std::isalpha>);
    global(e, "bool string_is_alphanumeric(const string &in)", classification<std::isalnum>);
    global(e, "bool string_is_upper_case(const string &in)", classification<std::isupper>);
    global(e, "bool string_is_lower_case(const string &in)", classification<std::islower>);
    global(e, "double string_to_number(const string &in)", toNumber);
    global(e, "string number_to_hex_string(double)", numberHex);
    global(e, "double hex_string_to_number(const string &in)", hexNumber);
    global(e, "double character_to_ascii(const string &in)", ascii);
    global(e, "string ascii_to_character(double)", character);
    global(e, "string string_to_hex(const string &in)", hex);
    global(e, "string hex_to_string(const string &in)", unhex);
    global(e, "string[]@ string_split(const string &in,const string &in,bool require_full_delimiter=true)",
           split);
    global(e, "int string_distance(const string &in,const string &in)", distance);
    global(e, "string string_base64_encode(const string &in)", base64Encode);
    global(e, "string string_base64_decode(const string &in)", base64Decode);
    global(e, "uint crc32(const string &in)", crc32);
    global(e, "string number_to_words(double,bool include_and=false)", numberWords);
}
} // namespace bgt
