#pragma once
// ============================================================================
// Schnittstelle C++ <-> Lua: was die Skripte von der Welt sehen duerfen (nur LESEN, keine Zeiger nach aussen).
//
//   rail.count() / rail.valid(i) / rail.length(i) / rail.sample(i, s) -> x,y,z, fx,fy,fz, radius
//   terrain.covers(x,z) / terrain.height(x,z) / terrain.chunks() / terrain.farChunks() / terrain.hasFit()
//   data.defaultLimit() / data.count(kind) / data.get(kind, i) / data.halt(i, clock)   kind: limits | signals | stations | mission
//   path.dist(track, s, dir)    Abstand voraus (nur im Zug-Update gueltig)
//   veg.count() / veg.model(i)
//   sys.exists(relativer Pfad) / sys.log(text)
// Indizes in Lua sind 1-basiert; mission[i].station ist ebenfalls 1-basiert.
// ============================================================================
#include <cmath>
#include <filesystem>
#include <string>
#include <vector>

#include "rail/operations.h"
#include "script/lua_vm.h"
#include "terrain/terrain.h"
#include "terrain/vegetation.h"

namespace script {

struct WorldRefs {
    const RailWorld* rail = nullptr;
    const Terrain* terrain = nullptr;
    const ops::Data* data = nullptr;
    const veg::Rules* vegRules = nullptr;
    const std::string* baseDir = nullptr;
    const std::vector<Train::PathSeg>* path = nullptr;   // vom Zug-Update gesetzt
};
inline WorldRefs& refs() { static WorldRefs r; return r; }

namespace detail {
inline const Track* trackAt(lua_State* L, int arg) {
    const RailWorld* w = refs().rail;
    const int i = static_cast<int>(luaL_checkinteger(L, arg)) - 1;
    if (!w || i < 0 || i >= static_cast<int>(w->tracks.size())) return nullptr;
    return &w->tracks[static_cast<size_t>(i)];
}
inline int l_rail_count(lua_State* L) { lua_pushinteger(L, refs().rail ? static_cast<lua_Integer>(refs().rail->tracks.size()) : 0); return 1; }
inline int l_rail_valid(lua_State* L) { const Track* t = trackAt(L, 1); lua_pushboolean(L, t && t->valid()); return 1; }
inline int l_rail_length(lua_State* L) { const Track* t = trackAt(L, 1); lua_pushnumber(L, t && t->valid() ? t->length() : 0.0); return 1; }
inline int l_rail_sample(lua_State* L) {
    const Track* t = trackAt(L, 1);
    if (!t || !t->valid()) return 0;
    const double s = std::clamp(luaL_checknumber(L, 2), 0.0, t->length());
    glm::dvec3 p, f;
    t->sample(s, p, f);
    const double R = t->radiusAtS(s);
    lua_pushnumber(L, p.x); lua_pushnumber(L, p.y); lua_pushnumber(L, p.z);
    lua_pushnumber(L, f.x); lua_pushnumber(L, f.y); lua_pushnumber(L, f.z);
    lua_pushnumber(L, R);
    return 7;
}
inline int l_terrain_covers(lua_State* L) { lua_pushboolean(L, refs().terrain && refs().terrain->coversWorld(luaL_checknumber(L, 1), luaL_checknumber(L, 2))); return 1; }
inline int l_terrain_height(lua_State* L) {
    double y;
    if (refs().terrain && refs().terrain->heightAt(luaL_checknumber(L, 1), luaL_checknumber(L, 2), y)) { lua_pushnumber(L, y); return 1; }
    return 0;
}
inline int l_terrain_chunks(lua_State* L) { lua_pushinteger(L, refs().terrain ? static_cast<lua_Integer>(refs().terrain->chunkCount()) : 0); return 1; }
inline int l_terrain_far(lua_State* L) { lua_pushinteger(L, refs().terrain ? static_cast<lua_Integer>(refs().terrain->farChunkCount()) : 0); return 1; }
inline int l_terrain_hasfit(lua_State* L) { lua_pushboolean(L, refs().terrain && refs().terrain->hasFitLayer()); return 1; }

inline int l_data_default(lua_State* L) { lua_pushnumber(L, refs().data ? refs().data->defaultLimitKmh : 100.0); return 1; }
inline int l_data_count(lua_State* L) {
    const ops::Data* d = refs().data;
    const std::string k = luaL_checkstring(L, 1);
    size_t n = 0;
    if (d) n = k == "limits" ? d->limits.size() : k == "signals" ? d->signals.size() : k == "stations" ? d->stations.size() : k == "mission" ? d->mission.size() : 0;
    lua_pushinteger(L, static_cast<lua_Integer>(n));
    return 1;
}
inline void setf(lua_State* L, const char* k, double v) { lua_pushnumber(L, v); lua_setfield(L, -2, k); }
inline void sets(lua_State* L, const char* k, const std::string& v) { lua_pushstring(L, v.c_str()); lua_setfield(L, -2, k); }
inline void setb(lua_State* L, const char* k, bool v) { lua_pushboolean(L, v); lua_setfield(L, -2, k); }
inline int l_data_get(lua_State* L) {
    const ops::Data* d = refs().data;
    const std::string k = luaL_checkstring(L, 1);
    const int i = static_cast<int>(luaL_checkinteger(L, 2)) - 1;
    if (!d || i < 0) return 0;
    if (k == "limits" && i < static_cast<int>(d->limits.size())) {
        const auto& o = d->limits[i]; lua_newtable(L);
        setf(L, "track", o.track + 1); setf(L, "s", o.s); setf(L, "dir", o.dir); setf(L, "kmh", o.kmh); setf(L, "px", o.px); setf(L, "pz", o.pz); setb(L, "stamped", o.stamped);
        return 1;
    }
    if (k == "signals" && i < static_cast<int>(d->signals.size())) {
        const auto& o = d->signals[i]; lua_newtable(L);
        sets(L, "name", o.name); setf(L, "track", o.track + 1); setf(L, "s", o.s); setf(L, "dir", o.dir); setf(L, "mode", static_cast<int>(o.mode));
        setf(L, "px", o.px); setf(L, "pz", o.pz); setb(L, "stamped", o.stamped);
        return 1;
    }
    if (k == "stations" && i < static_cast<int>(d->stations.size())) {
        const auto& o = d->stations[i]; lua_newtable(L);
        sets(L, "name", o.name); setf(L, "track", o.track + 1); setf(L, "s", o.s); setf(L, "dir", o.dir); setf(L, "px", o.px); setf(L, "pz", o.pz); setb(L, "stamped", o.stamped);
        return 1;
    }
    if (k == "mission" && i < static_cast<int>(d->mission.size())) {
        const auto& o = d->mission[i]; lua_newtable(L);
        setf(L, "station", o.station + 1); setf(L, "arrive", o.arrive); setf(L, "dwell", o.dwell);
        return 1;
    }
    return 0;
}
// Signalzustand: eine Quelle der Wahrheit (C++), damit 3D-Modell und Regeln dasselbe zeigen
inline int l_data_halt(lua_State* L) {
    const ops::Data* d = refs().data;
    const int i = static_cast<int>(luaL_checkinteger(L, 1)) - 1;
    const double clock = luaL_checknumber(L, 2);
    lua_pushboolean(L, d && i >= 0 && i < static_cast<int>(d->signals.size()) && ops::signalIsHalt(d->signals[i], clock));
    return 1;
}
inline int l_path_dist(lua_State* L) {
    const auto* path = refs().path;
    if (!path) return 0;
    const int track = static_cast<int>(luaL_checkinteger(L, 1)) - 1;
    const double s = luaL_checknumber(L, 2);
    const int dir = luaL_checknumber(L, 3) >= 0 ? 1 : -1;
    for (const Train::PathSeg& seg : *path) {
        if (seg.track != track || seg.w != dir) continue;
        const double along = (s - seg.s0) * seg.w;
        if (along < 0.0 || along > std::abs(seg.s1 - seg.s0)) continue;
        lua_pushnumber(L, seg.d0 + along);
        return 1;
    }
    return 0;
}
inline int l_veg_count(lua_State* L) { lua_pushinteger(L, refs().vegRules ? static_cast<lua_Integer>(refs().vegRules->species.size()) : 0); return 1; }
inline int l_veg_model(lua_State* L) {
    const int i = static_cast<int>(luaL_checkinteger(L, 1)) - 1;
    if (!refs().vegRules || i < 0 || i >= static_cast<int>(refs().vegRules->species.size())) return 0;
    lua_pushstring(L, refs().vegRules->species[static_cast<size_t>(i)].model.c_str());
    return 1;
}
// Nur relative Pfade innerhalb des Spielordners (kein "..", kein absoluter Pfad)
inline int l_sys_exists(lua_State* L) {
    const std::string rel = luaL_checkstring(L, 1);
    const bool bad = rel.empty() || rel.find("..") != std::string::npos || rel[0] == '/' || rel[0] == '\\' || rel.find(':') != std::string::npos;
    std::error_code ec;
    lua_pushboolean(L, !bad && refs().baseDir && std::filesystem::exists(*refs().baseDir + rel, ec));
    return 1;
}
inline int l_sys_log(lua_State* L) { std::cerr << "[Lua] " << luaL_checkstring(L, 1) << std::endl; return 0; }
}  // namespace detail

// Tabellen rail, terrain, data, path, veg, sys in den Lua-Zustand legen (nach init() und nach jedem Neuladen aufrufen)
inline void registerApi() {
    lua_State* L = Engine::get().L();
    if (!L) return;
    auto table = [&](const char* name, std::initializer_list<std::pair<const char*, lua_CFunction>> fns) {
        lua_newtable(L);
        for (const auto& f : fns) { lua_pushcfunction(L, f.second); lua_setfield(L, -2, f.first); }
        lua_setglobal(L, name);
    };
    table("rail", { { "count", detail::l_rail_count }, { "valid", detail::l_rail_valid }, { "length", detail::l_rail_length }, { "sample", detail::l_rail_sample } });
    table("terrain", { { "covers", detail::l_terrain_covers }, { "height", detail::l_terrain_height }, { "chunks", detail::l_terrain_chunks },
                       { "farChunks", detail::l_terrain_far }, { "hasFit", detail::l_terrain_hasfit } });
    table("data", { { "defaultLimit", detail::l_data_default }, { "count", detail::l_data_count }, { "get", detail::l_data_get }, { "halt", detail::l_data_halt } });
    table("path", { { "dist", detail::l_path_dist } });
    table("veg", { { "count", detail::l_veg_count }, { "model", detail::l_veg_model } });
    table("sys", { { "exists", detail::l_sys_exists }, { "log", detail::l_sys_log } });
}

// Zugprofil waehlen (scripts/s_trains.lua): Erkennung ueber den Modellpfad des ersten Wagens. Billig, darf oft aufgerufen werden.
inline void selectTrainProfile() {
    Engine& e = Engine::get();
    if (!e.ok()) return;
    const RailWorld* w = refs().rail;
    const std::string key = (w && !w->train.cars.empty()) ? w->train.cars.front().model : std::string();
    if (!e.begin("s_trains", "select")) return;
    lua_pushstring(e.L(), key.c_str());
    e.invoke(1, 0);
}

// Startpruefung (scripts/s_init.lua): laedt alle Module und Zugprofile, meldet Fehler sofort. true = alles in Ordnung
inline bool boot() {
    Engine& e = Engine::get();
    if (!e.begin("s_init", "boot")) return false;
    if (!e.invoke(0, 1)) return false;
    lua_State* L = e.L();
    bool ok = false;
    if (lua_istable(L, -1)) {
        ok = e.boolean(-1, "ok");
        std::cerr << e.str(-1, "summary") << std::endl;
    }
    e.pop(1);
    return ok;
}

// Alles neu laden (F6): Module verwerfen, API neu registrieren
inline void reload() {
    Engine& e = Engine::get();
    if (!e.ok()) return;
    e.unloadModules();
    registerApi();
    boot();
}

// --- Kartenpruefung (scripts/s_validate.lua) ----------------------------------------------------------------------------
struct ValidationIssue { int sev = 0; std::string text; double x = 0, y = 0, z = 0; bool hasPos = false; };

inline std::vector<ValidationIssue> validate(float minRadius, float maxGradePct) {
    std::vector<ValidationIssue> out;
    Engine& e = Engine::get();
    if (!e.begin("s_validate", "run")) return out;
    lua_State* L = e.L();
    lua_pushnumber(L, minRadius);
    lua_pushnumber(L, maxGradePct);
    if (!e.invoke(2, 1)) return out;
    if (lua_istable(L, -1)) {
        const int n = static_cast<int>(lua_objlen(L, -1));
        for (int i = 1; i <= n; ++i) {
            lua_rawgeti(L, -1, i);
            if (lua_istable(L, -1)) {
                ValidationIssue v;
                v.sev = static_cast<int>(e.num(-1, "sev"));
                v.text = e.str(-1, "text");
                lua_getfield(L, -1, "x");
                v.hasPos = lua_isnumber(L, -1);
                lua_pop(L, 1);
                if (v.hasPos) { v.x = e.num(-1, "x"); v.y = e.num(-1, "y"); v.z = e.num(-1, "z"); }
                out.push_back(std::move(v));
            }
            lua_pop(L, 1);
        }
    }
    e.pop(1);
    return out;
}

// --- Bedienung (scripts/s_controls.lua): reine Funktion Zustand + Aktion -> neuer Zustand ----------------------------------
struct ControlState { int notch = 0; float brake = 0.0f; int reverser = 1; double speed = 0.0; };

inline bool applyControl(const char* action, ControlState& s) {
    selectTrainProfile();   // Fahrstufen/Bremsstufen gehoeren zum Zugprofil
    Engine& e = Engine::get();
    if (!e.begin("s_controls", "apply")) return false;
    lua_State* L = e.L();
    lua_pushstring(L, action);
    lua_newtable(L);
    lua_pushinteger(L, s.notch); lua_setfield(L, -2, "notch");
    lua_pushnumber(L, s.brake); lua_setfield(L, -2, "brake");
    lua_pushinteger(L, s.reverser); lua_setfield(L, -2, "reverser");
    lua_pushnumber(L, s.speed); lua_setfield(L, -2, "speed");
    if (!e.invoke(2, 1)) return false;
    if (lua_istable(L, -1)) {
        s.notch = static_cast<int>(e.num(-1, "notch", s.notch));
        s.brake = static_cast<float>(e.num(-1, "brake", s.brake));
        s.reverser = static_cast<int>(e.num(-1, "reverser", s.reverser));
    }
    e.pop(1);
    return true;
}

}  // namespace script