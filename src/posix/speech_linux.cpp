// Speech for the POSIX build: speech-dispatcher over its SSIP socket.
//
// Two behaviours are deliberate and match the shipped Linux build:
//  * when speech-dispatcher is not running every speech call still succeeds and
//    returns true, with one line on stderr. Blastbay's own dynamic_menu treats a
//    failed speak_interrupt as fatal and ends the game, so returning false here
//    would break games on a machine without a speech engine;
//  * speak_to_file is not available, because SSIP has no file output.
#include "runtime.hpp"

#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string>
#include <vector>

namespace bgt {
namespace {

std::mutex speechMutex;
int socketHandle = -1;
bool warned = false;
bool unavailable = false;
int speechRate = 0, speechVolume = 0, speechPitch = 0;
std::string currentVoice;

void warnOnce(const std::string &message) {
    if (warned)
        return;
    warned = true;
    std::fprintf(stderr, "bgt-next: %s\n", message.c_str());
}

std::string shellQuoted(const std::string &text) {
    std::string result = "'";
    for (char c : text) {
        if (c == 0x27)
            result += "'\\''";
        else
            result.push_back(c);
    }
    result += "'";
    return result;
}

std::string socketPath() {    if (const char *address = std::getenv("SPEECHD_ADDRESS")) {
        std::string value = address;
        auto marker = value.find("unix_socket=");
        if (marker != std::string::npos)
            return value.substr(marker + 12);
        if (!value.empty() && value[0] == '/')
            return value;
    }
    std::vector<std::string> candidates;
    if (const char *runtime = std::getenv("XDG_RUNTIME_DIR"))
        candidates.push_back(std::string(runtime) + "/speechd.sock");
    candidates.push_back("/run/user/" + std::to_string(::getuid()) + "/speechd.sock");
    candidates.push_back("/var/run/speech-dispatcher/speechd.sock");
    candidates.push_back("/tmp/speechd.sock");
    for (const auto &path : candidates)
        if (::access(path.c_str(), F_OK) == 0)
            return path;
    return candidates.front();
}

bool ensureConnected() {
    if (socketHandle >= 0)
        return true;
    if (unavailable)
        return false;
    auto path = socketPath();
    int handle = ::socket(AF_UNIX, SOCK_STREAM, 0);
    if (handle < 0) {
        unavailable = true;
        return false;
    }
    sockaddr_un address{};
    address.sun_family = AF_UNIX;
    std::snprintf(address.sun_path, sizeof(address.sun_path), "%s", path.c_str());
    if (::connect(handle, reinterpret_cast<sockaddr *>(&address), sizeof(address)) != 0) {
        ::close(handle);
        unavailable = true;
        warnOnce("speech unavailable: speech-dispatcher is not running (no SSIP socket). Start it with "
                 "'speech-dispatcher' or set SPEECHD_ADDRESS.");
        return false;
    }
    socketHandle = handle;
    return true;
}

void send(const std::string &text) {
    if (socketHandle < 0)
        return;
    std::string data = text;
    ::send(socketHandle, data.data(), data.size(), MSG_NOSIGNAL);
    char buffer[256];
    // SSIP answers every command with a status line; drain what is waiting.
    while (true) {
        auto got = ::recv(socketHandle, buffer, sizeof(buffer) - 1, MSG_DONTWAIT);
        if (got <= 0)
            break;
    }
}

void applySettings() {
    send("SET self RATE " + std::to_string(speechRate) + "\r\n");
    send("SET self PITCH " + std::to_string(speechPitch) + "\r\n");
    send("SET self VOLUME " + std::to_string(speechVolume) + "\r\n");
    if (!currentVoice.empty())
        send("SET self SYNTHESIS_VOICE " + currentVoice + "\r\n");
}

void speakText(const std::string &text, bool interrupt) {
    std::lock_guard<std::mutex> guard(speechMutex);
    if (!ensureConnected())
        return;
    if (interrupt)
        send("STOP self\r\n");
    applySettings();
    std::string body = "SPEAK\r\n";
    // SSIP ends a text block with a line containing a single dot.
    std::string line;
    for (char c : text) {
        if (c == '\n') {
            if (line == ".")
                line = "..";
            body += line + "\r\n";
            line.clear();
        } else {
            line.push_back(c);
        }
    }
    if (line == ".")
        line = "..";
    body += line + "\r\n.\r\n";
    send(body);
}

void stopSpeaking() {
    std::lock_guard<std::mutex> guard(speechMutex);
    if (!ensureConnected())
        return;
    send("STOP self\r\n");
}

class Voice {
    mutable std::atomic<int> refs{1};
    mutable bool speaking = false;
    int voiceRate = 0, voiceVolume = 0, voicePitch = 0;

  public:
    void addRef() { ++refs; }
    void release() {
        if (--refs == 0)
            delete this;
    }
    bool speak(const std::string &text) {
        applyVoice();
        speakText(text, false);
        speaking = true;
        return true;
    }
    bool interrupt(const std::string &text) {
        applyVoice();
        speakText(text, true);
        speaking = true;
        return true;
    }
    bool wait(const std::string &text) {
        bool result = speak(text);
        sleepFor(text);
        return result;
    }
    bool interruptWait(const std::string &text) {
        bool result = interrupt(text);
        sleepFor(text);
        return result;
    }
    bool stop() {
        stopSpeaking();
        speaking = false;
        return true;
    }
    bool refresh() { return true; }
    std::vector<std::string> *names() {
        auto *list = new std::vector<std::string>;
        return list;
    }
    bool select(int index) {
        (void)index;
        return false;
    }
    bool toFile(const std::string &text, const std::string &path) const {
        // SSIP has no file output, so this asks a real synthesizer to write the
        // wave file. espeak-ng and espeak both do that with -w.
        for (const char *name : {"espeak-ng", "espeak"}) {
            auto quotedPath = shellQuoted(path);
            auto quotedText = shellQuoted(text);
            auto command = std::string(name) + " -w " + quotedPath + " " + quotedText;
            if (std::system(command.c_str()) == 0 && ::access(path.c_str(), R_OK) == 0)
                return true;
        }
        warnOnce("speak_to_file is not available on this platform: speech-dispatcher has no file output through "
                 "SSIP, and neither espeak-ng nor espeak is installed.");
        return false;
    }
    bool connect() { return ensureConnected(); }
    bool activeVoice() const { return const_cast<Voice *>(this)->connect(); }
    bool speakingNow() const { return speaking; }
    int rate() const { return voiceRate; }
    void rate(int value) {
        voiceRate = value;
        speechRate = value;
    }
    int volume() const { return voiceVolume; }
    void volume(int value) {
        voiceVolume = value;
        speechVolume = value;
    }
    int pitch() const { return voicePitch; }
    void pitch(int value) {
        voicePitch = value;
        speechPitch = value;
    }

  private:
    void applyVoice() {
        speechRate = voiceRate;
        speechVolume = voiceVolume;
        speechPitch = voicePitch;
    }
    static void sleepFor(const std::string &text) {
        // SSIP can report when speech ends, but that needs an event subscription
        // and a second socket state machine. A length-based estimate keeps
        // speak_wait blocking for about as long as the words take.
        auto milliseconds = 120 + static_cast<long>(text.size()) * 55;
        ::usleep(static_cast<useconds_t>(milliseconds) * 1000);
    }
};

Voice *factory() { return new Voice; }

bool readerSpeak(int reader, const std::string &text) {
    (void)reader;
    speakText(text, false);
    return true;
}
bool readerInterrupt(int reader, const std::string &text) {
    (void)reader;
    speakText(text, true);
    return true;
}
bool readerStop(int reader) {
    (void)reader;
    stopSpeaking();
    return true;
}
bool readerRunning(int reader) {
    (void)reader;
    return true;
}
bool readerUnload(int reader) {
    (void)reader;
    return true;
}
bool readerBraille(int reader, const std::string &text) {
    (void)reader;
    (void)text;
    return false;
}
bool readerPath(int reader, const std::string &path) {
    (void)reader;
    (void)path;
    return false;
}

} // namespace

void shutdownSpeech() {
    std::lock_guard<std::mutex> guard(speechMutex);
    if (socketHandle >= 0) {
        ::close(socketHandle);
        socketHandle = -1;
    }
}

void registerSpeech(asIScriptEngine *e) {
    checked(e->RegisterObjectType("tts_voice", 0, asOBJ_REF), "tts_voice");
    checked(e->RegisterObjectBehaviour("tts_voice", asBEHAVE_FACTORY, "tts_voice@ f()", asFUNCTION(factory),
                                       asCALL_CDECL),
            "voice factory");
    checked(e->RegisterObjectBehaviour("tts_voice", asBEHAVE_ADDREF, "void f()", asMETHOD(Voice, addRef),
                                       asCALL_THISCALL),
            "voice addref");
    checked(e->RegisterObjectBehaviour("tts_voice", asBEHAVE_RELEASE, "void f()", asMETHOD(Voice, release),
                                       asCALL_THISCALL),
            "voice release");
    const auto method = [&](const char *d, asSFuncPtr f) {
        checked(e->RegisterObjectMethod("tts_voice", d, f, asCALL_THISCALL), d);
    };
    method("bool speak(const string &in) const", asMETHOD(Voice, speak));
    method("bool speak_interrupt(const string &in) const", asMETHOD(Voice, interrupt));
    method("bool speak_wait(const string &in) const", asMETHOD(Voice, wait));
    method("bool speak_interrupt_wait(const string &in) const", asMETHOD(Voice, interruptWait));
    method("bool stop() const", asMETHOD(Voice, stop));
    method("bool refresh_voice_list()", asMETHOD(Voice, refresh));
    method("string[]@ get_voice_names() const", asMETHOD(Voice, names));
    method("bool set_current_voice(int)", asMETHOD(Voice, select));
    method("bool speak_to_file(const string &in,const string &in) const", asMETHOD(Voice, toFile));
    method("bool get_active() const property", asMETHOD(Voice, activeVoice));
    method("bool get_speaking() const property", asMETHOD(Voice, speakingNow));
#define VOICE_PROPERTY(name, member)                                                                          \
    method("int get_" name "() const property", asMETHODPR(Voice, member, () const, int));                    \
    method("void set_" name "(int) property", asMETHODPR(Voice, member, (int), void));
    VOICE_PROPERTY("rate", rate)
    VOICE_PROPERTY("volume", volume)
    VOICE_PROPERTY("pitch", pitch)
#undef VOICE_PROPERTY
    global(e, "bool screen_reader_speak(int,const string &in)", readerSpeak);
    global(e, "bool screen_reader_speak_interrupt(int,const string &in)", readerInterrupt);
    global(e, "bool screen_reader_stop_speech(int)", readerStop);
    global(e, "bool screen_reader_is_running(int)", readerRunning);
    global(e, "bool screen_reader_unload_library(int)", readerUnload);
    global(e, "bool screen_reader_braille(int,const string &in)", readerBraille);
    global(e, "bool screen_reader_set_library_path(int,const string &in)", readerPath);
}

} // namespace bgt
