#include "runtime.hpp"
#include <windows.h>
#include <dinput.h>
#undef GetObject
#include <array>
#include <map>
#include <wrl/client.h>

namespace bgt {
namespace {
using Microsoft::WRL::ComPtr;
class Joystick {
    mutable std::atomic<int> refs{1};
    ComPtr<IDirectInput8W> input;
    ComPtr<IDirectInputDevice8W> device;
    std::vector<GUID> ids;
    std::vector<std::string> names;
    DIDEVCAPS capabilities{sizeof(DIDEVCAPS)};
    DIJOYSTATE2 state{};
    std::array<bool, 128> pressed{}, released{};
    std::array<bool, 6> axes{};
    int selected = -1;
    static BOOL CALLBACK enumerate(const DIDEVICEINSTANCEW *instance, void *context) {
        auto *self = static_cast<Joystick *>(context);
        self->ids.push_back(instance->guidInstance);
        self->names.push_back(utf8(instance->tszProductName));
        return DIENUM_CONTINUE;
    }
    static BOOL CALLBACK object(const DIDEVICEOBJECTINSTANCEW *item, void *context) {
        auto *self = static_cast<Joystick *>(context);
        const DWORD offsets[] = {DIJOFS_X, DIJOFS_Y, DIJOFS_Z, DIJOFS_RX, DIJOFS_RY, DIJOFS_RZ};
        for (int i = 0; i < 6; ++i)
            if (item->dwOfs == offsets[i])
                self->axes[i] = true;
        DIPROPRANGE range{};
        range.diph.dwSize = sizeof(range);
        range.diph.dwHeaderSize = sizeof(range.diph);
        range.diph.dwHow = DIPH_BYID;
        range.diph.dwObj = item->dwType;
        range.lMin = -1000;
        range.lMax = 1000;
        self->device->SetProperty(DIPROP_RANGE, &range.diph);
        return DIENUM_CONTINUE;
    }

  public:
    Joystick() {
        if (SUCCEEDED(DirectInput8Create(GetModuleHandleW(nullptr), DIRECTINPUT_VERSION, IID_IDirectInput8W,
                                         reinterpret_cast<void **>(input.GetAddressOf()), nullptr)))
            refresh();
    }
    ~Joystick() {
        if (device)
            device->Unacquire();
    }
    void addRef() const {
        ++refs;
    }
    void release() const {
        if (--refs == 0)
            delete this;
    }
    bool refresh() {
        ids.clear();
        names.clear();
        return input &&
               SUCCEEDED(input->EnumDevices(DI8DEVCLASS_GAMECTRL, enumerate, this, DIEDFL_ATTACHEDONLY));
    }
    bool set(int index) {
        if (device)
            device->Unacquire();
        device.Reset();
        selected = -1;
        pressed.fill(false);
        released.fill(false);
        axes.fill(false);
        if (!input || index < 0 || static_cast<size_t>(index) >= ids.size() ||
            FAILED(input->CreateDevice(ids[index], &device, nullptr)))
            return false;
        if (FAILED(device->SetDataFormat(&c_dfDIJoystick2)) ||
            FAILED(device->SetCooperativeLevel(GetDesktopWindow(), DISCL_NONEXCLUSIVE | DISCL_BACKGROUND))) {
            device.Reset();
            return false;
        }
        capabilities.dwSize = sizeof(capabilities);
        device->GetCapabilities(&capabilities);
        device->EnumObjects(object, this, DIDFT_AXIS);
        selected = index;
        device->Acquire();
        return update();
    }
    bool update() {
        if (!device)
            return false;
        auto result = device->Poll();
        if (FAILED(result)) {
            result = device->Acquire();
            if (FAILED(result))
                return false;
            device->Poll();
        }
        return SUCCEEDED(device->GetDeviceState(sizeof(state), &state));
    }
    bool down(int index) {
        return index >= 0 && index < 128 && update() && (state.rgbButtons[index] & 128) != 0;
    }
    bool up(int index) {
        return index >= 0 && index < 128 && !down(index);
    }
    bool press(int index) {
        if (index < 0 || index >= 128)
            return false;
        bool value = down(index), result = value && !pressed[index];
        pressed[index] = value;
        return result;
    }
    bool releaseButton(int index) {
        if (index < 0 || index >= 128)
            return false;
        bool value = down(index), result = !value && released[index];
        released[index] = value;
        return result;
    }
    bool povCentered(int index) {
        return index >= 0 && index < 4 && update() && LOWORD(state.rgdwPOV[index]) == 0xffff;
    }
    CScriptArray *list() const {
        return stringArray(names);
    }
    CScriptArray *buttons(const std::string &mode) {
        auto *result = CScriptArray::Create(active->engine->GetTypeInfoByDecl("array<int>"));
        for (int index = 0; index < static_cast<int>(capabilities.dwButtons) && index < 128; ++index) {
            bool value = mode == "buttons_down"      ? down(index)
                         : mode == "buttons_up"      ? up(index)
                         : mode == "buttons_pressed" ? press(index)
                                                     : releaseButton(index);
            if (value)
                result->InsertLast(&index);
        }
        return result;
    }
    void property(asIScriptGeneric *g, const std::string &name) {
        if (name == "active") {
            g->SetReturnByte(device && update());
            return;
        }
        if (name == "joysticks") {
            g->SetReturnDWord(static_cast<asDWORD>(ids.size()));
            return;
        }
        if (name == "preferred_joystick") {
            g->SetReturnDWord(ids.empty() ? -1 : 0);
            return;
        }
        if (name == "name") {
            new (g->GetAddressOfReturnLocation()) std::string(selected >= 0 ? names[selected] : "");
            return;
        }
        if (name.rfind("has_", 0) == 0) {
            std::map<std::string, int> index{{"has_x", 0},   {"has_y", 1},   {"has_z", 2},
                                             {"has_r_x", 3}, {"has_r_y", 4}, {"has_r_z", 5}};
            g->SetReturnByte(device && axes[index[name]]);
            return;
        }
        if (name == "buttons") {
            g->SetReturnDWord(device ? capabilities.dwButtons : 0);
            return;
        }
        if (name == "povs") {
            g->SetReturnDWord(device ? capabilities.dwPOVs : 0);
            return;
        }
        if (name == "sliders") {
            g->SetReturnDWord(device && capabilities.dwAxes > 6 ? std::min<DWORD>(capabilities.dwAxes - 6, 2)
                                                                : 0);
            return;
        }
        if (!update()) {
            g->SetReturnDWord(0);
            return;
        }
        const std::map<std::string, LONG *> values{{"x", &state.lX},
                                                   {"y", &state.lY},
                                                   {"z", &state.lZ},
                                                   {"r_x", &state.lRx},
                                                   {"r_y", &state.lRy},
                                                   {"r_z", &state.lRz},
                                                   {"slider_1", &state.rglSlider[0]},
                                                   {"slider_2", &state.rglSlider[1]},
                                                   {"v_x", &state.lVX},
                                                   {"v_y", &state.lVY},
                                                   {"v_z", &state.lVZ},
                                                   {"vr_x", &state.lVRx},
                                                   {"vr_y", &state.lVRy},
                                                   {"vr_z", &state.lVRz},
                                                   {"v_slider_1", &state.rglVSlider[0]},
                                                   {"v_slider_2", &state.rglVSlider[1]},
                                                   {"a_x", &state.lAX},
                                                   {"a_y", &state.lAY},
                                                   {"a_z", &state.lAZ},
                                                   {"ar_x", &state.lARx},
                                                   {"ar_y", &state.lARy},
                                                   {"ar_z", &state.lARz},
                                                   {"a_slider_1", &state.rglASlider[0]},
                                                   {"a_slider_2", &state.rglASlider[1]},
                                                   {"f_x", &state.lFX},
                                                   {"f_y", &state.lFY},
                                                   {"f_z", &state.lFZ},
                                                   {"fr_x", &state.lFRx},
                                                   {"fr_y", &state.lFRy},
                                                   {"fr_z", &state.lFRz},
                                                   {"f_slider_1", &state.rglFSlider[0]},
                                                   {"f_slider_2", &state.rglFSlider[1]}};
        auto found = values.find(name);
        if (found != values.end())
            g->SetReturnDWord(*found->second);
        else if (name.rfind("pov_", 0) == 0)
            g->SetReturnDWord(state.rgdwPOV[name.back() - '1']);
        else
            exception("Unknown joystick property");
    }
};
Joystick *factory() {
    return new Joystick;
}
void generic(asIScriptGeneric *g) {
    auto *self = static_cast<Joystick *>(g->GetObject());
    std::string name = g->GetFunction()->GetName();
    if (name.rfind("get_", 0) == 0)
        self->property(g, name.substr(4));
    else
        g->SetReturnAddress(self->buttons(name));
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
    for (const std::string name : {"active", "has_x", "has_y", "has_z", "has_r_x", "has_r_y", "has_r_z"})
        checked(e->RegisterObjectMethod("joystick", ("bool get_" + name + "() property").c_str(),
                                        asFUNCTION(generic), asCALL_GENERIC),
                name);
    for (const std::string name :
         {"joysticks", "sliders", "buttons", "povs", "pov_1", "pov_2", "pov_3", "pov_4"})
        checked(e->RegisterObjectMethod("joystick", ("uint get_" + name + "() property").c_str(),
                                        asFUNCTION(generic), asCALL_GENERIC),
                name);
    checked(e->RegisterObjectMethod("joystick", "string get_name() property", asFUNCTION(generic),
                                    asCALL_GENERIC),
            "joystick name");
    checked(e->RegisterObjectMethod("joystick", "int get_preferred_joystick() property", asFUNCTION(generic),
                                    asCALL_GENERIC),
            "preferred joystick");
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
