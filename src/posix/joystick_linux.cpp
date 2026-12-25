// Joystick for the POSIX build, over the kernel joystick API (/dev/input/js*).
// Sliders, velocity and force feedback report zero, which is all the kernel
// interface provides.
#include "runtime.hpp"

#include <fcntl.h>
#include <glob.h>
#include <linux/joystick.h>
#include <unistd.h>

#include <array>
#include <new>
#include <atomic>
#include <cstring>
#include <cstdlib>
#include <map>
#include <string>
#include <vector>

namespace bgt {
namespace {

void exception(const std::string &message) { throw std::runtime_error(message); }

class Joystick {
    mutable std::atomic<int> refs{1};
    std::vector<std::string> devices;
    std::vector<std::string> names;
    std::array<bool, 128> buttons{};
    std::array<bool, 128> pressed{};
    std::array<bool, 128> released{};
    std::array<int, 8> axes{};
    std::array<bool, 8> present{};
    std::array<std::uint32_t, 4> povs{};
    int handle = -1;
    int selected = -1;

    void closeDevice() {
        if (handle >= 0)
            ::close(handle);
        handle = -1;
    }

    void poll() {
        if (handle < 0)
            return;
        js_event event{};
        while (true) {
            auto got = ::read(handle, &event, sizeof(event));
            if (got != static_cast<ssize_t>(sizeof(event)))
                break;
            auto type = event.type & ~JS_EVENT_INIT;
            if (type == JS_EVENT_BUTTON) {
                if (event.number < buttons.size()) {
                    bool value = event.value != 0;
                    if (value && !buttons[event.number])
                        pressed[event.number] = true;
                    if (!value && buttons[event.number])
                        released[event.number] = true;
                    buttons[event.number] = value;
                }
            } else if (type == JS_EVENT_AXIS) {
                if (event.number < axes.size()) {
                    axes[event.number] = event.value;
                    present[event.number] = true;
                }
                if (event.number == 6 || event.number == 7) {
                    int index = event.number == 6 ? 0 : 1;
                    if (event.value < 0)
                        povs[index] = 27000;
                    else if (event.value > 0)
                        povs[index] = 9000;
                    else
                        povs[index] = 0xFFFFFFFFu;
                }
            }
        }
    }

  public:
    ~Joystick() { closeDevice(); }
    void addRef() { ++refs; }
    void release() {
        if (--refs == 0)
            delete this;
    }
    bool refresh() {
        devices.clear();
        names.clear();
        // A test can point the driver at a file of js_event records, which is how
        // the joystick path is exercised on a machine with no gamepad.
        if (const char *test = std::getenv("BGT_JOYSTICK_TEST_FILE")) {
            devices.push_back(test);
            names.push_back("test joystick");
            return true;
        }
        glob_t found{};
        if (::glob("/dev/input/js*", 0, nullptr, &found) == 0) {
            for (std::size_t i = 0; i < found.gl_pathc; ++i)
                devices.push_back(found.gl_pathv[i]);
            ::globfree(&found);
        }
        for (const auto &device : devices) {
            int fd = ::open(device.c_str(), O_RDONLY | O_NONBLOCK);
            char name[128]{};
            if (fd >= 0) {
                if (::ioctl(fd, JSIOCGNAME(sizeof(name)), name) < 0)
                    name[0] = 0;
                ::close(fd);
            }
            names.push_back(name[0] ? name : device);
        }
        return !devices.empty();
    }
    std::vector<std::string> *list() {
        if (devices.empty())
            refresh();
        auto *copy = new std::vector<std::string>(names);
        return copy;
    }
    bool set(int index) {
        if (devices.empty())
            refresh();
        if (index < 0 || static_cast<std::size_t>(index) >= devices.size())
            return false;
        closeDevice();
        handle = ::open(devices[index].c_str(), O_RDONLY | O_NONBLOCK);
        if (handle < 0)
            return false;
        selected = index;
        buttons.fill(false);
        axes.fill(0);
        present.fill(false);
        povs.fill(0xFFFFFFFFu);
        return true;
    }
    bool povCentered(int index) {
        poll();
        if (index < 1 || index > 4)
            return true;
        return povs[index - 1] == 0xFFFFFFFFu;
    }
    bool down(int button) {
        poll();
        return button >= 0 && button < 128 && buttons[button];
    }
    bool up(int button) { return !down(button); }
    bool press(int button) {
        poll();
        if (button < 0 || button >= 128)
            return false;
        bool value = pressed[button];
        pressed[button] = false;
        return value;
    }
    bool releaseButton(int button) {
        poll();
        if (button < 0 || button >= 128)
            return false;
        bool value = released[button];
        released[button] = false;
        return value;
    }
    std::vector<int> *buttonsNamed(const std::string &name) {
        poll();
        auto *result = new std::vector<int>;
        for (int i = 0; i < 128; ++i) {
            bool value = false;
            if (name == "buttons_down")
                value = buttons[i];
            else if (name == "buttons_up")
                value = !buttons[i];
            else if (name == "buttons_pressed") {
                value = pressed[i];
                pressed[i] = false;
            } else if (name == "buttons_released") {
                value = released[i];
                released[i] = false;
            }
            if (value)
                result->push_back(i);
        }
        return result;
    }
    void property(asIScriptGeneric *g, const std::string &name) {
        poll();
        if (name == "active" || name == "connected") {
            g->SetReturnByte(handle >= 0 ? 1 : 0);
            return;
        }
        if (name == "name") {
            std::string value = selected >= 0 && static_cast<std::size_t>(selected) < names.size() ? names[selected]
                                                                                                   : std::string{};
            new (g->GetAddressOfReturnLocation()) std::string(value);
            return;
        }
        if (name == "preferred_joystick") {
            g->SetReturnDWord(static_cast<asDWORD>(selected < 0 ? 0 : selected));
            return;
        }
        if (name == "joysticks") {
            if (devices.empty())
                refresh();
            g->SetReturnDWord(static_cast<asDWORD>(devices.size()));
            return;
        }
        if (name == "buttons") {
            g->SetReturnDWord(128);
            return;
        }
        if (name == "sliders") {
            g->SetReturnDWord((present[4] || present[5]) ? 2u : 0u);
            return;
        }
        if (name == "povs") {
            g->SetReturnDWord(4);
            return;
        }
        if (name.rfind("pov_", 0) == 0) {
            int index = name.back() - '1';
            g->SetReturnDWord(index >= 0 && index < 4 ? povs[index] : 0xFFFFFFFFu);
            return;
        }
        if (name.rfind("has_", 0) == 0) {
            auto axis = name.substr(4);
            int index = axis == "x" ? 0 : axis == "y" ? 1 : axis == "z" ? 2 : axis == "r_x" ? 3 : axis == "r_y" ? 4
                                                                                              : 5;
            g->SetReturnByte(present[index] ? 1 : 0);
            return;
        }
        // v_x, v_y, v_z, r_x ... report the axis value; a_ and f_ variants report 0.
        static const std::map<std::string, int> axisNames = {{"v_x", 0},  {"v_y", 1},  {"v_z", 2},  {"r_x", 3},
                                                             {"r_y", 4},  {"r_z", 5},  {"v_slider_1", 4},
                                                             {"v_slider_2", 5}};
        auto found = axisNames.find(name);
        if (found != axisNames.end()) {
            g->SetReturnDWord(static_cast<asDWORD>(axes[found->second]));
            return;
        }
        if (name.rfind("a_", 0) == 0 || name.rfind("f_", 0) == 0 || name.rfind("vr_", 0) == 0 ||
            name.rfind("ar_", 0) == 0 || name.rfind("fr_", 0) == 0) {
            g->SetReturnDWord(0);
            return;
        }
        exception("Unknown joystick property");
    }
};

Joystick *factory() { return new Joystick; }

void generic(asIScriptGeneric *g) {
    auto *self = static_cast<Joystick *>(g->GetObject());
    std::string name = g->GetFunction()->GetName();
    if (name.rfind("get_", 0) == 0) {
        self->property(g, name.substr(4));
        return;
    }
    if (name == "set_preferred_joystick") {
        self->set(static_cast<int>(g->GetArgDWord(0)));
        return;
    }
    g->SetReturnAddress(self->buttonsNamed(name));
}

} // namespace

void registerJoystick(asIScriptEngine *e) {
    checked(e->RegisterObjectType("joystick", 0, asOBJ_REF), "joystick");
    checked(e->RegisterObjectBehaviour("joystick", asBEHAVE_FACTORY, "joystick@ f()", asFUNCTION(factory),
                                       asCALL_CDECL),
            "joystick factory");
    checked(e->RegisterObjectBehaviour("joystick", asBEHAVE_ADDREF, "void f()", asMETHOD(Joystick, addRef),
                                       asCALL_THISCALL),
            "joystick addref");
    checked(e->RegisterObjectBehaviour("joystick", asBEHAVE_RELEASE, "void f()", asMETHOD(Joystick, release),
                                       asCALL_THISCALL),
            "joystick release");
    auto method = [&](const char *d, asSFuncPtr f) {
        checked(e->RegisterObjectMethod("joystick", d, f, asCALL_THISCALL), d);
    };
    method("bool set(int)", asMETHOD(Joystick, set));
    method("bool refresh_joystick_list()", asMETHOD(Joystick, refresh));
    method("string[]@ list_joysticks() const", asMETHOD(Joystick, list));
    method("bool pov_centered(int)", asMETHOD(Joystick, povCentered));
    method("bool button_down(int)", asMETHOD(Joystick, down));
    method("bool button_up(int)", asMETHOD(Joystick, up));
    method("bool button_pressed(int)", asMETHOD(Joystick, press));
    method("bool button_released(int)", asMETHOD(Joystick, releaseButton));
    for (const std::string name : {"buttons_down", "buttons_up", "buttons_pressed", "buttons_released"})
        checked(e->RegisterObjectMethod("joystick", ("int[]@ " + name + "()").c_str(), asFUNCTION(generic),
                                        asCALL_GENERIC),
                name);
    for (const std::string name : {"active", "connected", "has_x", "has_y", "has_z", "has_r_x", "has_r_y", "has_r_z"})
        checked(e->RegisterObjectMethod("joystick", ("bool get_" + name + "() property").c_str(),
                                        asFUNCTION(generic), asCALL_GENERIC),
                name);
    for (const std::string name : {"joysticks", "sliders", "buttons", "povs", "pov_1", "pov_2", "pov_3", "pov_4"})
        checked(e->RegisterObjectMethod("joystick", ("uint get_" + name + "() property").c_str(),
                                        asFUNCTION(generic), asCALL_GENERIC),
                name);
    checked(e->RegisterObjectMethod("joystick", "string get_name() property", asFUNCTION(generic), asCALL_GENERIC),
            "joystick name");
    checked(e->RegisterObjectMethod("joystick", "int get_preferred_joystick() property", asFUNCTION(generic),
                                    asCALL_GENERIC),
            "preferred joystick");
    checked(e->RegisterObjectMethod("joystick", "void set_preferred_joystick(int) property", asFUNCTION(generic),
                                    asCALL_GENERIC),
            "preferred joystick setter");
    for (const std::string prefix : {"", "v_", "a_", "f_"})
        for (const std::string coordinate : {"x", "y", "z", "slider_1", "slider_2"}) {
            auto name = prefix + coordinate;
            checked(e->RegisterObjectMethod("joystick", ("long get_" + name + "() property").c_str(),
                                            asFUNCTION(generic), asCALL_GENERIC),
                    name);
        }
    for (const std::string prefix : {"r_", "vr_", "ar_", "fr_"})
        for (const std::string coordinate : {"x", "y", "z"}) {
            auto name = prefix + coordinate;
            checked(e->RegisterObjectMethod("joystick", ("long get_" + name + "() property").c_str(),
                                            asFUNCTION(generic), asCALL_GENERIC),
                    name);
        }
}

} // namespace bgt
