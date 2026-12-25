#include "runtime.hpp"
#include <algorithm>
#include <cmath>
#include <memory>
#include <miniaudio.h>
#include <set>
#include <windows.h>

namespace bgt {
namespace {
ma_engine engine{};
ma_context context{};
bool engineInitialized = false, contextInitialized = false;
double masterVolume = 0;
int preferredDevice = -1;
std::set<class Sound *> instances;
bool initializeAudio() {
    if (engineInitialized)
        return true;
    ma_context_config config = ma_context_config_init();
    ma_backend nullBackend = ma_backend_null;
    bool testMode = GetEnvironmentVariableW(L"BGT_AUDIO_TEST_MODE", nullptr, 0) > 0;
    if (ma_context_init(testMode ? &nullBackend : nullptr, testMode ? 1 : 0, &config, &context) !=
        MA_SUCCESS) {
        setError(-1, "Cannot initialize audio backend");
        return false;
    }
    contextInitialized = true;
    ma_engine_config ec = ma_engine_config_init();
    ec.pContext = &context;
    ma_device_info *devices = nullptr;
    ma_uint32 count = 0;
    if (preferredDevice >= 0 &&
        ma_context_get_devices(&context, &devices, &count, nullptr, nullptr) == MA_SUCCESS &&
        static_cast<ma_uint32>(preferredDevice) < count)
        ec.pPlaybackDeviceID = &devices[preferredDevice].id;
    if (ma_engine_init(&ec, &engine) != MA_SUCCESS) {
        ma_context_uninit(&context);
        contextInitialized = false;
        setError(-1, "No usable audio playback device");
        return false;
    }
    engineInitialized = true;
    ma_engine_set_volume(&engine, static_cast<float>(std::pow(10.0, masterVolume / 20)));
    return true;
}
class Sound {
    mutable std::atomic<int> refs{1};
    mutable ma_sound value{};
    mutable ma_decoder decoder{};
    mutable bool loaded = false, decoderInitialized = false, isPaused = false;
    mutable std::string memory;
    mutable double panValue = 0, volumeValue = 0, pitchValue = 100;
    mutable ma_uint32 sourceRate = 0, sourceChannels = 0;
    mutable double sourceBits = 0;
    void properties() const {
        if (loaded) {
            ma_sound_set_pan(&value, static_cast<float>(panValue / 100));
            ma_sound_set_volume(
                &value, volumeValue <= -100 ? 0 : static_cast<float>(std::pow(10.0, volumeValue / 20)));
            ma_sound_set_pitch(&value, static_cast<float>(pitchValue / 100));
        }
    }

  public:
    Sound() {
        instances.insert(this);
    }
    ~Sound() {
        close();
        instances.erase(this);
    }
    void addRef() const {
        ++refs;
    }
    void release() const {
        if (--refs == 0)
            delete this;
    }
    bool close() const {
        if (loaded)
            ma_sound_uninit(&value);
        if (decoderInitialized)
            ma_decoder_uninit(&decoder);
        loaded = false;
        decoderInitialized = false;
        isPaused = false;
        memory.clear();
        return true;
    }
    bool open(const std::string &filename, bool streaming) const {
        if (assetNeedsMemory(filename)) {
            auto bytes = assetData(filename);
            return bytes && loadMemory(*bytes);
        }
        close();
        if (!initializeAudio())
            return false;
        auto path = fs::u8path(filename);
        ma_decoder inspection{};
        auto inspectionConfig = ma_decoder_config_init(ma_format_unknown, 0, 0);
#ifdef _WIN32
        auto inspected = ma_decoder_init_file_w(path.c_str(), &inspectionConfig, &inspection);
#else
        auto inspected = ma_decoder_init_file(path.string().c_str(), &inspectionConfig, &inspection);
#endif
        if (inspected == MA_SUCCESS) {
            ma_format format = ma_format_unknown;
            ma_decoder_get_data_format(&inspection, &format, &sourceChannels, &sourceRate, nullptr, 0);
            sourceBits = ma_get_bytes_per_sample(format) * 8;
            ma_decoder_uninit(&inspection);
        }
#ifdef _WIN32
        auto result = ma_sound_init_from_file_w(&engine, path.c_str(),
                                                MA_SOUND_FLAG_NO_SPATIALIZATION |
                                                    (streaming ? MA_SOUND_FLAG_STREAM : MA_SOUND_FLAG_DECODE),
                                                nullptr, nullptr, &value);
#else
        auto result = ma_sound_init_from_file(&engine, path.string().c_str(),
                                                MA_SOUND_FLAG_NO_SPATIALIZATION |
                                                    (streaming ? MA_SOUND_FLAG_STREAM : MA_SOUND_FLAG_DECODE),
                                                nullptr, nullptr, &value);
#endif
        if (result != MA_SUCCESS) {
            setError(result, "Cannot decode audio file: " + filename);
            return false;
        }
        loaded = true;
        properties();
        return true;
    }
    bool load(const std::string &name) const {
        return open(name, false);
    }
    bool stream(const std::string &name) const {
        return open(name, true);
    }
    bool loadMemory(const std::string &bytes) const {
        close();
        if (!initializeAudio())
            return false;
        memory = bytes;
        ma_decoder_config config = ma_decoder_config_init(ma_format_unknown, 0, 0);
        auto result = ma_decoder_init_memory(memory.data(), memory.size(), &config, &decoder);
        if (result != MA_SUCCESS) {
            memory.clear();
            setError(result, "Cannot decode sound from memory");
            return false;
        }
        decoderInitialized = true;
        ma_format format = ma_format_unknown;
        ma_decoder_get_data_format(&decoder, &format, &sourceChannels, &sourceRate, nullptr, 0);
        sourceBits = ma_get_bytes_per_sample(format) * 8;
        result = ma_sound_init_from_data_source(&engine, &decoder, MA_SOUND_FLAG_NO_SPATIALIZATION, nullptr,
                                                &value);
        if (result != MA_SUCCESS) {
            close();
            return false;
        }
        loaded = true;
        properties();
        return true;
    }
    bool play() const {
        if (!loaded)
            return false;
        if (ma_sound_at_end(&value))
            ma_sound_seek_to_pcm_frame(&value, 0);
        ma_sound_set_looping(&value, false);
        isPaused = false;
        return ma_sound_start(&value) == MA_SUCCESS;
    }
    bool playLooped() const {
        if (!loaded)
            return false;
        ma_sound_set_looping(&value, true);
        isPaused = false;
        return ma_sound_start(&value) == MA_SUCCESS;
    }
    bool playWait() const {
        if (!play())
            return false;
        while (playing()) {
            pumpMessages();
            Sleep(1);
            if (active && (active->requestedExit ||
                           (active->hasDeadline && std::chrono::steady_clock::now() >= active->deadline))) {
                stop();
                asGetActiveContext()->Abort();
                return false;
            }
        }
        return true;
    }
    bool pause() const {
        if (!loaded)
            return false;
        isPaused = true;
        return ma_sound_stop(&value) == MA_SUCCESS;
    }
    bool stop() const {
        if (!loaded)
            return false;
        isPaused = false;
        ma_sound_stop(&value);
        return ma_sound_seek_to_pcm_frame(&value, 0) == MA_SUCCESS;
    }
    bool seek(double milliseconds) const {
        if (!loaded || !std::isfinite(milliseconds) || milliseconds < 0)
            return false;
        ma_uint32 rate = 0;
        ma_sound_get_data_format(&value, nullptr, nullptr, &rate, nullptr, 0);
        return ma_sound_seek_to_pcm_frame(&value, static_cast<ma_uint64>(milliseconds * rate / 1000)) ==
               MA_SUCCESS;
    }
    bool activeSound() const {
        return loaded;
    }
    bool playing() const {
        return loaded && ma_sound_is_playing(&value);
    }
    bool paused() const {
        return loaded && isPaused;
    }
    bool clone() const {
        return false;
    }
    double pan() const {
        return loaded ? panValue : -1;
    }
    void pan(double amount) const {
        panValue = std::clamp(amount, -100.0, 100.0);
        properties();
    }
    double volume() const {
        return loaded ? volumeValue : -1;
    }
    void volume(double amount) const {
        volumeValue = std::clamp(amount, -100.0, 0.0);
        properties();
    }
    double pitch() const {
        return loaded ? pitchValue : -1;
    }
    void pitch(double amount) const {
        if (!std::isfinite(amount))
            return;
        pitchValue = std::clamp(amount, 1.0, 10000.0);
        properties();
    }
    double pitchLimit() const {
        return loaded ? 1 : -1;
    }
    double length() const {
        float result = 0;
        return loaded && ma_sound_get_length_in_seconds(&value, &result) == MA_SUCCESS ? result * 1000 : -1;
    }
    double position() const {
        float result = 0;
        return loaded && ma_sound_get_cursor_in_seconds(&value, &result) == MA_SUCCESS ? result * 1000 : -1;
    }
    double channels() const {
        return loaded ? sourceChannels : -1;
    }
    double sampleRate() const {
        return loaded ? sourceRate : -1;
    }
    double bits() const {
        return loaded ? sourceBits : -1;
    }
};
Sound *factory() {
    return new Sound;
}
bool setStorage(const std::string &value) {
    return setAssetStorage(value);
}
std::string getStorage() {
    return assetStorage();
}
CScriptArray *devices() {
    if (!initializeAudio())
        return stringArray({});
    ma_device_info *entries = nullptr;
    ma_uint32 count = 0;
    std::vector<std::string> result;
    if (ma_context_get_devices(&context, &entries, &count, nullptr, nullptr) == MA_SUCCESS)
        for (ma_uint32 i = 0; i < count; ++i)
            result.push_back(entries[i].name);
    return stringArray(result);
}
bool openDevice(int index) {
    if (engineInitialized && std::any_of(instances.begin(), instances.end(),
                                         [](const Sound *sound) { return sound->activeSound(); })) {
        setError(-1, "Close sounds before switching audio device");
        return false;
    }
    if (engineInitialized) {
        ma_engine_uninit(&engine);
        engineInitialized = false;
    }
    if (contextInitialized) {
        ma_context_uninit(&context);
        contextInitialized = false;
    }
    preferredDevice = index;
    return initializeAudio();
}
double getMaster() {
    return masterVolume;
}
bool setMaster(double amount) {
    if (!std::isfinite(amount) || amount < -100 || amount > 0)
        return false;
    masterVolume = amount;
    if (engineInitialized)
        ma_engine_set_volume(&engine, amount <= -100 ? 0 : static_cast<float>(std::pow(10.0, amount / 20)));
    return true;
}
} // namespace
void shutdownAudio() {
    if (engineInitialized) {
        ma_engine_uninit(&engine);
        engineInitialized = false;
    }
    if (contextInitialized) {
        ma_context_uninit(&context);
        contextInitialized = false;
    }
}
void registerAudio(asIScriptEngine *e) {
    checked(e->RegisterObjectType("sound", 0, asOBJ_REF), "sound");
    checked(e->RegisterObjectBehaviour("sound", asBEHAVE_FACTORY, "sound@ f()", asFUNCTION(factory),
                                       asCALL_CDECL),
            "sound factory");
    checked(e->RegisterObjectBehaviour("sound", asBEHAVE_ADDREF, "void f()", asMETHOD(Sound, addRef),
                                       asCALL_THISCALL),
            "sound addref");
    checked(e->RegisterObjectBehaviour("sound", asBEHAVE_RELEASE, "void f()", asMETHOD(Sound, release),
                                       asCALL_THISCALL),
            "sound release");
    const auto method = [&](const char *declaration, asSFuncPtr pointer) {
        checked(e->RegisterObjectMethod("sound", declaration, pointer, asCALL_THISCALL), declaration);
    };
    method("bool load(const string &in) const", asMETHOD(Sound, load));
    method("bool stream(const string &in) const", asMETHOD(Sound, stream));
    method("bool load_from_memory(const string &in) const", asMETHOD(Sound, loadMemory));
    method("bool close() const", asMETHOD(Sound, close));
    method("bool play() const", asMETHOD(Sound, play));
    method("bool play_looped() const", asMETHOD(Sound, playLooped));
    method("bool play_wait() const", asMETHOD(Sound, playWait));
    method("bool pause() const", asMETHOD(Sound, pause));
    method("bool stop() const", asMETHOD(Sound, stop));
    method("bool seek(double) const", asMETHOD(Sound, seek));
#define SOUND_PROPERTY(name, member)                                                                         \
    method("double get_" name "() const property", asMETHODPR(Sound, member, () const, double));             \
    method("void set_" name "(double) property", asMETHODPR(Sound, member, (double) const, void));
    SOUND_PROPERTY("pan", pan)
    SOUND_PROPERTY("volume", volume) SOUND_PROPERTY("pitch", pitch)
#undef SOUND_PROPERTY
        method("double get_pitch_lower_limit() const property", asMETHOD(Sound, pitchLimit));
    method("double get_length() const property", asMETHOD(Sound, length));
    method("double get_position() const property", asMETHOD(Sound, position));
    method("double get_channels() const property", asMETHOD(Sound, channels));
    method("double get_sample_rate() const property", asMETHOD(Sound, sampleRate));
    method("double get_bits() const property", asMETHOD(Sound, bits));
    method("bool get_active() const property", asMETHOD(Sound, activeSound));
    method("bool get_playing() const property", asMETHOD(Sound, playing));
    method("bool get_paused() const property", asMETHOD(Sound, paused));
    method("bool get_clone() const property", asMETHOD(Sound, clone));
    global(e, "bool set_sound_storage(const string &in)", setStorage);
    global(e, "string[]@ list_sound_devices()", devices);
    global(e, "bool open_sound_device(int)", openDevice);
    global(e, "double get_sound_master_volume()", getMaster);
    global(e, "bool set_sound_master_volume(double)", setMaster);
    global(e, "string get_sound_storage()", getStorage);
}
void *soundFromMemory(const std::string &data) {
    auto *sound = new Sound;
    if (!sound->loadMemory(data)) {
        sound->release();
        return nullptr;
    }
    return sound;
}
} // namespace bgt
