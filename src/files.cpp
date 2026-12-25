#include "runtime.hpp"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <limits>
#include <windows.h>

namespace bgt {
namespace {
class File {
    mutable std::atomic<int> refs{1};
    mutable FILE *stream = nullptr;
    mutable bool memoryMode = false;
    mutable std::string memory;
    mutable size_t cursor = 0;

  public:
    void memorySource(const std::optional<std::string> &value) {
        close();
        if (value) {
            memory = *value;
            memoryMode = true;
        }
    }
    ~File() {
        close();
    }
    void addRef() const {
        ++refs;
    }
    void release() const {
        if (--refs == 0)
            delete this;
    }
    bool open(const std::string &filename, const std::string &mode) const {
        close();
        static const std::vector<std::string> valid{"r",   "rb",  "r+", "rb+", "r+b", "w",   "wb", "w+",
                                                    "wb+", "w+b", "a",  "ab",  "a+",  "ab+", "a+b"};
        if (std::find(valid.begin(), valid.end(), mode) == valid.end()) {
            setError(ERROR_INVALID_PARAMETER, "Invalid file mode");
            return false;
        }
        stream = _wfopen(wide(filename).c_str(), wide(mode).c_str());
        if (!stream)
            setError(errno, "Cannot open file: " + filename);
        return stream != nullptr;
    }
    bool close() const {
        if (memoryMode) {
            memoryMode = false;
            memory.clear();
            cursor = 0;
            return true;
        }
        if (!stream)
            return false;
        auto *previous = stream;
        stream = nullptr;
        return std::fclose(previous) == 0;
    }
    double size() const {
        if (memoryMode)
            return static_cast<double>(memory.size());
        if (!stream)
            return 0;
        auto pos = _ftelli64(stream);
        if (pos < 0 || _fseeki64(stream, 0, SEEK_END))
            return 0;
        auto length = _ftelli64(stream);
        _fseeki64(stream, pos, SEEK_SET);
        return static_cast<double>(length);
    }
    double position() const {
        return memoryMode ? static_cast<double>(cursor) : stream ? static_cast<double>(_ftelli64(stream)) : 0;
    }
    bool active() const {
        return memoryMode || stream != nullptr;
    }
    bool eof() const {
        return !active() || position() >= size();
    }
    std::string read(double bytes) const {
        if (memoryMode) {
            if (!std::isfinite(bytes) || bytes < 0)
                return {};
            auto count =
                bytes == 0
                    ? memory.size() - cursor
                    : static_cast<size_t>(std::min(bytes, static_cast<double>(memory.size() - cursor)));
            auto result = memory.substr(cursor, count);
            cursor += count;
            return result;
        }
        if (!stream || !std::isfinite(bytes) || bytes < 0)
            return {};
        double count = bytes == 0 ? size() - position() : std::min(bytes, size() - position());
        if (count < 0 || count > 256 * 1024 * 1024) {
            exception("File read exceeds 256 MiB");
            return {};
        }
        std::string value(static_cast<size_t>(count), '\0');
        value.resize(std::fread(value.data(), 1, value.size(), stream));
        return value;
    }
    std::string readUntil(const std::string &delimiter, bool includeDelimiter) const {
        if (memoryMode) {
            if (delimiter.empty())
                return {};
            auto end = memory.find(delimiter, cursor);
            auto stop = end == std::string::npos ? memory.size() : end;
            auto result = memory.substr(
                cursor,
                stop - cursor + (end != std::string::npos && includeDelimiter ? delimiter.size() : 0));
            cursor = end == std::string::npos ? memory.size() : end + delimiter.size();
            return result;
        }
        if (!stream || delimiter.empty())
            return {};
        std::string value;
        int byte;
        while ((byte = std::fgetc(stream)) != EOF) {
            value.push_back(static_cast<char>(byte));
            if (value.size() >= delimiter.size() &&
                value.compare(value.size() - delimiter.size(), delimiter.size(), delimiter) == 0) {
                if (!includeDelimiter)
                    value.resize(value.size() - delimiter.size());
                break;
            }
            if (value.size() > 256 * 1024 * 1024) {
                exception("File read exceeds 256 MiB");
                break;
            }
        }
        return value;
    }
    double write(const std::string &value) const {
        if (!stream)
            return 0;
        auto count = std::fwrite(value.data(), 1, value.size(), stream);
        std::fflush(stream);
        return static_cast<double>(count);
    }
    bool seek(double value) const {
        if (memoryMode) {
            if (!std::isfinite(value) || value < 0 || value > memory.size())
                return false;
            cursor = static_cast<size_t>(value);
            return true;
        }
        return stream && std::isfinite(value) && value >= 0 &&
               value <= static_cast<double>(std::numeric_limits<std::int64_t>::max()) &&
               _fseeki64(stream, static_cast<std::int64_t>(value), SEEK_SET) == 0;
    }
};
File *factory() {
    return new File;
}
bool fileExists(const std::string &path) {
    std::error_code error;
    return fs::is_regular_file(fs::u8path(path), error);
}
bool directoryExists(const std::string &path) {
    std::error_code error;
    return fs::is_directory(fs::u8path(path), error);
}
bool fileDelete(const std::string &path) {
    std::error_code error;
    auto p = fs::u8path(path);
    return fs::is_regular_file(p, error) && fs::remove(p, error);
}
bool directoryDelete(const std::string &path) {
    std::error_code error;
    auto p = fs::u8path(path);
    return fs::is_directory(p, error) && fs::remove(p, error);
}
bool directoryCreate(const std::string &path) {
    std::error_code error;
    return fs::create_directories(fs::u8path(path), error);
}
bool fileCopy(const std::string &from, const std::string &to, bool overwrite) {
    std::error_code error;
    return fs::copy_file(fs::u8path(from), fs::u8path(to),
                         overwrite ? fs::copy_options::overwrite_existing : fs::copy_options::none, error);
}
CScriptArray *findFiles(const std::string &pattern) {
    WIN32_FIND_DATAW item{};
    auto handle = FindFirstFileW(wide(pattern).c_str(), &item);
    std::vector<std::string> names;
    if (handle != INVALID_HANDLE_VALUE) {
        do {
            if (!(item.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY))
                names.push_back(utf8(item.cFileName));
        } while (FindNextFileW(handle, &item));
        FindClose(handle);
    }
    std::sort(names.begin(), names.end());
    return stringArray(names);
}
CScriptArray *findDirectories(const std::string &pattern) {
    WIN32_FIND_DATAW item{};
    auto handle = FindFirstFileW(wide(pattern).c_str(), &item);
    std::vector<std::string> names;
    if (handle != INVALID_HANDLE_VALUE) {
        do {
            std::wstring name = item.cFileName;
            if ((item.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) && name != L"." && name != L"..")
                names.push_back(utf8(name));
        } while (FindNextFileW(handle, &item));
        FindClose(handle);
    }
    std::sort(names.begin(), names.end());
    return stringArray(names);
}
} // namespace
void *fileFromMemory(const std::optional<std::string> &data) {
    auto *file = new File;
    file->memorySource(data);
    return file;
}
void registerFiles(asIScriptEngine *e) {
    global(e, "bool file_exists(const string &in)", fileExists);
    global(e, "bool directory_exists(const string &in)", directoryExists);
    global(e, "bool file_delete(const string &in)", fileDelete);
    global(e, "bool directory_delete(const string &in)", directoryDelete);
    global(e, "bool directory_create(const string &in)", directoryCreate);
    global(e, "bool file_copy(const string &in,const string &in,bool overwrite=false)", fileCopy);
    global(e, "string[]@ find_files(const string &in)", findFiles);
    global(e, "string[]@ find_directories(const string &in)", findDirectories);
    checked(e->RegisterObjectType("file", 0, asOBJ_REF), "file");
    checked(
        e->RegisterObjectBehaviour("file", asBEHAVE_FACTORY, "file@ f()", asFUNCTION(factory), asCALL_CDECL),
        "file factory");
    checked(e->RegisterObjectBehaviour("file", asBEHAVE_ADDREF, "void f()", asMETHOD(File, addRef),
                                       asCALL_THISCALL),
            "file addref");
    checked(e->RegisterObjectBehaviour("file", asBEHAVE_RELEASE, "void f()", asMETHOD(File, release),
                                       asCALL_THISCALL),
            "file release");
    const auto method = [&](const char *declaration, asSFuncPtr pointer) {
        checked(e->RegisterObjectMethod("file", declaration, pointer, asCALL_THISCALL), declaration);
    };
    method("bool open(const string &in,const string &in) const", asMETHOD(File, open));
    method("bool close() const", asMETHOD(File, close));
    method("string read(double bytes=0) const", asMETHOD(File, read));
    method("string read_until(const string &in,bool include_delimiter=false) const",
           asMETHOD(File, readUntil));
    method("double write(const string &in) const", asMETHOD(File, write));
    method("bool seek(double) const", asMETHOD(File, seek));
    method("double get_size() const property", asMETHOD(File, size));
    method("double get_position() const property", asMETHOD(File, position));
    method("bool get_active() const property", asMETHOD(File, active));
    method("bool get_reached_end() const property", asMETHOD(File, eof));
}
} // namespace bgt
