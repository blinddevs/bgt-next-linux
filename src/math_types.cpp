#include "runtime.hpp"
#include <windows.h>
#undef GetObject
#include <algorithm>
#include <array>
#include <cmath>
#include <ctime>

namespace bgt {
namespace {
struct Vector {
    float x = 0, y = 0, z = 0;
};
void vectorConstruct(asIScriptGeneric *g) {
    Vector result;
    if (g->GetArgCount() == 1)
        result = *static_cast<Vector *>(g->GetArgObject(0));
    else if (g->GetArgCount() == 3)
        result = {g->GetArgFloat(0), g->GetArgFloat(1), g->GetArgFloat(2)};
    new (g->GetObject()) Vector(result);
}
void vectorMethod(asIScriptGeneric *g) {
    auto *self = static_cast<Vector *>(g->GetObject());
    std::string name = g->GetFunction()->GetName();
    Vector result = *self;
    if (name == "opAssign") {
        *self = *static_cast<Vector *>(g->GetArgObject(0));
        g->SetReturnAddress(self);
        return;
    }
    if (name == "length") {
        g->SetReturnFloat(std::sqrt(self->x * self->x + self->y * self->y + self->z * self->z));
        return;
    }
    if (name == "opEquals") {
        auto *other = static_cast<Vector *>(g->GetArgObject(0));
        g->SetReturnByte(self->x == other->x && self->y == other->y && self->z == other->z);
        return;
    }
    if (name.rfind("get_", 0) == 0 || name.rfind("set_", 0) == 0) {
        const float *source = name[0] == 'g' ? &self->x : &static_cast<Vector *>(g->GetArgObject(0))->x;
        float *destination = name[0] == 'g' ? &result.x : &self->x;
        float temporary[3]{};
        if (name[0] == 'g') {
            for (int i = 0; i < 3; ++i)
                temporary[i] = source[name[i + 4] == 'x' ? 0 : name[i + 4] == 'y' ? 1 : 2];
        } else {
            for (int i = 0; i < 3; ++i)
                temporary[name[i + 4] == 'x' ? 0 : name[i + 4] == 'y' ? 1 : 2] = source[i];
        }
        std::copy_n(temporary, 3, destination);
        if (name[0] == 'g')
            new (g->GetAddressOfReturnLocation()) Vector(result);
        return;
    }
    if (name.find("Add") != std::string::npos || name.find("Sub") != std::string::npos) {
        auto *other = static_cast<Vector *>(g->GetArgObject(0));
        float sign = name.find("Sub") != std::string::npos ? -1.0f : 1.0f;
        result = {self->x + other->x * sign, self->y + other->y * sign, self->z + other->z * sign};
    } else {
        float factor = g->GetArgFloat(0);
        if (name.find("Div") != std::string::npos) {
            if (factor == 0) {
                exception("Vector division by zero");
                return;
            }
            factor = 1 / factor;
        }
        result = {self->x * factor, self->y * factor, self->z * factor};
    }
    if (name.find("Assign") != std::string::npos) {
        *self = result;
        g->SetReturnAddress(self);
    } else
        new (g->GetAddressOfReturnLocation()) Vector(result);
}
void registerVector(asIScriptEngine *e, const std::string &type) {
    checked(e->RegisterObjectType(type.c_str(), sizeof(Vector),
                                  asOBJ_VALUE | asOBJ_POD | asGetTypeTraits<Vector>() |
                                      asOBJ_APP_CLASS_ALLFLOATS),
            type);
    for (const auto &declaration : std::vector<std::string>{"void f()", "void f(const " + type + " &in)",
                                                            "void f(float x,float y=0,float z=0)"})
        checked(e->RegisterObjectBehaviour(type.c_str(), asBEHAVE_CONSTRUCT, declaration.c_str(),
                                           asFUNCTION(vectorConstruct), asCALL_GENERIC),
                declaration);
    for (const auto &[name, offset] : std::vector<std::pair<const char *, int>>{
             {"x", asOFFSET(Vector, x)}, {"y", asOFFSET(Vector, y)}, {"z", asOFFSET(Vector, z)}})
        checked(e->RegisterObjectProperty(type.c_str(), (std::string("float ") + name).c_str(), offset),
                name);
    auto method = [&](const std::string &d) {
        checked(e->RegisterObjectMethod(type.c_str(), d.c_str(), asFUNCTION(vectorMethod), asCALL_GENERIC),
                d);
    };
    method(type + " &opAssign(const " + type + " &in)");
    method(type + " &opAddAssign(const " + type + " &in)");
    method(type + " &opSubAssign(const " + type + " &in)");
    method(type + " &opMulAssign(float)");
    method(type + " &opDivAssign(float)");
    method("bool opEquals(const " + type + " &in) const");
    method(type + " opAdd(const " + type + " &in) const");
    method(type + " opSub(const " + type + " &in) const");
    method(type + " opMul(float) const");
    method(type + " opMul_r(float) const");
    method(type + " opDiv(float) const");
    method("float length() const");
    for (const std::string order : {"xyz", "yzx", "zxy", "zyx", "yxz", "xzy"}) {
        method(type + " get_" + order + "() const property");
        method("void set_" + order + "(const " + type + " &in) property");
    }
}
const std::array<const char *, 12> months{"January",   "February", "March",    "April",
                                          "May",       "June",     "July",     "August",
                                          "September", "October",  "November", "December"};
const std::array<const char *, 7> weekdays{"Sunday",   "Monday", "Tuesday", "Wednesday",
                                           "Thursday", "Friday", "Saturday"};
class Calendar {
    mutable std::atomic<int> refs{1};
    mutable std::chrono::sys_seconds value{};
    std::chrono::year_month_day date() const {
        return std::chrono::year_month_day{std::chrono::floor<std::chrono::days>(value)};
    }
    std::chrono::hh_mm_ss<std::chrono::seconds> time() const {
        return std::chrono::hh_mm_ss{value - std::chrono::floor<std::chrono::days>(value)};
    }

  public:
    Calendar() {
        reset();
    }
    void addRef() const {
        ++refs;
    }
    void release() const {
        if (--refs == 0)
            delete this;
    }
    Calendar &assign(const Calendar &other) {
        value = other.value;
        return *this;
    }
    int compare(const Calendar &other) const {
        return value < other.value ? -1 : value > other.value ? 1 : 0;
    }
    bool set(int y, int m, int d, int h, int n, int s) const {
        std::chrono::year_month_day date{std::chrono::year(y), std::chrono::month(static_cast<unsigned>(m)),
                                         std::chrono::day(static_cast<unsigned>(d))};
        if (!date.ok() || y < 1 || y > 9999 || h < 0 || h > 23 || n < 0 || n > 59 || s < 0 || s > 59)
            return false;
        value = std::chrono::sys_days(date) + std::chrono::hours(h) + std::chrono::minutes(n) +
                std::chrono::seconds(s);
        return true;
    }
    bool reset() const {
        SYSTEMTIME t{};
        GetLocalTime(&t);
        return set(t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond);
    }
    bool addMonths(int count) {
        auto d = date();
        auto replacement = (d.year() / d.month()) + std::chrono::months(count);
        auto last = std::chrono::year_month_day{replacement / std::chrono::last};
        auto day = std::min(static_cast<unsigned>(d.day()), static_cast<unsigned>(last.day()));
        return set(static_cast<int>(replacement.year()),
                   static_cast<int>(static_cast<unsigned>(replacement.month())), day, hour(), minute(),
                   second());
    }
    bool addYears(int count) {
        if (count < -9999 || count > 9999)
            return false;
        return addMonths(count * 12);
    }
    bool addDays(int count) {
        value += std::chrono::days(count);
        return true;
    }
    bool addHours(int count) {
        value += std::chrono::hours(count);
        return true;
    }
    bool addMinutes(int count) {
        value += std::chrono::minutes(count);
        return true;
    }
    bool addSeconds(int count) {
        value += std::chrono::seconds(count);
        return true;
    }
    double seconds(Calendar *other) const {
        if (!other) {
            exception("Null calendar");
            return 0;
        }
        return static_cast<double>((value - other->value).count());
    }
    double minutes(Calendar *other) const {
        return seconds(other) / 60;
    }
    double hours(Calendar *other) const {
        return seconds(other) / 3600;
    }
    double days(Calendar *other) const {
        return seconds(other) / 86400;
    }
    double years(Calendar *other) const {
        return days(other) / 365;
    }
    double monthDifference(Calendar *other) const {
        return years(other) * 12;
    }
    int year() const {
        return static_cast<int>(date().year());
    }
    int month() const {
        return static_cast<unsigned>(date().month());
    }
    int day() const {
        return static_cast<unsigned>(date().day());
    }
    int weekday() const {
        return std::chrono::weekday{std::chrono::floor<std::chrono::days>(value)}.c_encoding();
    }
    bool leap() const {
        return date().year().is_leap();
    }
    int hour() const {
        return static_cast<int>(time().hours().count());
    }
    int minute() const {
        return static_cast<int>(time().minutes().count());
    }
    int second() const {
        return static_cast<int>(time().seconds().count());
    }
    std::string monthName() const {
        return months[month() - 1];
    }
    std::string weekdayName() const {
        return weekdays[weekday()];
    }
};
Calendar *newCalendar() {
    return new Calendar;
}
int dateYear() {
    return Calendar{}.year();
}
int dateMonth() {
    return Calendar{}.month();
}
int dateDay() {
    return Calendar{}.day();
}
int dateWeekday() {
    return Calendar{}.weekday();
}
int timeHour() {
    return Calendar{}.hour();
}
int timeMinute() {
    return Calendar{}.minute();
}
int timeSecond() {
    return Calendar{}.second();
}
std::string dateMonthName() {
    return Calendar{}.monthName();
}
std::string dateWeekdayName() {
    return Calendar{}.weekdayName();
}
} // namespace
void registerMathTypes(asIScriptEngine *e) {
    registerVector(e, "vector");
    registerVector(e, "vector3");
    checked(e->RegisterObjectType("calendar", 0, asOBJ_REF), "calendar");
    checked(e->RegisterObjectBehaviour("calendar", asBEHAVE_FACTORY, "calendar@ f()", asFUNCTION(newCalendar),
                                       asCALL_CDECL),
            "calendar factory");
    checked(e->RegisterObjectBehaviour("calendar", asBEHAVE_ADDREF, "void f()", asMETHOD(Calendar, addRef),
                                       asCALL_THISCALL),
            "calendar addref");
    checked(e->RegisterObjectBehaviour("calendar", asBEHAVE_RELEASE, "void f()", asMETHOD(Calendar, release),
                                       asCALL_THISCALL),
            "calendar release");
    auto method = [&](const char *d, asSFuncPtr f) {
        checked(e->RegisterObjectMethod("calendar", d, f, asCALL_THISCALL), d);
    };
    method("calendar &opAssign(const calendar &in)", asMETHOD(Calendar, assign));
    method("int opCmp(const calendar &in) const", asMETHOD(Calendar, compare));
    method("bool set(int,int,int,int hour=0,int minute=0,int second=0) const", asMETHOD(Calendar, set));
    method("bool reset() const", asMETHOD(Calendar, reset));
    method("bool add_years(int)", asMETHOD(Calendar, addYears));
    method("bool add_months(int)", asMETHOD(Calendar, addMonths));
    method("bool add_days(int)", asMETHOD(Calendar, addDays));
    method("bool add_hours(int)", asMETHOD(Calendar, addHours));
    method("bool add_minutes(int)", asMETHOD(Calendar, addMinutes));
    method("bool add_seconds(int)", asMETHOD(Calendar, addSeconds));
    method("double diff_years(calendar@+) const", asMETHOD(Calendar, years));
    method("double diff_months(calendar@+) const", asMETHOD(Calendar, monthDifference));
    method("double diff_days(calendar@+) const", asMETHOD(Calendar, days));
    method("double diff_hours(calendar@+) const", asMETHOD(Calendar, hours));
    method("double diff_minutes(calendar@+) const", asMETHOD(Calendar, minutes));
    method("double diff_seconds(calendar@+) const", asMETHOD(Calendar, seconds));
#define CAL_PROPERTY(name, member) method("int get_" name "() const property", asMETHOD(Calendar, member));
    CAL_PROPERTY("year", year)
    CAL_PROPERTY("month", month) CAL_PROPERTY("day", day) CAL_PROPERTY("weekday", weekday)
        CAL_PROPERTY("hour", hour) CAL_PROPERTY("minute", minute) CAL_PROPERTY("second", second)
#undef CAL_PROPERTY
            method("bool get_leap_year() const property", asMETHOD(Calendar, leap));
    method("string get_month_name() const property", asMETHOD(Calendar, monthName));
    method("string get_weekday_name() const property", asMETHOD(Calendar, weekdayName));
    global(e, "int get_DATE_YEAR() property", dateYear);
    global(e, "int get_DATE_MONTH() property", dateMonth);
    global(e, "int get_DATE_DAY() property", dateDay);
    global(e, "int get_DATE_WEEKDAY() property", dateWeekday);
    global(e, "string get_DATE_MONTH_NAME() property", dateMonthName);
    global(e, "string get_DATE_WEEKDAY_NAME() property", dateWeekdayName);
    global(e, "int get_TIME_HOUR() property", timeHour);
    global(e, "int get_TIME_MINUTE() property", timeMinute);
    global(e, "int get_TIME_SECOND() property", timeSecond);
}
} // namespace bgt
