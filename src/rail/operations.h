#pragma once
// ============================================================================
// Betrieb: Signale, Tempolimits, Bahnhoefe, Fahrplan (Auftrag) und Wertung.
//
//  Data     Daten der Map, gespeichert in <mapordner>/operations.json
//  (Regeln waehrend der Fahrt: Lua, scripts/s_rules.lua; C++-Huelle in rail/ops_runtime.h)
//
// Objekte liegen auf einem Gleis (Index, Strecke s) und gelten fuer EINE Fahrtrichtung (dir = +1 wachsendes s, -1 fallendes s).
// Die Runtime sucht sie auf dem Weg voraus (Train::pathAhead) und folgt dabei Weichen. Hinweis: Gleise werden ueber ihren Index
// angesprochen - werden Gleise geloescht/umsortiert, muessen die Betriebsobjekte neu gesetzt werden.
// ============================================================================
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

#include "rail/train.h"

namespace ops {

enum class SignalMode { Free = 0, Halt = 1, Cycle = 2 };   // Cycle: oeffnet/schliesst im Takt (fuer Szenarien ohne Stellwerk)

// px/pz = Weltposition beim Setzen: damit findet relinkAll() das Objekt wieder, wenn sich Gleis-Indizes aendern (Gleis geloescht/umsortiert)
struct SpeedLimit { int track = 0; double s = 0.0; int dir = 1; float kmh = 80.0f; double px = 0.0, pz = 0.0; bool stamped = false; };
struct Signal {
    std::string name = "Signal";
    int track = 0; double s = 0.0; int dir = 1;
    SignalMode mode = SignalMode::Halt;
    float cycle = 60.0f, openFraction = 0.5f, phase = 0.0f;   // nur bei Cycle (Sekunden)
    double px = 0.0, pz = 0.0; bool stamped = false;
};
struct Station { std::string name = "Bahnhof"; int track = 0; double s = 0.0; int dir = 1; double px = 0.0, pz = 0.0; bool stamped = false; };   // s = Haltepunkt der Zugspitze
struct MissionStop { int station = 0; float arrive = 0.0f; float dwell = 30.0f; };               // Soll-Ankunft in s seit Start, Aufenthalt in s

struct Data {
    std::string title = "Fahrt";
    float defaultLimitKmh = 100.0f;           // Streckenhoechstgeschwindigkeit, solange keine Tafel passiert wurde
    std::vector<SpeedLimit> limits;
    std::vector<Signal> signals;
    std::vector<Station> stations;
    std::vector<MissionStop> mission;
    bool hasMission() const { return !mission.empty() && !stations.empty(); }
};

inline bool signalIsHalt(const Signal& s, double clock) {
    if (s.mode == SignalMode::Free) return false;
    if (s.mode == SignalMode::Halt) return true;
    const double cyc = std::max(5.0, static_cast<double>(s.cycle));
    const double t = std::fmod(clock + static_cast<double>(s.phase), cyc);
    return t >= cyc * static_cast<double>(std::clamp(s.openFraction, 0.0f, 1.0f));   // erster Teil des Taktes frei, Rest Halt
}

// --- Datei ------------------------------------------------------------------------------------------------------------------
inline bool load(const std::string& mapDir, Data& out) {
    out = Data();
    std::ifstream f(std::filesystem::path(mapDir) / "operations.json");
    if (!f) return false;   // keine Datei = kein Betrieb (kein Fehler)
    try {
        const nlohmann::json j = nlohmann::json::parse(f);
        Data d;
        d.title = j.value("title", d.title);
        d.defaultLimitKmh = j.value("defaultLimitKmh", d.defaultLimitKmh);
        for (const auto& e : j.value("limits", nlohmann::json::array()))
            { SpeedLimit L; L.track = e.value("track", 0); L.s = e.value("s", 0.0); L.dir = e.value("dir", 1) >= 0 ? 1 : -1; L.kmh = e.value("kmh", 80.0f);
              L.px = e.value("px", 0.0); L.pz = e.value("pz", 0.0); L.stamped = e.value("stamped", false); d.limits.push_back(L); }
        for (const auto& e : j.value("signals", nlohmann::json::array())) {
            Signal s;
            s.name = e.value("name", s.name); s.track = e.value("track", 0); s.s = e.value("s", 0.0);
            s.dir = e.value("dir", 1) >= 0 ? 1 : -1;
            s.mode = static_cast<SignalMode>(std::clamp(e.value("mode", 1), 0, 2));
            s.cycle = e.value("cycle", s.cycle); s.openFraction = e.value("open", s.openFraction); s.phase = e.value("phase", 0.0f);
            s.px = e.value("px", 0.0); s.pz = e.value("pz", 0.0); s.stamped = e.value("stamped", false);
            d.signals.push_back(s);
        }
        for (const auto& e : j.value("stations", nlohmann::json::array()))
{ Station St; St.name = e.value("name", std::string("Bahnhof")); St.track = e.value("track", 0); St.s = e.value("s", 0.0); St.dir = e.value("dir", 1) >= 0 ? 1 : -1;
              St.px = e.value("px", 0.0); St.pz = e.value("pz", 0.0); St.stamped = e.value("stamped", false); d.stations.push_back(St); }
        for (const auto& e : j.value("mission", nlohmann::json::array()))
            d.mission.push_back({ e.value("station", 0), e.value("arrive", 0.0f), e.value("dwell", 30.0f) });
        out = std::move(d);
        return true;
    } catch (...) { return false; }
}

inline bool save(const std::string& mapDir, const Data& d) {
    nlohmann::json j;
    j["version"] = 1; j["title"] = d.title; j["defaultLimitKmh"] = d.defaultLimitKmh;
    auto& L = j["limits"]; L = nlohmann::json::array();
    for (const auto& e : d.limits) L.push_back({ { "track", e.track }, { "s", e.s }, { "dir", e.dir }, { "kmh", e.kmh }, { "px", e.px }, { "pz", e.pz }, { "stamped", e.stamped } });
    auto& S = j["signals"]; S = nlohmann::json::array();
    for (const auto& e : d.signals) S.push_back({ { "name", e.name }, { "track", e.track }, { "s", e.s }, { "dir", e.dir }, { "mode", static_cast<int>(e.mode) },
                                                   { "cycle", e.cycle }, { "open", e.openFraction }, { "phase", e.phase }, { "px", e.px }, { "pz", e.pz }, { "stamped", e.stamped } });
    auto& T = j["stations"]; T = nlohmann::json::array();
    for (const auto& e : d.stations) T.push_back({ { "name", e.name }, { "track", e.track }, { "s", e.s }, { "dir", e.dir }, { "px", e.px }, { "pz", e.pz }, { "stamped", e.stamped } });
    auto& M = j["mission"]; M = nlohmann::json::array();
    for (const auto& e : d.mission) M.push_back({ { "station", e.station }, { "arrive", e.arrive }, { "dwell", e.dwell } });
    const std::filesystem::path p = std::filesystem::path(mapDir) / "operations.json";
    std::filesystem::path tmp = p; tmp += ".tmp";
    {
        std::ofstream f(tmp, std::ios::trunc);
        if (!f) return false;
        f << j.dump(2);
        if (!f) return false;
    }
    std::error_code ec;
    std::filesystem::rename(tmp, p, ec);
    return !ec;
}

// --- Stabile Zuordnung zu Gleisen ---------------------------------------------------------------------------------------------
// Objekte merken sich ihre Weltposition. Aendert sich die Gleisliste (Gleis geloescht, umsortiert), findet relinkAll() das
// naechstgelegene Gleisstueck wieder und setzt Gleis-Index und s neu.
inline bool worldPos(const RailWorld& w, int track, double s, double& x, double& z) {
    if (track < 0 || track >= static_cast<int>(w.tracks.size()) || !w.tracks[track].valid()) return false;
    const Track& t = w.tracks[track];
    glm::dvec3 p, f;
    t.sample(std::clamp(s, 0.0, t.length()), p, f);
    x = p.x; z = p.z;
    return true;
}
template <class T> inline void stamp(const RailWorld& w, T& o) { o.stamped = worldPos(w, o.track, o.s, o.px, o.pz); }

template <class T> inline bool relink(const RailWorld& w, T& o, double tolerance = 2.0, double maxSearch = 25.0) {
    if (!o.stamped) { stamp(w, o); return false; }
    double x, z;
    if (worldPos(w, o.track, o.s, x, z) && std::hypot(x - o.px, z - o.pz) <= tolerance) return false;   // passt noch
    double best = 1e18; int bt = -1; double bs = 0.0;
    for (int ti = 0; ti < static_cast<int>(w.tracks.size()); ++ti) {   // grob alle 2 m, dann fein
        const Track& t = w.tracks[ti];
        if (!t.valid()) continue;
        const double len = t.length();
        for (double s = 0.0; s <= len + 0.001; s += 2.0) {
            glm::dvec3 p, f;
            t.sample(std::min(s, len), p, f);
            const double d = std::hypot(p.x - o.px, p.z - o.pz);
            if (d < best) { best = d; bt = ti; bs = std::min(s, len); }
        }
    }
    if (bt < 0 || best > maxSearch) return false;   // nichts in der Naehe: unveraendert lassen (die Pruefung meldet es)
    const Track& t = w.tracks[bt];
    for (double s = std::max(bs - 2.0, 0.0); s <= std::min(bs + 2.0, t.length()); s += 0.25) {
        glm::dvec3 p, f;
        t.sample(s, p, f);
        const double d = std::hypot(p.x - o.px, p.z - o.pz);
        if (d < best) { best = d; bs = s; }
    }
    o.track = bt; o.s = bs;
    stamp(w, o);
    return true;
}
// Alle Betriebsobjekte pruefen. Rueckgabe: Anzahl neu zugeordneter Objekte (dann ist die Map "geaendert")
inline int relinkAll(const RailWorld& w, Data& d) {
    int n = 0;
    for (auto& o : d.limits) n += relink(w, o) ? 1 : 0;
    for (auto& o : d.signals) n += relink(w, o) ? 1 : 0;
    for (auto& o : d.stations) n += relink(w, o) ? 1 : 0;
    return n;
}

}  // namespace ops