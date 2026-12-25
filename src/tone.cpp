#include "runtime.hpp"
#include <windows.h>
#undef GetObject
#include <algorithm>
#include <cmath>
#include <cstring>
#include <fstream>
#include <map>
#include <numbers>
#include <sstream>

namespace bgt {
namespace {
constexpr double rate = 44100;
class Synth {
    mutable std::atomic<int> refs{1};
    std::vector<float> samples;
    size_t cursor = 0;
    double attack = 0, release = 0;
    bool ensure(size_t frames) {
        if (frames > 32 * 1024 * 1024) {
            exception("Synthesized audio exceeds 256 MiB");
            return false;
        }
        if (samples.size() < frames * 2)
            samples.resize(frames * 2);
        return true;
    }

  public:
    bool reverb = false;
    std::map<std::string, double> settings{
        {"tempo", 120},           {"waveform_type", 1},   {"note_transpose", 0},
        {"freq_transpose", 0},    {"volume", 0},          {"pan", 0},
        {"reverb_room_size", 50}, {"reverb_damping", 50}, {"reverb_wet_level", 15},
        {"reverb_dry_level", 35}, {"reverb_decay", 2500}};
    void addRef() const {
        ++refs;
    }
    void releaseRef() const {
        if (--refs == 0)
            delete this;
    }
    bool reset() {
        samples.clear();
        cursor = 0;
        return true;
    }
    double milliseconds(double beats) const {
        return beats * 60000 / settings.at("tempo");
    }
    double positionMs() const {
        return cursor * 1000 / rate;
    }
    double lengthMs() const {
        return samples.size() * 500 / rate;
    }
    double position() const {
        return positionMs() / milliseconds(1);
    }
    double length() const {
        return lengthMs() / milliseconds(1);
    }
    bool seek(double value) {
        if (!std::isfinite(value) || value < 0 || value > 32 * 1024 * 1024 * 1000.0 / rate)
            return false;
        auto frame = static_cast<size_t>(value * rate / 1000);
        if (!ensure(frame))
            return false;
        cursor = frame;
        return true;
    }
    bool rest(double value) {
        return seek(positionMs() + value);
    }
    bool rewind(double value) {
        return seek(std::max(0.0, positionMs() - value));
    }
    bool fades(double in, double out) {
        if (!std::isfinite(in) || !std::isfinite(out) || in < 0 || out < 0)
            return false;
        attack = in;
        release = out;
        return true;
    }
    bool generate(const std::string &input, double duration, bool notes, double bend = 0, double start = 0,
                  double bendLength = 0) {
        if (!std::isfinite(duration) || duration <= 0 || !std::isfinite(bend) || !std::isfinite(start) ||
            !std::isfinite(bendLength) || start < 0 || bendLength < 0)
            return false;
        std::vector<double> frequencies;
        std::istringstream source(input);
        std::string item;
        try {
            while (std::getline(source, item, ',')) {
                auto first = item.find_first_not_of(" \t\r\n"), last = item.find_last_not_of(" \t\r\n");
                if (first == std::string::npos)
                    return false;
                item = item.substr(first, last - first + 1);
                double frequency;
                if (notes) {
                    if (item.size() < 2 || item[0] < 'A' || item[0] > 'G')
                        return false;
                    static const int offsets[]{9, 11, 0, 2, 4, 5, 7};
                    int semitone = offsets[item[0] - 'A'];
                    size_t position = 1;
                    if (item[position] == '#' || item[position] == 'b') {
                        semitone += item[position] == '#' ? 1 : -1;
                        ++position;
                    }
                    size_t end = 0;
                    int octave = std::stoi(item.substr(position), &end);
                    if (end != item.size() - position)
                        return false;
                    double midi = 12 * (octave + 1) + semitone;
                    if (midi < 12 || midi > 111)
                        return false;
                    frequency = 440 * std::pow(2.0, (midi + settings["note_transpose"] - 69) / 12);
                } else {
                    size_t end = 0;
                    frequency = std::stod(item, &end) + settings["freq_transpose"];
                    if (end != item.size())
                        return false;
                }
                if (!std::isfinite(frequency) || frequency < 1 || frequency > 20000)
                    return false;
                frequencies.push_back(frequency);
            }
        } catch (...) {
            return false;
        }
        if (frequencies.empty() || frequencies.size() > 128 || duration > 32 * 1024 * 1024 * 1000.0 / rate)
            return false;
        size_t frames = static_cast<size_t>(duration * rate / 1000);
        size_t tail = reverb ? static_cast<size_t>(settings["reverb_decay"] * rate / 1000) : 0;
        if (!ensure(cursor + frames + tail))
            return false;
        std::vector<float> mono(frames + tail);
        double volume =
            settings["volume"] <= -100 ? 0 : std::pow(10.0, settings["volume"] / 20) / frequencies.size();
        for (double frequency : frequencies) {
            double phase = 0;
            for (size_t i = 0; i < frames; ++i) {
                double time = i * 1000 / rate;
                double fraction = bendLength > 0 ? std::clamp((time - start) / bendLength, 0.0, 1.0)
                                                 : (time >= start ? 1 : 0);
                double changed =
                    notes ? frequency * std::pow(2, bend * fraction / 12) : frequency + bend * fraction;
                changed = std::clamp(changed, 1.0, 20000.0);
                double wave = 0, cycle = phase - std::floor(phase);
                int type = static_cast<int>(settings["waveform_type"]);
                if (type == 1)
                    wave = 2 * cycle - 1;
                else if (type == 2)
                    wave = cycle < 0.5 ? 1 : -1;
                else if (type == 3)
                    wave = std::sin(2 * std::numbers::pi * phase);
                else
                    wave = 1 - 4 * std::abs(cycle - 0.5);
                double envelope = 1;
                if (attack > 0)
                    envelope = std::min(envelope, time / attack);
                if (release > 0)
                    envelope = std::min(envelope, (duration - time) / release);
                mono[i] += static_cast<float>(wave * volume * std::max(0.0, envelope));
                phase += changed / rate;
                if ((i % 44100) == 0 && active && active->hasDeadline &&
                    std::chrono::steady_clock::now() >= active->deadline) {
                    asGetActiveContext()->Abort();
                    return false;
                }
            }
        }
        if (reverb) {
            auto dry = mono;
            double wet = settings["reverb_wet_level"] / 50, level = settings["reverb_dry_level"] / 50,
                   damping = settings["reverb_damping"] / 100;
            for (auto &sample : mono)
                sample = static_cast<float>(sample * level);
            for (double delayMs : {29.7, 37.1, 41.1, 43.7}) {
                size_t delay =
                    static_cast<size_t>(delayMs * (0.5 + settings["reverb_room_size"] / 100) * rate / 1000);
                delay = std::max<size_t>(delay, 1);
                std::vector<float> line(delay);
                float filtered = 0;
                double feedback =
                    std::pow(0.001, delay / (std::max(1.0, settings["reverb_decay"]) * rate / 1000));
                for (size_t i = 0; i < mono.size(); ++i) {
                    auto index = i % delay;
                    filtered = static_cast<float>(line[index] * (1 - damping) + filtered * damping);
                    line[index] = dry[i] + static_cast<float>(filtered * feedback);
                    mono[i] += static_cast<float>(filtered * wet / 4);
                }
            }
        }
        double pan = settings["pan"] / 100, left = pan > 0 ? 1 - pan : 1, right = pan < 0 ? 1 + pan : 1;
        for (size_t i = 0; i < mono.size(); ++i) {
            samples[(cursor + i) * 2] += static_cast<float>(mono[i] * left);
            samples[(cursor + i) * 2 + 1] += static_cast<float>(mono[i] * right);
        }
        return true;
    }
    std::string wave() const {
        std::string output(44 + samples.size() * 2, '\0');
        auto put16 = [&](size_t index, std::uint16_t value) {
            output[index] = static_cast<char>(value);
            output[index + 1] = static_cast<char>(value >> 8);
        };
        auto put32 = [&](size_t index, std::uint32_t value) {
            for (int i = 0; i < 4; ++i)
                output[index + i] = static_cast<char>(value >> (8 * i));
        };
        std::memcpy(output.data(), "RIFF", 4);
        put32(4, static_cast<std::uint32_t>(output.size() - 8));
        std::memcpy(output.data() + 8, "WAVEfmt ", 8);
        put32(16, 16);
        put16(20, 1);
        put16(22, 2);
        put32(24, 44100);
        put32(28, 44100 * 4);
        put16(32, 4);
        put16(34, 16);
        std::memcpy(output.data() + 36, "data", 4);
        put32(40, static_cast<std::uint32_t>(samples.size() * 2));
        for (size_t i = 0; i < samples.size(); ++i)
            put16(44 + i * 2, static_cast<std::int16_t>(std::clamp(samples[i], -1.0f, 1.0f) * 32767));
        return output;
    }
    bool write(const std::string &filename) const {
        auto data = wave();
        std::ofstream file(fs::u8path(filename), std::ios::binary);
        file.write(data.data(), data.size());
        return static_cast<bool>(file);
    }
};
Synth *factory() {
    return new Synth;
}
void dispatch(asIScriptGeneric *g) {
    auto *synth = static_cast<Synth *>(g->GetObject());
    std::string name = g->GetFunction()->GetName();
    auto number = [&](asUINT index) { return g->GetArgDouble(index); };
    auto text = [&](asUINT index) -> const std::string & {
        return *static_cast<std::string *>(g->GetArgObject(index));
    };
    if (name.rfind("get_", 0) == 0) {
        auto key = name.substr(4);
        if (key == "reverb")
            g->SetReturnByte(synth->reverb);
        else if (key == "position_ms")
            g->SetReturnDouble(synth->positionMs());
        else if (key == "length_ms")
            g->SetReturnDouble(synth->lengthMs());
        else if (key == "position")
            g->SetReturnDouble(synth->position());
        else if (key == "length")
            g->SetReturnDouble(synth->length());
        else
            g->SetReturnDouble(synth->settings.at(key));
        return;
    }
    if (name.rfind("set_", 0) == 0 && name != "set_edge_fades") {
        auto key = name.substr(4);
        if (key == "reverb")
            synth->reverb = g->GetArgByte(0) != 0;
        else {
            double value = number(0);
            if (!std::isfinite(value))
                return;
            if (key == "tempo")
                value = std::clamp(value, 1.0, 1000.0);
            if (key == "waveform_type")
                value = std::clamp(value, 1.0, 4.0);
            if (key == "pan")
                value = std::clamp(value, -100.0, 100.0);
            if (key == "volume")
                value = std::clamp(value, -100.0, 0.0);
            if (key.rfind("reverb_", 0) == 0)
                value = std::clamp(value, 0.0, key == "reverb_decay" ? 10000.0 : 100.0);
            synth->settings[key] = value;
        }
        return;
    }
    if (name == "write_wave_sound") {
        g->SetReturnAddress(soundFromMemory(synth->wave()));
        return;
    }
    bool result = false;
    if (name == "reset")
        result = synth->reset();
    else if (name == "set_edge_fades")
        result = synth->fades(number(0), number(1));
    else if (name == "write_wave_file")
        result = synth->write(text(0));
    else if (name == "seek" || name == "seek_ms" || name == "rest" || name == "rest_ms" || name == "rewind" ||
             name == "rewind_ms") {
        double value = number(0);
        if (name.find("_ms") == std::string::npos)
            value = synth->milliseconds(value);
        result = name.rfind("seek", 0) == 0   ? synth->seek(value)
                 : name.rfind("rest", 0) == 0 ? synth->rest(value)
                                              : synth->rewind(value);
    } else {
        bool bend = name.find("bend") != std::string::npos, notes = name.rfind("note", 0) == 0,
             ms = name.find("_ms") != std::string::npos;
        double duration = number(bend ? 2 : 1), start = bend ? number(3) : 0, length = bend ? number(4) : 0;
        if (!ms) {
            duration = synth->milliseconds(duration);
            start = synth->milliseconds(start);
            length = synth->milliseconds(length);
        }
        result = synth->generate(text(0), duration, notes, bend ? number(1) : 0, start, length);
    }
    g->SetReturnByte(result);
}
} // namespace
void registerTone(asIScriptEngine *e) {
    checked(e->RegisterObjectType("tone_synth", 0, asOBJ_REF), "tone_synth");
    checked(e->RegisterObjectBehaviour("tone_synth", asBEHAVE_FACTORY, "tone_synth@ f()", asFUNCTION(factory),
                                       asCALL_CDECL),
            "tone factory");
    checked(e->RegisterObjectBehaviour("tone_synth", asBEHAVE_ADDREF, "void f()", asMETHOD(Synth, addRef),
                                       asCALL_THISCALL),
            "tone addref");
    checked(e->RegisterObjectBehaviour("tone_synth", asBEHAVE_RELEASE, "void f()",
                                       asMETHOD(Synth, releaseRef), asCALL_THISCALL),
            "tone release");
    auto method = [&](const std::string &d) {
        checked(e->RegisterObjectMethod("tone_synth", d.c_str(), asFUNCTION(dispatch), asCALL_GENERIC), d);
    };
    for (const std::string type : {"seek", "rest", "rewind"}) {
        method("bool " + type + "(double) const");
        method("bool " + type + "_ms(double) const");
    }
    for (const std::string type : {"freq", "note"}) {
        method("bool " + type + "(const string &in,double) const");
        method("bool " + type + "_ms(const string &in,double) const");
        method("bool " + type + "_bend(const string &in,double,double,double,double) const");
        method("bool " + type + "_bend_ms(const string &in,double,double,double,double) const");
    }
    method("bool set_edge_fades(double,double) const");
    method("bool write_wave_file(const string &in) const");
    method("sound@ write_wave_sound() const");
    method("bool reset() const");
    for (const std::string name :
         {"tempo", "waveform_type", "note_transpose", "freq_transpose", "volume", "pan", "reverb_room_size",
          "reverb_damping", "reverb_wet_level", "reverb_dry_level", "reverb_decay"}) {
        method("double get_" + name + "() const property");
        method("void set_" + name + "(double) property");
    }
    for (const std::string name : {"position", "position_ms", "length", "length_ms"})
        method("double get_" + name + "() const property");
    method("bool get_reverb() const property");
    method("void set_reverb(bool) property");
}
} // namespace bgt
