#pragma once
// ============================================================================
// Betriebsregeln waehrend der Fahrt: duenne C++-Huelle um scripts/s_rules.lua (LuaJIT).
//  C++ liefert pro Frame Geschwindigkeit, dt und die Wegsuche (Train::pathAhead -> path.dist in Lua);
//  Lua entscheidet (Tempolimit, Signal, Zwangsbremse, Haltepunkte, Fahrplan, Wertung) und haelt den Zustand.
//  Optional: <map>/scenario.lua mit Hooks (onStart, onTick, onStationArrived, onSignalViolation, onFinish, onStop).
// ============================================================================
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

#include "rail/operations.h"
#include "script/lua_api.h"

namespace ops {

struct StopResult {
    std::string station;
    float planned = 0.0f, arrived = 0.0f;   // Sekunden seit Start
    float posError = 0.0f;                  // m: + = zu kurz, - = zu weit
    int punctPts = 0, posPts = 0;
    bool missed = false;
};

// Text von <map>/scenario.lua (leer, wenn es die Datei nicht gibt oder sie zu gross ist)
inline std::string loadScenarioText(const std::string& mapDir) {
    std::ifstream f(std::filesystem::path(mapDir) / "scenario.lua", std::ios::binary);
    if (!f) return std::string();
    std::ostringstream ss;
    ss << f.rdbuf();
    std::string t = ss.str();
    if (t.size() > 256 * 1024) { std::cerr << "scenario.lua ist zu gross (ueber 256 KB) und wird ignoriert." << std::endl; return std::string(); }
    return t;
}

class Runtime {
public:
    struct Msg { std::string text; float ttl = 0.0f; int level = 0; };   // level: 0 Info, 1 Warnung, 2 Fehler
    struct Hud {
        float limitKmh = 100.0f;
        bool  hasNextLimit = false; float nextLimitKmh = 0.0f; double nextLimitDist = 0.0;
        bool  hasSignal = false; bool signalHalt = false; double signalDist = 0.0; std::string signalName;
        bool  hasStop = false; std::string stopName; double stopDist = 0.0; float stopPlanned = 0.0f; bool stopOnPath = false;
        bool  dwelling = false; float dwellLeft = 0.0f;
        bool  overspeed = false, brakeAdvice = false;
    };

    void start(const Data& d, const std::string& scenario = std::string()) {
        stop();
        script::refs().data = &d;
        script::refs().path = &m_path;
        script::selectTrainProfile();   // Bremswerte und Hooks des Zugs
        script::Engine& e = script::Engine::get();
        if (!e.begin("s_rules", "start")) return;
        lua_State* L = e.L();
        lua_newtable(L);
        lua_pushstring(L, scenario.c_str());
        lua_setfield(L, -2, "scenario");
        if (!e.invoke(1, 0)) return;
        m_active = true;
        pull();
    }
    void stop() {
        if (m_active) {
            script::Engine& e = script::Engine::get();
            if (e.begin("s_rules", "stop")) e.invoke(0, 0);
        }
        *this = Runtime();
    }

    bool active() const { return m_active; }
    bool finished() const { return m_finished; }
    bool emergency() const { return m_emerg; }
    double clock() const { return m_clock; }
    const Hud& hud() const { return m_hud; }
    const std::vector<Msg>& messages() const { return m_msgs; }
    const std::vector<StopResult>& results() const { return m_results; }
    float penalties() const { return m_penalty; }
    float score() const { return m_score; }   // 0..100
    static const char* rating(float score) { return score >= 90.0f ? "A" : score >= 75.0f ? "B" : score >= 55.0f ? "C" : "D"; }

    // Einmal pro Frame im Spiel (dt = 0 in der Pause)
    void update(const RailWorld& world, const Train& train, double dt, const Data& d) {
        if (!m_active || !train.valid()) return;
        script::refs().data = &d;
        script::refs().path = &m_path;
        train.pathAhead(world, 3000.0, m_path);   // Wegsuche bleibt in C++ (schnell); Lua fragt ueber path.dist ab
        script::Engine& e = script::Engine::get();
        if (!e.begin("s_rules", "update")) { m_active = false; return; }   // Skriptfehler: Regeln aus, Spiel laeuft weiter
        lua_State* L = e.L();
        lua_pushnumber(L, train.speed());
        lua_pushnumber(L, dt);
        if (!e.invoke(2, 0)) { m_active = false; return; }
        pull();
    }

private:
    void pull() {
        script::Engine& e = script::Engine::get();
        if (!e.begin("s_rules", "state")) return;
        lua_State* L = e.L();
        if (!e.invoke(0, 1)) return;
        if (lua_istable(L, -1)) {
            const int S = lua_gettop(L);
            m_finished = e.boolean(S, "finished"); m_emerg = e.boolean(S, "emergency");
            m_clock = e.num(S, "clock"); m_penalty = static_cast<float>(e.num(S, "penalty")); m_score = static_cast<float>(e.num(S, "score", 100.0));
            lua_getfield(L, S, "hud");
            if (lua_istable(L, -1)) {
                const int H = lua_gettop(L);
                Hud h;
                h.limitKmh = static_cast<float>(e.num(H, "limitKmh", 100.0));
                h.hasNextLimit = e.boolean(H, "hasNextLimit"); h.nextLimitKmh = static_cast<float>(e.num(H, "nextLimitKmh")); h.nextLimitDist = e.num(H, "nextLimitDist");
                h.hasSignal = e.boolean(H, "hasSignal"); h.signalHalt = e.boolean(H, "signalHalt"); h.signalDist = e.num(H, "signalDist"); h.signalName = e.str(H, "signalName");
                h.hasStop = e.boolean(H, "hasStop"); h.stopName = e.str(H, "stopName"); h.stopDist = e.num(H, "stopDist"); h.stopPlanned = static_cast<float>(e.num(H, "stopPlanned"));
                h.stopOnPath = e.boolean(H, "stopOnPath"); h.dwelling = e.boolean(H, "dwelling"); h.dwellLeft = static_cast<float>(e.num(H, "dwellLeft"));
                h.overspeed = e.boolean(H, "overspeed"); h.brakeAdvice = e.boolean(H, "brakeAdvice");
                m_hud = std::move(h);
            }
            lua_pop(L, 1);
            m_msgs.clear();
            lua_getfield(L, S, "msgs");
            if (lua_istable(L, -1)) {
                const int n = static_cast<int>(lua_objlen(L, -1));
                for (int i = 1; i <= n; ++i) {
                    lua_rawgeti(L, -1, i);
                    if (lua_istable(L, -1)) { Msg m; m.text = e.str(-1, "text"); m.ttl = static_cast<float>(e.num(-1, "ttl")); m.level = static_cast<int>(e.num(-1, "level")); m_msgs.push_back(std::move(m)); }
                    lua_pop(L, 1);
                }
            }
            lua_pop(L, 1);
            lua_getfield(L, S, "results");
            if (lua_istable(L, -1)) {
                const int n = static_cast<int>(lua_objlen(L, -1));
                if (static_cast<size_t>(n) != m_results.size()) {   // nur bei Aenderung neu lesen
                    m_results.clear();
                    for (int i = 1; i <= n; ++i) {
                        lua_rawgeti(L, -1, i);
                        if (lua_istable(L, -1)) {
                            StopResult r;
                            r.station = e.str(-1, "station"); r.planned = static_cast<float>(e.num(-1, "planned")); r.arrived = static_cast<float>(e.num(-1, "arrived"));
                            r.posError = static_cast<float>(e.num(-1, "posError")); r.punctPts = static_cast<int>(e.num(-1, "punctPts")); r.posPts = static_cast<int>(e.num(-1, "posPts"));
                            r.missed = e.boolean(-1, "missed");
                            m_results.push_back(std::move(r));
                        }
                        lua_pop(L, 1);
                    }
                }
            }
            lua_pop(L, 1);
        }
        e.pop(1);
    }

    bool m_active = false, m_finished = false, m_emerg = false;
    double m_clock = 0.0;
    float m_penalty = 0.0f, m_score = 100.0f;
    Hud m_hud;
    std::vector<Msg> m_msgs;
    std::vector<StopResult> m_results;
    std::vector<Train::PathSeg> m_path;
};

}  // namespace ops