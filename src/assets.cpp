#include "runtime.hpp"
#include <array>
#include <fstream>
#include <map>
#include <memory>
#include <windows.h>

namespace bgt {
namespace {
std::string key;
bool forceEncryption = false;
struct Entry {
    std::string name;
    std::uint64_t offset;
    std::uint32_t size, flags;
};
class Pack {
    mutable std::atomic<int> refs{1};
    mutable std::fstream file;
    mutable std::vector<Entry> entries;
    mutable bool writing = false;
    mutable std::string embedded;
    static bool read32(std::istream &input, std::uint32_t &value) {
        unsigned char bytes[4]{};
        input.read(reinterpret_cast<char *>(bytes), 4);
        value = bytes[0] | (bytes[1] << 8) | (bytes[2] << 16) | (static_cast<std::uint32_t>(bytes[3]) << 24);
        return static_cast<bool>(input);
    }
    static void write32(std::ostream &output, std::uint32_t value) {
        for (int i = 0; i < 4; ++i)
            output.put(static_cast<char>(value >> (i * 8)));
    }

  public:
    ~Pack() {
        close();
    }
    void addRef() const {
        ++refs;
    }
    void release() const {
        if (--refs == 0)
            delete this;
    }
    bool open(const std::string &name) const {
        if (!name.empty() && name[0] == '*') {
            close();
            if (active->embeddedPacks.empty())
                return false;
            auto found =
                name.size() == 1 ? active->embeddedPacks.begin() : active->embeddedPacks.find(name.substr(1));
            if (found == active->embeddedPacks.end())
                return false;
            embedded = found->second;
            size_t position = 16;
            auto number = [&](size_t offset) {
                if (offset + 4 > embedded.size())
                    throw std::runtime_error("Truncated embedded pack");
                std::uint32_t value = 0;
                for (int i = 0; i < 4; ++i)
                    value |= static_cast<std::uint32_t>(static_cast<unsigned char>(embedded[offset + i]))
                             << (8 * i);
                return value;
            };
            try {
                if (embedded.size() < 16 || embedded.substr(0, 4) != "SFPv" || number(4) != 1) {
                    close();
                    return false;
                }
                auto count = number(8);
                if (count > 1000000) {
                    close();
                    return false;
                }
                for (std::uint32_t i = 0; i < count; ++i) {
                    if (position + 16 > embedded.size() || embedded.compare(position, 4, "SFPv") != 0) {
                        close();
                        return false;
                    }
                    auto length = number(position + 4), flags = number(position + 8),
                         size = number(position + 12);
                    position += 16;
                    if (length > embedded.size() - position || size > embedded.size() - position - length) {
                        close();
                        return false;
                    }
                    auto name = embedded.substr(position, length);
                    position += length;
                    entries.push_back({name, position, size, flags});
                    position += size;
                }
                return true;
            } catch (...) {
                close();
                return false;
            }
        }
        close();
        file.open(fs::u8path(name), std::ios::binary | std::ios::in);
        if (!file)
            return false;
        file.seekg(0, std::ios::end);
        auto total = file.tellg();
        file.seekg(0);
        char magic[4]{};
        file.read(magic, 4);
        std::uint32_t version = 0, count = 0, reserved = 0;
        if (std::string(magic, 4) != "SFPv" || !read32(file, version) || !read32(file, count) ||
            !read32(file, reserved) || version != 1 || count > 1000000) {
            close();
            return false;
        }
        for (std::uint32_t i = 0; i < count; ++i) {
            file.read(magic, 4);
            std::uint32_t length = 0, flags = 0, size = 0;
            if (std::string(magic, 4) != "SFPv" || !read32(file, length) || !read32(file, flags) ||
                !read32(file, size) || length > 1024 * 1024 || size > 256 * 1024 * 1024) {
                close();
                return false;
            }
            std::string name(length, '\0');
            file.read(name.data(), length);
            auto position = file.tellg();
            if (!file || position < 0 || position > total ||
                size > static_cast<std::uint64_t>(total - position)) {
                close();
                return false;
            }
            entries.push_back({name, static_cast<std::uint64_t>(position), size, flags});
            file.seekg(size, std::ios::cur);
        }
        return true;
    }
    bool create(const std::string &name) const {
        close();
        file.open(fs::u8path(name), std::ios::binary | std::ios::in | std::ios::out | std::ios::trunc);
        if (!file)
            return false;
        file.write("SFPv", 4);
        write32(file, 1);
        write32(file, 0);
        write32(file, 0);
        file.flush();
        writing = true;
        return static_cast<bool>(file);
    }
    bool exists(const std::string &name) const {
        for (const auto &item : entries)
            if (item.name == name)
                return true;
        return false;
    }
    std::optional<std::string> raw(const std::string &name) const {
        if (!embedded.empty()) {
            for (const auto &item : entries)
                if (item.name == name)
                    return embedded.substr(static_cast<size_t>(item.offset), item.size);
            return std::nullopt;
        }
        if (!file.is_open())
            return std::nullopt;
        for (const auto &item : entries)
            if (item.name == name) {
                file.clear();
                file.seekg(item.offset);
                std::string value(item.size, '\0');
                file.read(value.data(), value.size());
                if (!file)
                    return std::nullopt;
                return value;
            }
        return std::nullopt;
    }
    std::optional<std::string> read(const std::string &name) const {
        auto value = raw(name);
        if (!value)
            return std::nullopt;
        return decodeAsset(*value, key, false);
    }
    bool add(const std::string &filename, const std::string &name) const {
        if (!writing || exists(name) || name.size() > 1024 * 1024)
            return false;
        std::ifstream source(fs::u8path(filename), std::ios::binary | std::ios::ate);
        if (!source || source.tellg() > 256 * 1024 * 1024)
            return false;
        source.seekg(0);
        std::string bytes((std::istreambuf_iterator<char>(source)), {});
        file.clear();
        file.seekp(0, std::ios::end);
        file.write("SFPv", 4);
        write32(file, static_cast<std::uint32_t>(name.size()));
        write32(file, 0);
        write32(file, static_cast<std::uint32_t>(bytes.size()));
        file.write(name.data(), name.size());
        auto position = file.tellp();
        file.write(bytes.data(), bytes.size());
        entries.push_back(
            {name, static_cast<std::uint64_t>(position), static_cast<std::uint32_t>(bytes.size()), 0});
        file.seekp(8);
        write32(file, static_cast<std::uint32_t>(entries.size()));
        file.flush();
        return static_cast<bool>(file);
    }
    bool extract(const std::string &name, const std::string &destination) const {
        auto bytes = read(name);
        if (!bytes)
            return false;
        std::ofstream output(fs::u8path(destination), std::ios::binary);
        output.write(bytes->data(), bytes->size());
        return static_cast<bool>(output);
    }
    void *getFile(const std::string &name) const {
        return fileFromMemory(read(name));
    }
    CScriptArray *list() const {
        std::vector<std::string> names;
        for (const auto &item : entries)
            names.push_back(item.name);
        return stringArray(names);
    }
    bool close() const {
        if (file.is_open())
            file.close();
        file.clear();
        embedded.clear();
        entries.clear();
        writing = false;
        return true;
    }
    double count() const {
        return static_cast<double>(entries.size());
    }
};
Pack *factory() {
    return new Pack;
}
std::shared_ptr<Pack> storage;
std::string storageName;
bool setKey(const std::string &password, bool force) {
    try {
        key = deriveKey(password);
        forceEncryption = force;
        return true;
    } catch (const std::exception &e) {
        setError(-1, e.what());
        return false;
    }
}
} // namespace
bool setAssetStorage(const std::string &name) {
    if (name.empty()) {
        storage.reset();
        storageName.clear();
        return true;
    }
    auto replacement = std::make_shared<Pack>();
    if (!replacement->open(name)) {
        setError(-1, "Cannot open sound pack: " + name);
        return false;
    }
    storage = replacement;
    storageName = name;
    return true;
}
std::string assetStorage() {
    return storageName;
}
std::optional<std::string> assetData(const std::string &name) {
    std::optional<std::string> bytes;
    if (storage)
        bytes = storage->raw(name);
    else {
        std::ifstream file(fs::u8path(name), std::ios::binary | std::ios::ate);
        if (file && file.tellg() <= 256 * 1024 * 1024) {
            file.seekg(0);
            bytes = std::string((std::istreambuf_iterator<char>(file)), {});
        }
    }
    if (!bytes)
        return std::nullopt;
    return decodeAsset(*bytes, key, forceEncryption);
}
bool assetNeedsMemory(const std::string &name) {
    if (storage || forceEncryption)
        return true;
    std::ifstream file(fs::u8path(name), std::ios::binary);
    char marker[4]{};
    file.read(marker, 4);
    return std::string(marker, 4) == "SWCR";
}
void shutdownAssets() {
    storage.reset();
    storageName.clear();
    key.clear();
    forceEncryption = false;
}
void registerAssets(asIScriptEngine *e) {
    checked(e->RegisterObjectType("pack_file", 0, asOBJ_REF), "pack_file");
    checked(e->RegisterObjectBehaviour("pack_file", asBEHAVE_FACTORY, "pack_file@ f()", asFUNCTION(factory),
                                       asCALL_CDECL),
            "pack factory");
    checked(e->RegisterObjectBehaviour("pack_file", asBEHAVE_ADDREF, "void f()", asMETHOD(Pack, addRef),
                                       asCALL_THISCALL),
            "pack addref");
    checked(e->RegisterObjectBehaviour("pack_file", asBEHAVE_RELEASE, "void f()", asMETHOD(Pack, release),
                                       asCALL_THISCALL),
            "pack release");
    auto method = [&](const char *d, asSFuncPtr f) {
        checked(e->RegisterObjectMethod("pack_file", d, f, asCALL_THISCALL), d);
    };
    method("bool open(const string &in) const", asMETHOD(Pack, open));
    method("bool create(const string &in) const", asMETHOD(Pack, create));
    method("bool add_file(const string &in,const string &in) const", asMETHOD(Pack, add));
    method("bool extract_file(const string &in,const string &in) const", asMETHOD(Pack, extract));
    method("file@ get_file(const string &in) const", asMETHOD(Pack, getFile));
    method("bool file_exists(const string &in) const", asMETHOD(Pack, exists));
    method("string[]@ list_files() const", asMETHOD(Pack, list));
    method("bool close() const", asMETHOD(Pack, close));
    method("double get_file_count() const property", asMETHOD(Pack, count));
    global(e, "bool set_sound_decryption_key(const string &in,bool force_encryption=false)", setKey);
}
} // namespace bgt
