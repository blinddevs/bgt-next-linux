#include "runtime.hpp"
#ifndef _WIN32
#include <csignal>
#include <cstdio>
#include <execinfo.h>
#include <unistd.h>
#endif
#include <windows.h>
#ifndef _WIN32
#include <sys/stat.h>
#endif
#include <array>
#include <bcrypt.h>
#include <cstring>
#include <fstream>
#include <iostream>
#include <limits>
#include <span>

namespace {
constexpr std::array<char, 16> magic{'B', 'G', 'T', 'N', 'E', 'X', 'T', '_',
                                     'P', 'A', 'Y', 'L', 'O', 'A', 'D', '1'};
constexpr std::uint64_t maxPayload = 256ull * 1024 * 1024;
struct Footer {
    std::array<char, 16> marker;
    std::uint64_t bytes;
    std::array<unsigned char, 32> hash;
};
static_assert(sizeof(Footer) == 56);
std::array<unsigned char, 32> sha256(std::span<const unsigned char> data) {
    std::array<unsigned char, 32> digest{};
    BCRYPT_ALG_HANDLE algorithm = nullptr;
    if (BCryptOpenAlgorithmProvider(&algorithm, BCRYPT_SHA256_ALGORITHM, nullptr, 0) < 0)
        throw std::runtime_error("Cannot initialize SHA256");
    auto status =
        BCryptHash(algorithm, nullptr, 0, const_cast<PUCHAR>(data.data()), static_cast<ULONG>(data.size()),
                   digest.data(), static_cast<ULONG>(digest.size()));
    BCryptCloseAlgorithmProvider(algorithm, 0);
    if (status < 0)
        throw std::runtime_error("SHA256 failed");
    return digest;
}
struct Bytecode : asIBinaryStream {
    std::vector<unsigned char> bytes;
    size_t position = 0;
    int Read(void *destination, asUINT count) override {
        if (position > bytes.size() || count > bytes.size() - position)
            return -1;
        std::memcpy(destination, bytes.data() + position, count);
        position += count;
        return 0;
    }
    int Write(const void *source, asUINT count) override {
        if (count > maxPayload - bytes.size())
            return -1;
        const auto *first = static_cast<const unsigned char *>(source);
        bytes.insert(bytes.end(), first, first + count);
        return 0;
    }
};
void appendResources(Bytecode &stream, const bgt::Runtime &runtime) {
    if (runtime.embeddedPacks.empty())
        return;
    auto start = stream.bytes.size();
    auto number = [&](std::uint64_t value) {
        std::array<unsigned char, 8> bytes{};
        for (int i = 0; i < 8; ++i)
            bytes[i] = static_cast<unsigned char>(value >> (i * 8));
        if (stream.Write(bytes.data(), 8) < 0)
            throw std::runtime_error("Embedded resources exceed payload size limit");
    };
    number(runtime.embeddedPacks.size());
    for (const auto &[name, data] : runtime.embeddedPacks) {
        number(name.size());
        number(data.size());
        if (stream.Write(name.data(), static_cast<asUINT>(name.size())) < 0 ||
            stream.Write(data.data(), static_cast<asUINT>(data.size())) < 0)
            throw std::runtime_error("Embedded resources exceed payload size limit");
    }
    std::uint64_t length = stream.bytes.size() - start;
    if (stream.Write("BGTPACK1", 8) < 0)
        throw std::runtime_error("Embedded resource footer exceeds limit");
    number(length);
}
void extractResources(Bytecode &stream, bgt::Runtime &runtime) {
    if (stream.bytes.size() < 16 ||
        std::memcmp(stream.bytes.data() + stream.bytes.size() - 16, "BGTPACK1", 8) != 0)
        return;
    auto read = [&](size_t position) {
        if (position > stream.bytes.size() - 8)
            throw std::runtime_error("Truncated resource header");
        std::uint64_t result = 0;
        for (int i = 0; i < 8; ++i)
            result |= static_cast<std::uint64_t>(stream.bytes[position + i]) << (8 * i);
        return result;
    };
    auto length = read(stream.bytes.size() - 8);
    if (length < 8 || length > stream.bytes.size() - 16)
        throw std::runtime_error("Corrupt embedded resources");
    size_t start = stream.bytes.size() - 16 - static_cast<size_t>(length), position = start;
    auto count = read(position);
    position += 8;
    if (count > 10000)
        throw std::runtime_error("Excessive embedded pack count");
    for (std::uint64_t i = 0; i < count; ++i) {
        auto nameSize = read(position), dataSize = read(position + 8);
        position += 16;
        size_t end = stream.bytes.size() - 16;
        if (position > end || nameSize > end - position || dataSize > end - position - nameSize)
            throw std::runtime_error("Truncated embedded pack");
        std::string name(reinterpret_cast<char *>(stream.bytes.data() + position),
                         static_cast<size_t>(nameSize));
        position += static_cast<size_t>(nameSize);
        runtime.embeddedPacks[name] = std::string(reinterpret_cast<char *>(stream.bytes.data() + position),
                                                  static_cast<size_t>(dataSize));
        position += static_cast<size_t>(dataSize);
    }
    if (position != stream.bytes.size() - 16)
        throw std::runtime_error("Invalid embedded pack manifest");
    stream.bytes.resize(start);
}
bool embedded(const bgt::fs::path &path, Bytecode &stream, std::uint64_t *hostLength = nullptr) {
    std::ifstream file(path, std::ios::binary | std::ios::ate);
    if (!file)
        throw std::runtime_error("Cannot read executable");
    auto length = static_cast<std::uint64_t>(file.tellg());
    if (hostLength)
        *hostLength = length;
    if (length < sizeof(Footer))
        return false;
    Footer footer{};
    file.seekg(length - sizeof(Footer));
    file.read(reinterpret_cast<char *>(&footer), sizeof footer);
    if (footer.marker != magic)
        return false;
    if (footer.bytes > maxPayload || footer.bytes > length - sizeof(Footer))
        throw std::runtime_error("Corrupt embedded payload size");
    stream.bytes.resize(static_cast<size_t>(footer.bytes));
    file.seekg(length - sizeof(Footer) - footer.bytes);
    file.read(reinterpret_cast<char *>(stream.bytes.data()), stream.bytes.size());
    if (!file || sha256(stream.bytes) != footer.hash)
        throw std::runtime_error("Embedded bytecode checksum mismatch");
    if (hostLength)
        *hostLength = length - sizeof(Footer) - footer.bytes;
    return true;
}
void build(bgt::Runtime &runtime, const bgt::fs::path &destination, bool debug) {
    Bytecode bytecode;
    if (runtime.engine->GetModule("main")->SaveByteCode(&bytecode, !debug) < 0)
        throw std::runtime_error("Cannot serialize bytecode");
    appendResources(bytecode, runtime);
    if (bgt::fs::weakly_canonical(destination) == bgt::fs::weakly_canonical(runtime.executable))
        throw std::runtime_error("Output must not overwrite compiler");
    if (bgt::fs::weakly_canonical(destination) == bgt::fs::weakly_canonical(runtime.script))
        throw std::runtime_error("Output must not overwrite source");
    std::uint64_t hostLength = 0;
    Bytecode old;
    embedded(runtime.executable, old, &hostLength);
    std::ifstream input(runtime.executable, std::ios::binary);
    bgt::fs::path temporary = destination;
    temporary += ".building-" + std::to_string(GetCurrentProcessId());
    if (bgt::fs::exists(temporary))
        throw std::runtime_error("Temporary build output already exists");
    try {
        std::ofstream output(temporary, std::ios::binary | std::ios::trunc);
        if (!output)
            throw std::runtime_error("Cannot create output: " + destination.string());
        std::array<char, 65536> buffer{};
        while (hostLength) {
            auto amount = static_cast<std::streamsize>(std::min<std::uint64_t>(hostLength, buffer.size()));
            input.read(buffer.data(), amount);
            output.write(buffer.data(), amount);
            if (!input || !output)
                throw std::runtime_error("Cannot copy runtime");
            hostLength -= amount;
        }
        output.write(reinterpret_cast<char *>(bytecode.bytes.data()), bytecode.bytes.size());
        Footer footer{magic, bytecode.bytes.size(), sha256(bytecode.bytes)};
        output.write(reinterpret_cast<const char *>(&footer), sizeof footer);
        output.close();
        if (!output)
            throw std::runtime_error("Cannot finish output");
#ifndef _WIN32
        ::chmod(temporary.c_str(), 0755);
#endif
        if (!MoveFileExW(bgt::wide(temporary.string()).c_str(), bgt::wide(destination.string()).c_str(),
                         MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
            throw std::runtime_error("Cannot replace output");
    } catch (...) {
        std::error_code error;
        bgt::fs::remove(temporary, error);
        throw;
    }
    std::cout << "Built " << destination.string() << " (" << bytecode.bytes.size() << " bytes of bytecode)\n";
}
} // namespace
int wmain(int argc, wchar_t **argv) {
    try {
        bgt::Runtime runtime;
        std::vector<wchar_t> moduleName(32768);
        auto size = GetModuleFileNameW(nullptr, moduleName.data(), static_cast<DWORD>(moduleName.size()));
        if (!size || size == moduleName.size())
            throw std::runtime_error("Cannot resolve executable path");
        runtime.executable = bgt::fs::path(bgt::utf8(std::wstring(moduleName.data(), size)));
        for (int index = 1; index < argc; ++index) {
            if (index > 1)
                runtime.commandLine += ' ';
            runtime.commandLine += bgt::utf8(argv[index]);
        }
        Bytecode code;
        if (embedded(runtime.executable, code)) {
            runtime.compiled = true;
            runtime.script = runtime.executable;
            extractResources(code, runtime);
            bgt::initialize(runtime);
            auto *module = runtime.engine->GetModule("main", asGM_ALWAYS_CREATE);
            if (module->LoadByteCode(&code) < 0)
                throw std::runtime_error("Cannot load embedded bytecode");
            return bgt::execute(runtime);
        }
        if (argc == 2 && std::wstring(argv[1]) == L"--version") {
            std::cout << "BGT Next 0.1.0 (source reconstruction, x64; AngelScript "
                      << ANGELSCRIPT_VERSION_STRING << ")\n";
            return 0;
        }
        if (argc == 2 && std::wstring(argv[1]) == L"--api") {
            bgt::initialize(runtime);
            auto emit = [](const char *scope, asIScriptFunction *function) {
                std::cout << scope << '\t' << function->GetName() << '\t' << function->GetParamCount() << '\t'
                          << function->GetDeclaration(false, false, false) << '\n';
            };
            for (asUINT i = 0; i < runtime.engine->GetGlobalFunctionCount(); ++i)
                emit("global", runtime.engine->GetGlobalFunctionByIndex(i));
            for (asUINT i = 0; i < runtime.engine->GetObjectTypeCount(); ++i) {
                auto *type = runtime.engine->GetObjectTypeByIndex(i);
                for (asUINT j = 0; j < type->GetMethodCount(); ++j)
                    emit(type->GetName(), type->GetMethodByIndex(j));
            }
            return 0;
        }
        if (argc < 2 || std::wstring(argv[1]) == L"--help") {
            std::cout
                << "BGT Next - reconstructed, standalone BGT-compatible runtime\n"
                   "Usage: bgt-next run|check|build script.bgt [-o game.exe] [--debug] [--timeout-ms N]\n"
                   "       bgt-next script.bgt\n";
            return argc < 2 ? 2 : 0;
        }
        std::wstring command = argv[1];
        int argument = 2;
        if (command != L"run" && command != L"check" && command != L"build") {
            command = L"run";
            argument = 1;
        }
        if (argument >= argc)
            throw std::runtime_error("Missing source file");
        runtime.script = bgt::fs::absolute(bgt::fs::path(bgt::utf8(argv[argument++])));
        runtime.checkOnly = command != L"run";
        bgt::fs::path output = runtime.script;
        output.replace_extension(L".exe");
        bool debug = false;
        while (argument < argc) {
            std::wstring option = argv[argument++];
            if (option == L"-o" && argument < argc)
                // The wide-to-narrow conversion has to go through bgt::utf8: a
                // std::filesystem::path built from a wstring converts with the
                // global locale, which rejects any non-ASCII output name.
                output = bgt::fs::absolute(bgt::fs::path(bgt::utf8(argv[argument++])));
            else if (option == L"--debug")
                debug = true;
            else if (option == L"--timeout-ms" && argument < argc) {
                auto timeout = std::stoll(argv[argument++]);
                if (timeout <= 0)
                    throw std::runtime_error("Timeout must be positive");
                runtime.deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout);
                runtime.hasDeadline = true;
            } else
                throw std::runtime_error("Unknown or incomplete option: " + bgt::utf8(option));
        }
        bgt::initialize(runtime);
        if (bgt::compile(runtime, runtime.script) < 0)
            return 1;
        if (command == L"check") {
            std::cout << "Compilation succeeded\n";
            return 0;
        }
        if (command == L"build") {
            build(runtime, output, debug);
            return 0;
        }
        return bgt::execute(runtime);
    } catch (const std::exception &error) {
        std::cerr << "bgt-next: " << error.what() << '\n';
        return 1;
    }
}

#ifndef _WIN32
// A crash in a game should say where it happened instead of dying silently, which
// is what a Linux user otherwise gets from a segfault in a script-driven runtime.
void installCrashHandler() {
    static char alternateStack[64 * 1024];
    stack_t stack{};
    stack.ss_sp = alternateStack;
    stack.ss_size = sizeof alternateStack;
    sigaltstack(&stack, nullptr);
    struct sigaction action {};
    action.sa_sigaction = [](int signal, siginfo_t *info, void *) {
        const char *name = signal == SIGSEGV ? "segmentation fault"
                           : signal == SIGBUS ? "bus error"
                           : signal == SIGILL ? "illegal instruction"
                                              : signal == SIGFPE ? "arithmetic error" : "signal";
        char header[256];
        int length = std::snprintf(header, sizeof header, "bgt-next: %s at %p\n", name,
                                   info ? info->si_addr : nullptr);
        if (length > 0)
            (void)!::write(STDERR_FILENO, header, static_cast<std::size_t>(length));
        void *frames[32];
        int count = backtrace(frames, 32);
        backtrace_symbols_fd(frames, count, STDERR_FILENO);
        ::_exit(128 + signal);
    };
    action.sa_flags = SA_SIGINFO | SA_ONSTACK;
    sigemptyset(&action.sa_mask);
    for (int signal : {SIGSEGV, SIGBUS, SIGILL, SIGFPE})
        sigaction(signal, &action, nullptr);
}
#endif

#ifndef _WIN32
// POSIX entry point: the body above already takes a wide argv, so this only
// converts what the kernel hands over. The locale is pinned to UTF-8 because
// std::filesystem converts wchar_t paths through the global locale.
int main(int argc, char **argv) {
    installCrashHandler();
    if (!std::setlocale(LC_ALL, "C.utf8"))
        std::setlocale(LC_ALL, "C.UTF-8");
    std::vector<std::wstring> storage;
    storage.reserve(static_cast<std::size_t>(argc));
    for (int index = 0; index < argc; ++index)
        storage.push_back(bgt::wide(argv[index]));
    std::vector<wchar_t *> wide;
    wide.reserve(storage.size() + 1);
    for (auto &value : storage)
        wide.push_back(const_cast<wchar_t *>(value.c_str()));
    wide.push_back(nullptr);
    return wmain(argc, wide.data());
}
#endif
