#include "runtime.hpp"
#include <algorithm>
#include <cmath>
#include <map>
#include <numeric>
#include <queue>
#include <unordered_map>

namespace bgt {
namespace {
class Combination {
    mutable std::atomic<int> refs{1};
    asUINT items = 0, size = 0;
    bool unique = false, available = false, first = false;
    std::vector<int> value;

  public:
    void addRef() const {
        ++refs;
    }
    void release() const {
        if (--refs == 0)
            delete this;
    }
    void reset() {
        available = false;
        value.clear();
    }
    bool generate(asUINT n, asUINT k, bool distinct) {
        reset();
        if (n < 2 || k < 2 || k > 4096 || n > INT32_MAX || (distinct && (n < 3 || k >= n)))
            return false;
        items = n;
        size = k;
        unique = distinct;
        value.resize(size);
        if (unique)
            std::iota(value.begin(), value.end(), 0);
        available = first = true;
        return true;
    }
    bool all(asUINT n, asUINT k) {
        return generate(n, k, false);
    }
    bool distinct(asUINT n, asUINT k) {
        return generate(n, k, true);
    }
    bool next(CScriptArray *result) {
        if (!result || !available)
            return false;
        if (first)
            first = false;
        else {
            int index = static_cast<int>(size) - 1;
            if (unique) {
                while (index >= 0 && value[index] >= static_cast<int>(items - size + index))
                    --index;
                if (index < 0) {
                    available = false;
                    return false;
                }
                ++value[index];
                for (asUINT i = index + 1; i < size; ++i)
                    value[i] = value[i - 1] + 1;
            } else {
                while (index >= 0 && value[index] == static_cast<int>(items - 1)) {
                    value[index] = 0;
                    --index;
                }
                if (index < 0) {
                    available = false;
                    return false;
                }
                ++value[index];
            }
        }
        result->Resize(size);
        for (asUINT i = 0; i < size; ++i)
            *static_cast<int *>(result->At(i)) = value[i];
        return true;
    }
};
Combination *newCombination() {
    return new Combination;
}
struct Point {
    float x, y, z;
};
class Pathfinder {
    mutable std::atomic<int> refs{1};
    int width = 0, height = 0;
    bool diagonal = false, searching = false, cancelled = false;
    int desperation = 0, range = 0;
    asIScriptFunction *callback = nullptr;

  public:
    ~Pathfinder() {
        if (callback)
            callback->Release();
    }
    void addRef() const {
        ++refs;
    }
    void release() const {
        if (--refs == 0)
            delete this;
    }
    bool create(int x, int y) {
        if (searching || x < 1 || y < 1 || x > 10000 || y > 10000)
            return false;
        width = x;
        height = y;
        return true;
    }
    bool destroy() {
        if (searching)
            return false;
        width = height = 0;
        return true;
    }
    bool setCallback(asIScriptFunction *function) {
        if (searching)
            return false;
        if (function)
            function->AddRef();
        if (callback)
            callback->Release();
        callback = function;
        return callback != nullptr;
    }
    bool cancel() {
        cancelled = true;
        return true;
    }
    bool allowDiagonals() const {
        return diagonal;
    }
    void allowDiagonals(bool value) {
        if (!searching)
            diagonal = value;
    }
    int desperationFactor() const {
        return desperation;
    }
    void desperationFactor(int value) {
        if (!searching)
            desperation = std::clamp(value, 0, 9);
    }
    bool activeMap() const {
        return width > 0 && height > 0;
    }
    int searchRange() const {
        return range;
    }
    void searchRange(int value) {
        if (!searching)
            range = std::max(value, 0);
    }
    CScriptArray *find(int sx, int sy, int dx, int dy, const std::string &user) {
        auto *result = CScriptArray::Create(active->engine->GetTypeInfoByDecl("array<vector>"));
        if (searching || !callback || sx < 0 || sy < 0 || dx < 0 || dy < 0 || sx >= width || dx >= width ||
            sy >= height || dy >= height)
            return result;
        searching = true;
        cancelled = false;
        struct Guard {
            bool &flag;
            asIScriptContext *context;
            ~Guard() {
                context->Release();
                flag = false;
            }
        } guard{searching, active->engine->CreateContext()};
        auto index = [&](int x, int y) { return y * width + x; };
        auto inside = [&](int x, int y) { return x >= 0 && y >= 0 && x < width && y < height; };
        auto heuristic = [&](int x, int y) {
            int ax = std::abs(x - dx), ay = std::abs(y - dy);
            return diagonal ? std::max(ax, ay) + (std::sqrt(2.0) - 1) * std::min(ax, ay) : ax + ay;
        };
        struct Node {
            double cost;
            int parent, steps;
        };
        struct Candidate {
            double rank, cost;
            int id;
            bool operator<(const Candidate &other) const {
                return rank == other.rank ? id > other.id : rank > other.rank;
            }
        };
        std::priority_queue<Candidate> pending;
        std::unordered_map<int, Node> nodes;
        int start = index(sx, sy), goal = index(dx, dy);
        nodes[start] = {0, -1, 0};
        pending.push({heuristic(sx, sy), 0, start});
        while (!pending.empty() && !cancelled) {
            auto current = pending.top();
            pending.pop();
            auto known = nodes.find(current.id);
            if (known == nodes.end() || current.cost != known->second.cost)
                continue;
            if (current.id == goal) {
                std::vector<Point> path;
                for (int i = goal; i != -1 && i != start; i = nodes.at(i).parent)
                    path.push_back({static_cast<float>(i % width), static_cast<float>(i / width), 0});
                std::reverse(path.begin(), path.end());
                result->Resize(static_cast<asUINT>(path.size()));
                for (asUINT i = 0; i < result->GetSize(); ++i)
                    *static_cast<Point *>(result->At(i)) = path[i];
                break;
            }
            if (range && known->second.steps >= range)
                continue;
            int steps = known->second.steps + 1;
            int x = current.id % width, y = current.id / width;
            for (int yy = -1; yy <= 1 && !cancelled; ++yy)
                for (int xx = -1; xx <= 1 && !cancelled; ++xx) {
                    if ((!xx && !yy) || (!diagonal && xx && yy))
                        continue;
                    int nx = x + xx, ny = y + yy;
                    if (!inside(nx, ny))
                        continue;
                    auto *context = guard.context;
                    context->Prepare(callback);
                    context->SetArgDWord(0, nx);
                    context->SetArgDWord(1, ny);
                    context->SetArgDWord(2, x);
                    context->SetArgDWord(3, y);
                    context->SetArgObject(4, const_cast<std::string *>(&user));
                    if (context->Execute() != asEXECUTION_FINISHED) {
                        exception(context->GetExceptionString() ? context->GetExceptionString()
                                                                : "Pathfinder callback failed");
                        cancelled = true;
                        break;
                    }
                    int risk = static_cast<int>(context->GetReturnDWord());
                    if (risk < 0 || risk >= 10)
                        continue;
                    int next = index(nx, ny);
                    double cost =
                        current.cost + (xx && yy ? std::sqrt(2.0) : 1) + std::max(0, risk - desperation);
                    auto entry = nodes.find(next);
                    if (entry == nodes.end() || cost < entry->second.cost) {
                        nodes[next] = {cost, current.id, steps};
                        pending.push({cost + heuristic(nx, ny), cost, next});
                    }
                }
            if (nodes.size() > 2000000) {
                setError(-1, "Pathfinder state limit reached");
                break;
            }
            if (active->hasDeadline && std::chrono::steady_clock::now() >= active->deadline) {
                asGetActiveContext()->Abort();
                break;
            }
        }
        return result;
    }
};
Pathfinder *newPathfinder() {
    return new Pathfinder;
}
} // namespace
void registerAlgorithms(asIScriptEngine *e) {
    checked(e->RegisterObjectType("combination", 0, asOBJ_REF), "combination");
    checked(e->RegisterObjectBehaviour("combination", asBEHAVE_FACTORY, "combination@ f()",
                                       asFUNCTION(newCombination), asCALL_CDECL),
            "combination factory");
    checked(e->RegisterObjectBehaviour("combination", asBEHAVE_ADDREF, "void f()",
                                       asMETHOD(Combination, addRef), asCALL_THISCALL),
            "combination addref");
    checked(e->RegisterObjectBehaviour("combination", asBEHAVE_RELEASE, "void f()",
                                       asMETHOD(Combination, release), asCALL_THISCALL),
            "combination release");
    auto combination = [&](const char *d, asSFuncPtr f) {
        checked(e->RegisterObjectMethod("combination", d, f, asCALL_THISCALL), d);
    };
    combination("void reset()", asMETHOD(Combination, reset));
    combination("bool generate_unique_combinations(uint,uint)", asMETHOD(Combination, distinct));
    combination("bool generate_all_combinations(uint,uint)", asMETHOD(Combination, all));
    combination("bool next(int[]@+)", asMETHOD(Combination, next));
    checked(e->RegisterFuncdef("int pathfinder_callback(int,int,int,int,string)"), "pathfinder callback");
    checked(e->RegisterObjectType("pathfinder", 0, asOBJ_REF), "pathfinder");
    checked(e->RegisterObjectBehaviour("pathfinder", asBEHAVE_FACTORY, "pathfinder@ f()",
                                       asFUNCTION(newPathfinder), asCALL_CDECL),
            "pathfinder factory");
    checked(e->RegisterObjectBehaviour("pathfinder", asBEHAVE_ADDREF, "void f()",
                                       asMETHOD(Pathfinder, addRef), asCALL_THISCALL),
            "pathfinder addref");
    checked(e->RegisterObjectBehaviour("pathfinder", asBEHAVE_RELEASE, "void f()",
                                       asMETHOD(Pathfinder, release), asCALL_THISCALL),
            "pathfinder release");
    auto method = [&](const char *d, asSFuncPtr f) {
        checked(e->RegisterObjectMethod("pathfinder", d, f, asCALL_THISCALL), d);
    };
    method("bool create_map(int,int)", asMETHOD(Pathfinder, create));
    method("bool destroy_map()", asMETHOD(Pathfinder, destroy));
    method("bool cancel()", asMETHOD(Pathfinder, cancel));
    method("bool set_callback_function(pathfinder_callback@+)", asMETHOD(Pathfinder, setCallback));
    method("vector[]@ find(int,int,int,int,const string &in user_data=\"\")", asMETHOD(Pathfinder, find));
    method("bool get_allow_diagonals() const property",
           asMETHODPR(Pathfinder, allowDiagonals, () const, bool));
    method("void set_allow_diagonals(bool) property", asMETHODPR(Pathfinder, allowDiagonals, (bool), void));
    method("int get_desperation_factor() const property",
           asMETHODPR(Pathfinder, desperationFactor, () const, int));
    method("void set_desperation_factor(int) property",
           asMETHODPR(Pathfinder, desperationFactor, (int), void));
    method("int get_search_range() const property", asMETHODPR(Pathfinder, searchRange, () const, int));
    method("void set_search_range(int) property", asMETHODPR(Pathfinder, searchRange, (int), void));
    method("bool get_active() const property", asMETHOD(Pathfinder, activeMap));
}
} // namespace bgt
