#include "runtime.hpp"
#include <windows.h>
#include <algorithm>
#include <map>
#include <sapi.h>
#include <sphelper.h>
#include <wrl/client.h>

namespace bgt {
namespace {
using Microsoft::WRL::ComPtr;
bool comInitialized = false;
void initializeCom() {
    static bool attempted = false;
    if (!attempted) {
        attempted = true;
        auto result = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
        comInitialized = SUCCEEDED(result);
    }
}
std::wstring xml(const std::string &text) {
    auto value = wide(text);
    std::wstring escaped;
    for (wchar_t c : value) {
        if (c == L'&')
            escaped += L"&amp;";
        else if (c == L'<')
            escaped += L"&lt;";
        else if (c == L'>')
            escaped += L"&gt;";
        else
            escaped += c;
    }
    return escaped;
}
class Voice {
    mutable std::atomic<int> refs{1};
    ComPtr<ISpVoice> voice;
    std::vector<ComPtr<ISpObjectToken>> tokens;
    int pitchValue = 0;
    bool say(const std::string &text, bool interrupt, bool blocking) const {
        if (!voice)
            return false;
        std::wstring value =
            L"<pitch absmiddle=\"" + std::to_wstring(pitchValue) + L"\">" + xml(text) + L"</pitch>";
        auto flags = SPF_ASYNC | SPF_IS_XML | (interrupt ? SPF_PURGEBEFORESPEAK : 0);
        if (FAILED(voice->Speak(value.c_str(), flags, nullptr)))
            return false;
        if (blocking)
            while (voice->WaitUntilDone(10) == S_FALSE) {
                pumpMessages();
                if (active &&
                    (active->requestedExit ||
                     (active->hasDeadline && std::chrono::steady_clock::now() >= active->deadline))) {
                    voice->Speak(nullptr, SPF_PURGEBEFORESPEAK, nullptr);
                    asGetActiveContext()->Abort();
                    return false;
                }
            }
        return true;
    }

  public:
    Voice() {
        initializeCom();
        CoCreateInstance(CLSID_SpVoice, nullptr, CLSCTX_ALL, IID_PPV_ARGS(&voice));
        refresh();
    }
    void addRef() const {
        ++refs;
    }
    void release() const {
        if (--refs == 0)
            delete this;
    }
    bool speak(const std::string &text) const {
        return say(text, false, false);
    }
    bool interrupt(const std::string &text) const {
        return say(text, true, false);
    }
    bool wait(const std::string &text) const {
        return say(text, false, true);
    }
    bool interruptWait(const std::string &text) const {
        return say(text, true, true);
    }
    bool stop() const {
        return voice && SUCCEEDED(voice->Speak(nullptr, SPF_PURGEBEFORESPEAK, nullptr));
    }
    bool refresh() {
        tokens.clear();
        ComPtr<IEnumSpObjectTokens> enumeration;
        if (FAILED(SpEnumTokens(SPCAT_VOICES, nullptr, nullptr, &enumeration)))
            return false;
        ComPtr<ISpObjectToken> token;
        while (enumeration->Next(1, &token, nullptr) == S_OK) {
            tokens.push_back(token);
            token.Reset();
        }
        return true;
    }
    CScriptArray *names() const {
        std::vector<std::string> names;
        for (const auto &token : tokens) {
            wchar_t *description = nullptr;
            if (SUCCEEDED(SpGetDescription(token.Get(), &description))) {
                names.push_back(utf8(description));
                CoTaskMemFree(description);
            } else
                names.emplace_back();
        }
        return stringArray(names);
    }
    bool select(int index) {
        return voice && index >= 0 && static_cast<size_t>(index) < tokens.size() &&
               SUCCEEDED(voice->SetVoice(tokens[index].Get()));
    }
    bool activeVoice() const {
        return voice != nullptr;
    }
    bool speaking() const {
        SPVOICESTATUS status{};
        return voice && SUCCEEDED(voice->GetStatus(&status, nullptr)) &&
               status.dwRunningState == SPRS_IS_SPEAKING;
    }
    int rate() const {
        long value = -1;
        if (voice)
            voice->GetRate(&value);
        return static_cast<int>(value);
    }
    void rate(int value) {
        if (voice)
            voice->SetRate(std::clamp(value, -10, 10));
    }
    int volume() const {
        USHORT value = 0;
        if (!voice || FAILED(voice->GetVolume(&value)))
            return -1;
        return static_cast<int>(value) - 100;
    }
    void volume(int value) {
        if (voice)
            voice->SetVolume(static_cast<USHORT>(std::clamp(value, -100, 0) + 100));
    }
    int pitch() const {
        return pitchValue;
    }
    void pitch(int value) {
        pitchValue = std::clamp(value, -10, 10);
    }
    bool toFile(const std::string &filename, const std::string &text) const {
        if (!voice)
            return false;
        ComPtr<ISpStream> output;
        CSpStreamFormat format;
        format.AssignFormat(SPSF_22kHz16BitMono);
        if (FAILED(SPBindToFile(wide(filename).c_str(), SPFM_CREATE_ALWAYS, &output, &format.FormatId(),
                                format.WaveFormatExPtr())))
            return false;
        if (FAILED(voice->SetOutput(output.Get(), true)))
            return false;
        bool success = SUCCEEDED(voice->Speak(wide(text).c_str(), SPF_IS_NOT_XML, nullptr));
        voice->SetOutput(nullptr, true);
        output->Close();
        return success;
    }
};
Voice *factory() {
    return new Voice;
}
HMODULE nvda = nullptr;
std::map<int, std::string> readerPaths;
HMODULE systemAccess = nullptr;
ComPtr<IDispatch> jaws, windowEyes;
// Vendor automation identifiers and exported API names are documented by
// https://github.com/dkager/tolk (JAWS, Window-Eyes, System Access drivers).
bool automationCall(IDispatch *object, const wchar_t *name, WORD flags, std::vector<VARIANT> arguments,
                    VARIANT *result = nullptr) {
    if (!object)
        return false;
    DISPID id = 0;
    auto member = const_cast<wchar_t *>(name);
    if (FAILED(object->GetIDsOfNames(IID_NULL, &member, 1, LOCALE_USER_DEFAULT, &id)))
        return false;
    std::reverse(arguments.begin(), arguments.end());
    DISPPARAMS parameters{};
    parameters.rgvarg = arguments.data();
    parameters.cArgs = static_cast<UINT>(arguments.size());
    VARIANT output;
    VariantInit(&output);
    auto status = object->Invoke(id, IID_NULL, LOCALE_USER_DEFAULT, flags, &parameters,
                                 result ? result : &output, nullptr, nullptr);
    bool success = SUCCEEDED(status) && (result || output.vt != VT_BOOL || output.boolVal != VARIANT_FALSE);
    VariantClear(&output);
    return success;
}
bool readerAutomation(int reader) {
    initializeCom();
    auto &target = reader == 1 ? jaws : windowEyes;
    bool running = reader == 1 ? FindWindowW(L"JFWUI2", nullptr) != nullptr
                               : FindWindowW(L"GWMExternalControl", L"External Control") != nullptr;
    if (!running) {
        target.Reset();
        return false;
    }
    if (!target) {
        CLSID id{};
        auto text = reader == 1 ? L"{CCE5B1E5-B2ED-45D5-B09F-8EC54B75ABF4}"
                                : L"{76D4F4E6-3E5D-43E8-B9D9-FC58684A6B8C}";
        if (FAILED(CLSIDFromString(text, &id)) ||
            FAILED(CoCreateInstance(id, nullptr, CLSCTX_ALL, IID_PPV_ARGS(&target))))
            return false;
    }
    return target != nullptr;
}
ComPtr<IDispatch> windowEyesPart(const wchar_t *part) {
    ComPtr<IDispatch> object;
    VARIANT value;
    VariantInit(&value);
    if (automationCall(windowEyes.Get(), part, DISPATCH_PROPERTYGET, {}, &value) && value.vt == VT_DISPATCH &&
        value.pdispVal)
        object = value.pdispVal;
    VariantClear(&value);
    return object;
}
HMODULE saLibrary() {
    if (!systemAccess && active) {
        auto path = readerPaths.contains(3) ? fs::path(wide(readerPaths[3]))
                                            : active->executable.parent_path() / L"SAAPI64.dll";
        systemAccess = LoadLibraryExW(path.c_str(), nullptr, LOAD_LIBRARY_SEARCH_DEFAULT_DIRS);
    }
    return systemAccess;
}
bool saAction(const char *name, const std::wstring *text = nullptr) {
    auto library = saLibrary();
    auto function = library ? GetProcAddress(library, name) : nullptr;
    if (!function)
        return false;
    return text ? reinterpret_cast<bool(__stdcall *)(const wchar_t *)>(function)(text->c_str())
                : reinterpret_cast<bool(__stdcall *)()>(function)();
}
using NvdaTest = unsigned long(__stdcall *)();
using NvdaText = unsigned long(__stdcall *)(const wchar_t *);
bool nvdaRunning() {
    if (!nvda && active) {
        auto path = readerPaths.contains(4)
                        ? fs::path(wide(readerPaths[4]))
                        : active->executable.parent_path() / L"nvdaControllerClient64.dll";
        nvda = LoadLibraryExW(path.c_str(), nullptr, LOAD_LIBRARY_SEARCH_DEFAULT_DIRS);
    }
    auto test =
        nvda ? reinterpret_cast<NvdaTest>(GetProcAddress(nvda, "nvdaController_testIfRunning")) : nullptr;
    return test && test() == 0;
}
bool readerRunning(int reader) {
    if (reader == 1 || reader == 2)
        return readerAutomation(reader);
    if (reader == 3)
        return saAction("SA_IsRunning");
    return reader == 4 && nvdaRunning();
}
bool readerStop(int reader) {
    if (!readerRunning(reader))
        return false;
    if (reader == 1)
        return automationCall(jaws.Get(), L"StopSpeech", DISPATCH_METHOD, {});
    if (reader == 2) {
        auto speech = windowEyesPart(L"Speech");
        return automationCall(speech.Get(), L"Silence", DISPATCH_METHOD, {});
    }
    if (reader == 3)
        return saAction("SA_StopAudio");
    auto stop = reinterpret_cast<NvdaTest>(GetProcAddress(nvda, "nvdaController_cancelSpeech"));
    return stop && stop() == 0;
}
bool readerSpeak(int reader, const std::string &text) {
    if (!readerRunning(reader))
        return false;
    auto value = wide(text);
    if (reader == 3)
        return saAction("SA_SayW", &value);
    if (reader == 4) {
        auto say = reinterpret_cast<NvdaText>(GetProcAddress(nvda, "nvdaController_speakText"));
        return say && say(value.c_str()) == 0;
    }
    VARIANT message;
    VariantInit(&message);
    message.vt = VT_BSTR;
    message.bstrVal = SysAllocStringLen(value.data(), static_cast<UINT>(value.size()));
    VARIANT optional;
    VariantInit(&optional);
    optional.vt = VT_ERROR;
    optional.scode = DISP_E_PARAMNOTFOUND;
    VARIANT flush;
    VariantInit(&flush);
    flush.vt = VT_BOOL;
    flush.boolVal = VARIANT_FALSE;
    bool result = false;
    if (reader == 1)
        result = automationCall(jaws.Get(), L"SayString", DISPATCH_METHOD, {message, flush});
    else {
        auto speech = windowEyesPart(L"Speech");
        result = automationCall(speech.Get(), L"Speak", DISPATCH_METHOD, {message, optional});
    }
    VariantClear(&message);
    return result;
}
bool readerInterrupt(int reader, const std::string &text) {
    readerStop(reader);
    return readerSpeak(reader, text);
}
bool readerBraille(int reader, const std::string &text) {
    if (!readerRunning(reader))
        return false;
    auto value = wide(text);
    if (reader == 3)
        return saAction("SA_BrlShowTextW", &value);
    if (reader == 4) {
        auto write = reinterpret_cast<NvdaText>(GetProcAddress(nvda, "nvdaController_brailleMessage"));
        return write && write(value.c_str()) == 0;
    }
    if (reader == 1) {
        for (auto &character : value)
            if (character == L'"')
                character = L'\'';
        value = L"BrailleString(\"" + value + L"\")";
    }
    VARIANT message;
    VariantInit(&message);
    message.vt = VT_BSTR;
    message.bstrVal = SysAllocStringLen(value.data(), static_cast<UINT>(value.size()));
    VARIANT optional;
    VariantInit(&optional);
    optional.vt = VT_ERROR;
    optional.scode = DISP_E_PARAMNOTFOUND;
    bool result = false;
    if (reader == 1)
        result = automationCall(jaws.Get(), L"RunFunction", DISPATCH_METHOD, {message});
    else {
        auto braille = windowEyesPart(L"Braille");
        result = automationCall(braille.Get(), L"Display", DISPATCH_METHOD, {message, optional, optional});
    }
    VariantClear(&message);
    return result;
}
bool readerUnload(int reader) {
    if (reader == 1) {
        jaws.Reset();
        return true;
    }
    if (reader == 2) {
        windowEyes.Reset();
        return true;
    }
    if (reader == 3 && systemAccess) {
        FreeLibrary(systemAccess);
        systemAccess = nullptr;
        return true;
    }
    if (reader != 4 || !nvda)
        return false;
    FreeLibrary(nvda);
    nvda = nullptr;
    return true;
}
bool readerPath(int reader, const std::string &path) {
    if (reader < 1 || reader > 4)
        return false;
    readerUnload(reader);
    readerPaths[reader] = path;
    return true;
}
} // namespace
void shutdownSpeech() {
    for (int reader = 1; reader <= 4; ++reader)
        readerUnload(reader);
    if (comInitialized) {
        CoUninitialize();
        comInitialized = false;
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
    method("bool get_speaking() const property", asMETHOD(Voice, speaking));
#define VOICE_PROPERTY(name, member)                                                                         \
    method("int get_" name "() const property", asMETHODPR(Voice, member, () const, int));                   \
    method("void set_" name "(int) property", asMETHODPR(Voice, member, (int), void));
    VOICE_PROPERTY("rate", rate)
    VOICE_PROPERTY("volume", volume) VOICE_PROPERTY("pitch", pitch)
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
