// Legacy BGT formats reconstructed using the MIT-licensed bgt-decomp-tools reference.
// See research/bgt-decomp-tools-LICENSE.txt. These deterministic formats are for compatibility.
#include "runtime.hpp"
#include <windows.h>
#include <algorithm>
#include <array>
#include <bcrypt.h>
#include <charconv>
#include <cstring>
#include <fstream>
#include <sstream>

namespace bgt {
std::string hashBytes(const std::string &bytes, int algorithm) {
    if (algorithm != 1 && algorithm != 2)
        return {};
    BCRYPT_ALG_HANDLE provider = nullptr;
    if (BCryptOpenAlgorithmProvider(
            &provider, algorithm == 1 ? BCRYPT_SHA256_ALGORITHM : BCRYPT_SHA512_ALGORITHM, nullptr, 0) < 0)
        return {};
    std::string output(algorithm == 1 ? 32 : 64, '\0');
    auto status = BCryptHash(provider, nullptr, 0, reinterpret_cast<PUCHAR>(const_cast<char *>(bytes.data())),
                             static_cast<ULONG>(bytes.size()), reinterpret_cast<PUCHAR>(output.data()),
                             static_cast<ULONG>(output.size()));
    BCryptCloseAlgorithmProvider(provider, 0);
    return status < 0 ? std::string{} : output;
}
std::string deriveKey(const std::string &password) {
    auto signedByte = [](int value) { return static_cast<int>(static_cast<signed char>(value & 255)); };
    int seed = 35;
    for (unsigned char c : password)
        if (c >= 128) {
            seed = signedByte(c);
            break;
        }
    seed = signedByte((seed - 4) * seed);
    int low = signedByte(seed - 1);
    auto salt = [&]() {
        std::string value;
        for (int i = 0; i < 98; ++i) {
            int c = low ? low : -18, divisor = seed + c * 2 + 8;
            if (!divisor)
                throw std::runtime_error("Invalid legacy KDF seed");
            c = signedByte(c / divisor);
            if (!c)
                c = signedByte(seed + 99);
            low = c;
            value.push_back(static_cast<char>(c));
        }
        return value;
    };
    auto first = salt(), second = salt();
    auto derived = hashBytes(first + password + second, 2);
    for (size_t i = 0; i < derived.size(); ++i)
        if (derived[i] == 0) {
            auto replacement = static_cast<unsigned char>(-11 * static_cast<int>(i + 1));
            derived[i] = static_cast<char>(replacement ? replacement : 0x83);
        }
    return hashBytes(derived, 1);
}
std::string aes(const std::string &input, const std::string &key, bool decrypt, bool cbc) {
    if (key.size() != 32 || input.size() % 16)
        return {};
    BCRYPT_ALG_HANDLE provider = nullptr;
    BCRYPT_KEY_HANDLE handle = nullptr;
    if (BCryptOpenAlgorithmProvider(&provider, BCRYPT_AES_ALGORITHM, nullptr, 0) < 0)
        return {};
    auto mode = cbc ? BCRYPT_CHAIN_MODE_CBC : BCRYPT_CHAIN_MODE_ECB;
    if (BCryptSetProperty(provider, BCRYPT_CHAINING_MODE,
                          reinterpret_cast<PUCHAR>(const_cast<wchar_t *>(mode)),
                          static_cast<ULONG>((wcslen(mode) + 1) * sizeof(wchar_t)), 0) < 0 ||
        BCryptGenerateSymmetricKey(provider, &handle, nullptr, 0,
                                   reinterpret_cast<PUCHAR>(const_cast<char *>(key.data())), 32, 0) < 0) {
        BCryptCloseAlgorithmProvider(provider, 0);
        return {};
    }
    std::array<unsigned char, 16> iv{};
    std::copy_n(key.begin(), 16, iv.begin());
    std::string output(input.size(), '\0');
    ULONG written = 0;
    auto operation = decrypt ? BCryptDecrypt : BCryptEncrypt;
    auto status =
        operation(handle, reinterpret_cast<PUCHAR>(const_cast<char *>(input.data())),
                  static_cast<ULONG>(input.size()), nullptr, cbc ? iv.data() : nullptr, cbc ? 16 : 0,
                  reinterpret_cast<PUCHAR>(output.data()), static_cast<ULONG>(output.size()), &written, 0);
    BCryptDestroyKey(handle);
    BCryptCloseAlgorithmProvider(provider, 0);
    if (status < 0)
        return {};
    output.resize(written);
    return output;
}
std::string encodeAsset(const std::string &data, const std::string &key) {
    std::string output = "SWCR";
    for (int i = 0; i < 3; ++i)
        for (int shift = 0; shift < 4; ++shift)
            output.push_back(static_cast<char>(data.size() >> (shift * 8)));
    output += aes(std::string(16, '\0'), key, false, false);
    auto padded = data;
    padded.resize((data.size() + 15) & ~size_t(15), '\0');
    output += aes(padded, key, false, false);
    return output;
}
std::optional<std::string> decodeAsset(const std::string &data, const std::string &key, bool force) {
    if (data.rfind("SWCR", 0) != 0)
        return force ? std::nullopt : std::optional<std::string>(data);
    if (data.size() < 32 || (data.size() - 32) % 16 ||
        aes(std::string(16, '\0'), key, false, false) != data.substr(16, 16))
        return std::nullopt;
    auto number = [&](size_t pos) {
        std::uint32_t value = 0;
        for (int i = 0; i < 4; ++i)
            value |= static_cast<std::uint32_t>(static_cast<unsigned char>(data[pos + i])) << (i * 8);
        return value;
    };
    auto length = number(4);
    if (length != number(8) || length != number(12) || length > data.size() - 32)
        return std::nullopt;
    auto output = aes(data.substr(32), key, true, false);
    if (output.size() < length)
        return std::nullopt;
    output.resize(length);
    return output;
}
namespace {
std::string encrypt(const std::string &input, const std::string &password) {
    if (input.empty())
        return {};
    try {
        std::string wrapped = "printf" + std::to_string(input.size());
        wrapped.push_back(0);
        wrapped += input;
        wrapped.resize((wrapped.size() + 15) & ~size_t(15), '\0');
        return aes(wrapped, deriveKey(password), false, true);
    } catch (const std::exception &e) {
        setError(-1, e.what());
        return {};
    }
}
std::string decrypt(const std::string &input, const std::string &password) {
    if (input.empty())
        return {};
    try {
        auto output = aes(input.substr(0, input.size() & ~size_t(15)), deriveKey(password), true, true);
        if (output.rfind("printf", 0) != 0)
            return {};
        auto end = output.find('\0', 6);
        if (end == std::string::npos)
            return {};
        size_t length = 0;
        auto parsed = std::from_chars(output.data() + 6, output.data() + end, length);
        if (parsed.ec != std::errc{} || parsed.ptr != output.data() + end || length > output.size() - end - 1)
            return {};
        return output.substr(end + 1, length);
    } catch (const std::exception &e) {
        setError(-1, e.what());
        return {};
    }
}
std::string addFx(const std::string &input, const std::string &password) {
    if (input.empty())
        return {};
    auto key = hashBytes(password.substr(0, password.find('\0')), 1);
    std::string data = "printf" + std::to_string(input.size());
    data.push_back(0);
    data += input;
    data.resize((data.size() + 15) & ~size_t(15), '\0');
    return aes(data, key, false, true);
}
std::string deleteFx(const std::string &input, const std::string &password) {
    auto key = hashBytes(password.substr(0, password.find('\0')), 1);
    auto data = aes(input.substr(0, input.size() & ~size_t(15)), key, true, true);
    if (data.rfind("printf", 0) != 0)
        return {};
    auto end = data.find('\0', 6);
    if (end == std::string::npos)
        return {};
    size_t size = 0;
    auto parsed = std::from_chars(data.data() + 6, data.data() + end, size);
    return parsed.ec == std::errc{} && size <= data.size() - end - 1 ? data.substr(end + 1, size)
                                                                     : std::string{};
}
std::string hex(const std::string &input) {
    static const char digits[] = "0123456789ABCDEF";
    std::string result;
    result.reserve(input.size() * 2);
    for (unsigned char byte : input) {
        result += digits[byte >> 4];
        result += digits[byte & 15];
    }
    return result;
}
std::string stringHash(const std::string &value, int algorithm, bool binary) {
    auto hash = hashBytes(value, algorithm);
    return binary ? hash : hex(hash);
}
std::string fileHash(const std::string &filename, int algorithm, bool binary) {
    if (algorithm != 1 && algorithm != 2)
        return {};
    std::ifstream input(fs::u8path(filename), std::ios::binary);
    if (!input)
        return {};
    BCRYPT_ALG_HANDLE provider = nullptr;
    BCRYPT_HASH_HANDLE hash = nullptr;
    if (BCryptOpenAlgorithmProvider(
            &provider, algorithm == 1 ? BCRYPT_SHA256_ALGORITHM : BCRYPT_SHA512_ALGORITHM, nullptr, 0) < 0)
        return {};
    if (BCryptCreateHash(provider, &hash, nullptr, 0, nullptr, 0, 0) < 0) {
        BCryptCloseAlgorithmProvider(provider, 0);
        return {};
    }
    std::array<char, 65536> block{};
    bool valid = true;
    while (input) {
        input.read(block.data(), block.size());
        auto count = input.gcount();
        if (count &&
            BCryptHashData(hash, reinterpret_cast<PUCHAR>(block.data()), static_cast<ULONG>(count), 0) < 0) {
            valid = false;
            break;
        }
    }
    if (input.bad())
        valid = false;
    std::string result(algorithm == 1 ? 32 : 64, '\0');
    if (BCryptFinishHash(hash, reinterpret_cast<PUCHAR>(result.data()), static_cast<ULONG>(result.size()),
                         0) < 0)
        valid = false;
    BCryptDestroyHash(hash);
    BCryptCloseAlgorithmProvider(provider, 0);
    return valid ? (binary ? result : hex(result)) : std::string{};
}
bool transformFile(const std::string &source, const std::string &target, const std::string &password,
                   bool inverse) {
    std::ifstream input(fs::u8path(source), std::ios::binary | std::ios::ate);
    if (!input || input.tellg() > 256 * 1024 * 1024)
        return false;
    input.seekg(0);
    std::string data((std::istreambuf_iterator<char>(input)), {});
    std::string result;
    try {
        auto key = deriveKey(password);
        if (inverse) {
            auto decoded = decodeAsset(data, key, true);
            if (!decoded)
                return false;
            result = std::move(*decoded);
        } else
            result = encodeAsset(data, key);
    } catch (...) {
        return false;
    }
    std::ofstream output(fs::u8path(target), std::ios::binary);
    if (!output)
        return false;
    output.write(result.data(), result.size());
    return static_cast<bool>(output);
}
bool fileEncrypt(const std::string &a, const std::string &b, const std::string &p) {
    return transformFile(a, b, p, false);
}
bool fileDecrypt(const std::string &a, const std::string &b, const std::string &p) {
    return transformFile(a, b, p, true);
}
std::string compress(const std::string &value) {
    if (value.empty())
        return {};
    std::array<size_t, 256> frequencies{};
    for (unsigned char byte : value)
        ++frequencies[byte];
    auto escape = static_cast<unsigned char>(std::min_element(frequencies.begin(), frequencies.end()) -
                                             frequencies.begin());
    std::string output(1, static_cast<char>(escape));
    constexpr size_t window = 65536, none = static_cast<size_t>(-1);
    std::vector<size_t> heads(window, none), previous(window, none);
    auto hash = [&](size_t position) {
        return ((static_cast<unsigned char>(value[position]) * 251u +
                 static_cast<unsigned char>(value[position + 1])) *
                    251u +
                static_cast<unsigned char>(value[position + 2])) %
               window;
    };
    auto remember = [&](size_t position) {
        if (position + 2 >= value.size())
            return;
        auto bucket = hash(position);
        previous[position % window] = heads[bucket];
        heads[bucket] = position;
    };
    auto integer = [&](size_t number) {
        unsigned char bytes[10]{};
        int count = 0;
        do {
            bytes[count++] = static_cast<unsigned char>(number & 127);
            number >>= 7;
        } while (number);
        while (count) {
            --count;
            output.push_back(static_cast<char>(bytes[count] | (count ? 128 : 0)));
        }
    };
    for (size_t position = 0; position < value.size();) {
        size_t length = 0, distance = 0;
        if (position + 3 < value.size()) {
            auto candidate = heads[hash(position)];
            for (int attempts = 0;
                 candidate != none && candidate < position && position - candidate < window && attempts < 64;
                 ++attempts) {
                size_t count = 0;
                auto limit = std::min<size_t>(65535, value.size() - position);
                while (count < limit && value[candidate + count] == value[position + count])
                    ++count;
                if (count > length) {
                    length = count;
                    distance = position - candidate;
                }
                auto next = previous[candidate % window];
                if (next >= candidate)
                    break;
                candidate = next;
            }
        }
        auto encodedSize = [](size_t number) {
            size_t count = 1;
            while (number >= 128) {
                number >>= 7;
                ++count;
            }
            return count;
        };
        if (length >= 4 && 1 + encodedSize(length) + encodedSize(distance) < length) {
            output.push_back(static_cast<char>(escape));
            integer(length);
            integer(distance);
            for (size_t i = 0; i < length; ++i)
                remember(position + i);
            position += length;
        } else {
            auto byte = static_cast<unsigned char>(value[position]);
            output.push_back(static_cast<char>(byte));
            if (byte == escape)
                output.push_back(0);
            remember(position++);
        }
    }
    return output + " " + std::to_string(value.size());
}
std::string decompress(const std::string &value) {
    if (value.empty())
        return {};
    auto delimiter = value.rfind(' ');
    if (delimiter == std::string::npos || !delimiter)
        return {};
    size_t length = 0;
    auto parsed = std::from_chars(value.data() + delimiter + 1, value.data() + value.size(), length);
    if (parsed.ec != std::errc{} || length > 256 * 1024 * 1024)
        return {};
    unsigned char escape = value[0];
    std::string result;
    result.reserve(length);
    size_t position = 1;
    auto integer = [&]() -> size_t {
        size_t number = 0;
        for (int i = 0; i < 5; ++i) {
            if (position >= delimiter)
                throw std::runtime_error("Truncated compressed data");
            unsigned char byte = value[position++];
            number = (number << 7) | (byte & 127);
            if (!(byte & 128))
                return number;
        }
        throw std::runtime_error("Invalid compression integer");
    };
    try {
        while (position < delimiter) {
            unsigned char byte = value[position++];
            if (byte != escape)
                result.push_back(static_cast<char>(byte));
            else if (position < delimiter && value[position] == 0) {
                ++position;
                result.push_back(static_cast<char>(escape));
            } else {
                size_t count = integer(), distance = integer();
                if (!distance || distance > result.size() || count > length - result.size())
                    return {};
                for (size_t i = 0; i < count; ++i)
                    result.push_back(result[result.size() - distance]);
            }
            if (result.size() > length)
                return {};
        }
    } catch (...) {
        return {};
    }
    return result.size() == length ? result : std::string{};
}
} // namespace
void registerCrypto(asIScriptEngine *e) {
    global(e, "string string_encrypt(const string &in,const string &in)", encrypt);
    global(e, "string string_decrypt(const string &in,const string &in)", decrypt);
    global(e, "bool file_encrypt(const string &in,const string &in,const string &in)", fileEncrypt);
    global(e, "bool file_decrypt(const string &in,const string &in,const string &in)", fileDecrypt);
    global(e, "string string_hash(const string &in,int,bool binary=false)", stringHash);
    global(e, "string file_hash(const string &in,int,bool binary=false)", fileHash);
    global(e, "string string_compress(const string &in)", compress);
    global(e, "string string_decompress(const string &in)", decompress);
    global(e, "string add_fx(const string &in,const string &in)", addFx);
    global(e, "string delete_fx(const string &in,const string &in)", deleteFx);
}
} // namespace bgt
