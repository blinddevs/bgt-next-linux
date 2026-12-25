#pragma once
#include <angelscript.h>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <map>
#include <optional>
#include <scriptarray/scriptarray.h>
#include <scriptbuilder/scriptbuilder.h>
#include <stdexcept>
#include <string>
#include <vector>

namespace bgt {
namespace fs = std::filesystem;
struct Runtime {
    asIScriptEngine *engine = nullptr;
    bool compiled = false;
    bool requestedExit = false;
    bool checkOnly = false;
    int lastError = 0;
    std::string lastErrorText;
    std::string commandLine;
    std::string errorOutput;
    fs::path executable;
    fs::path script;
    std::vector<fs::path> includePaths;
    std::map<std::string, std::string> embeddedPacks;
    std::chrono::steady_clock::time_point deadline{};
    bool hasDeadline = false;
    ~Runtime();
};
extern thread_local Runtime *active;
void checked(int result, const std::string &declaration);
template <class F> void global(asIScriptEngine *engine, const char *declaration, F function) {
    checked(engine->RegisterGlobalFunction(declaration, asFunctionPtr(function), asCALL_CDECL), declaration);
}
void registerCore(asIScriptEngine *engine);
void registerStrings(asIScriptEngine *engine);
void registerFiles(asIScriptEngine *engine);
void registerPlatform(asIScriptEngine *engine);
void registerAudio(asIScriptEngine *engine);
void shutdownAudio();
void registerNetwork(asIScriptEngine *engine);
void registerMathTypes(asIScriptEngine *engine);
void registerSpeech(asIScriptEngine *engine);
void shutdownSpeech();
void registerJoystick(asIScriptEngine *engine);
void registerTone(asIScriptEngine *engine);
void *soundFromMemory(const std::string &data);
void registerCrypto(asIScriptEngine *engine);
std::string hashBytes(const std::string &data, int algorithm);
std::string deriveKey(const std::string &password);
std::string aes(const std::string &data, const std::string &key, bool decrypt, bool cbc);
std::string encodeAsset(const std::string &data, const std::string &key);
std::optional<std::string> decodeAsset(const std::string &data, const std::string &key, bool force);
void registerHttp(asIScriptEngine *engine);
void registerSettings(asIScriptEngine *engine);
void registerAssets(asIScriptEngine *engine);
void shutdownAssets();
void *fileFromMemory(const std::optional<std::string> &data);
bool setAssetStorage(const std::string &name);
std::string assetStorage();
std::optional<std::string> assetData(const std::string &name);
bool assetNeedsMemory(const std::string &name);
void registerAlgorithms(asIScriptEngine *engine);
void registerDictionaryCompat(asIScriptEngine *engine);
std::string base64EncodeValue(const std::string &data);
std::string base64DecodeValue(const std::string &data);
void registerLibrary(asIScriptEngine *engine);
void registerUtilities(asIScriptEngine *engine);
void profileLine(asIScriptContext *context);
void shutdownUtilities();
void *gameWindowHandle();
void setError(int error, const std::string &message);
void exception(const std::string &message);
std::wstring wide(const std::string &text);
std::string utf8(const std::wstring &text);
CScriptArray *stringArray(const std::vector<std::string> &values);
void initialize(Runtime &runtime);
int compile(Runtime &runtime, const fs::path &path);
int execute(Runtime &runtime);
void pumpMessages();
#ifndef _WIN32
// Reaps children that were started without anybody waiting for them. Called from
// the main loop, never from the signal handler.
void reapFinishedChildren();
#endif
} // namespace bgt
