#pragma once
// ============================================================================
// TSC Engine - Zug-Bibliothek (rail/train_library.h): Spielerzuege als JSON im Ordner <exe-Ordner>/train/
//
//   train/ICE.glb     3D-Modell (Wagenmodell: Ursprung = Wagenmitte, Front = +Z, Kuerzel COL_/BOGIE_/WHEEL_/... moeglich)
//   train/ICE.json    passende Daten: Gewicht, Antrieb, Bremse, Hoechstgeschwindigkeit, Wagenliste
//
// Beispiel ICE.json:
//   {
//     "version": 1,
//     "name": "ICE",
//     "description": "",
//     "tractiveForce_kN": 300,     Anfahrzugkraft (bestimmt die Anfahrbeschleunigung = Kraft / Gesamtmasse)
//     "power_kW": 4000,            Leistung (begrenzt die Zugkraft bei hoher Geschwindigkeit)
//     "brakeForce_kN": 250,
//     "maxSpeed_kmh": 160,
//     "adhesion": 0.3,             Haftreibung (trocken ~0.3, nass ~0.15)
//     "couplingGap_m": 0.5,
//     "cars": [ { "model": "train/ICE.glb", "length_m": 25, "bogieSpacing_m": 17.5, "mass_t": 60, "powered": true, "count": 4 } ]
//   }
//
// Fehlende Schluessel behalten die Standardwerte von TrainConfig/CarConfig, Werte werden auf sinnvolle Bereiche begrenzt.
// Beim Speichern werden nur die bekannten Felder geschrieben (eigene Zusatzschluessel in der Datei gehen dabei verloren).
// ============================================================================

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <vector>

#include "rail/train.h"

namespace trainlib {

inline const char* kFolder = "train";   // Ordnername neben der .exe

struct Entry {
    std::string stem;    // Dateiname ohne Endung (z.B. "ICE")
    std::string name;    // Anzeigename aus der Datei (sonst stem)
    std::string path;    // voller Pfad der .json
    bool        ok = true;
};

inline std::string folderPath(const std::string& baseDir) { return baseDir + kFolder; }

// Nur Zeichen, die in Dateinamen unproblematisch sind
inline std::string sanitizeName(const std::string& in) {
    std::string s;
    for (char c : in) {
        const unsigned char u = static_cast<unsigned char>(c);
        if (std::isalnum(u) || c == '_' || c == '-' || c == '.') s += c;
        else if (c == ' ') s += '_';
    }
    while (!s.empty() && s.front() == '.') s.erase(s.begin());   // keine versteckten/relativen Namen
    if (s.size() > 64) s.resize(64);
    return s;
}

// Alle *.json im Ordner (sortiert). Legt den Ordner an, falls er fehlt.
inline std::vector<Entry> scan(const std::string& baseDir) {
    namespace fs = std::filesystem;
    std::vector<Entry> out;
    std::error_code ec;
    const fs::path dir = folderPath(baseDir);
    fs::create_directories(dir, ec);
    for (fs::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec)) {
        std::error_code ec2;
        if (!it->is_regular_file(ec2)) continue;
        std::string ext = it->path().extension().string();
        std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        if (ext != ".json") continue;
        Entry e;
        e.stem = it->path().stem().string();
        e.name = e.stem;
        e.path = it->path().string();
        try {
            std::ifstream in(e.path);
            const nlohmann::json j = nlohmann::json::parse(in);
            if (j.is_object()) {
                auto n = j.find("name");
                if (n != j.end() && n->is_string() && !n->get<std::string>().empty()) e.name = n->get<std::string>();
            } else e.ok = false;
        } catch (...) { e.ok = false; }
        out.push_back(std::move(e));
    }
    std::sort(out.begin(), out.end(), [](const Entry& a, const Entry& b) { return a.stem < b.stem; });
    return out;
}

namespace detail {
template <class T>
inline void rd(const nlohmann::json& o, const char* key, T& v) {
    auto it = o.find(key);
    if (it == o.end()) return;
    try {
        if constexpr (std::is_same_v<T, bool>) { if (!it->is_boolean()) return; }
        else if constexpr (std::is_same_v<T, std::string>) { if (!it->is_string()) return; }
        else { if (!it->is_number()) return; }
        v = it->template get<T>();
    } catch (...) {}
}
}  // namespace detail

// Datei -> TrainConfig. Rueckgabe false = nicht lesbar (out bleibt dann unveraendert).
inline bool load(const std::string& path, TrainConfig& out, std::string* nameOut = nullptr, std::string* error = nullptr) {
    nlohmann::json j;
    try {
        std::ifstream in(path);
        if (!in) { if (error) *error = "Datei nicht lesbar"; return false; }
        j = nlohmann::json::parse(in);
        if (!j.is_object()) throw std::runtime_error("kein JSON-Objekt");
    } catch (const std::exception& e) {
        if (error) *error = e.what();
        return false;
    }

    TrainConfig tc;   // Standardwerte
    float v = 0.0f;
    v = tc.maxTractiveForce / 1000.0f; detail::rd(j, "tractiveForce_kN", v); tc.maxTractiveForce = std::clamp(v, 1.0f, 100000.0f) * 1000.0f;
    v = tc.maxPower / 1000.0f;         detail::rd(j, "power_kW", v);         tc.maxPower = std::clamp(v, 1.0f, 200000.0f) * 1000.0f;
    v = tc.maxBrakeForce / 1000.0f;    detail::rd(j, "brakeForce_kN", v);    tc.maxBrakeForce = std::clamp(v, 1.0f, 100000.0f) * 1000.0f;
    v = tc.maxSpeed * 3.6f;            detail::rd(j, "maxSpeed_kmh", v);     tc.maxSpeed = std::clamp(v, 1.0f, 600.0f) / 3.6f;
    detail::rd(j, "adhesion", tc.adhesion);       tc.adhesion = std::clamp(tc.adhesion, 0.05f, 1.0f);
    detail::rd(j, "couplingGap_m", tc.couplingGap); tc.couplingGap = std::clamp(tc.couplingGap, 0.0f, 5.0f);

    tc.cars.clear();
    auto cars = j.find("cars");
    if (cars != j.end() && cars->is_array()) {
        for (const nlohmann::json& cj : *cars) {
            if (!cj.is_object()) continue;
            CarConfig c;
            detail::rd(cj, "model", c.model);
            detail::rd(cj, "length_m", c.length);
            detail::rd(cj, "bogieSpacing_m", c.bogieSpacing);
            float t = c.mass / 1000.0f; detail::rd(cj, "mass_t", t); c.mass = std::clamp(t, 0.1f, 500.0f) * 1000.0f;
            detail::rd(cj, "powered", c.powered);
            c.length = std::clamp(c.length, 1.0f, 60.0f);
            c.bogieSpacing = std::clamp(c.bogieSpacing, 0.0f, c.length);
            int count = 1;
            detail::rd(cj, "count", count);
            count = std::clamp(count, 1, 40);
            for (int k = 0; k < count && tc.cars.size() < 200; ++k) tc.cars.push_back(c);
        }
    }
    if (tc.cars.empty()) { if (error) *error = "keine Wagen in der Datei"; return false; }

    out = tc;
    if (nameOut) {
        *nameOut = std::filesystem::path(path).stem().string();
        auto n = j.find("name");
        if (n != j.end() && n->is_string() && !n->get<std::string>().empty()) *nameOut = n->get<std::string>();
    }
    return true;
}

// TrainConfig -> JSON-Datei <baseDir>/train/<fileStem>.json (atomar). Gleiche Nachbarwagen werden mit "count" zusammengefasst.
inline bool save(const std::string& baseDir, const std::string& fileStem, const std::string& displayName,
                 const TrainConfig& tc, const std::string& description = std::string()) {
    namespace fs = std::filesystem;
    const std::string stem = sanitizeName(fileStem);
    if (stem.empty()) return false;

    nlohmann::json j = nlohmann::json::object();
    j["version"] = 1;
    j["name"] = displayName.empty() ? stem : displayName;
    j["description"] = description;
    j["tractiveForce_kN"] = tc.maxTractiveForce / 1000.0f;
    j["power_kW"] = tc.maxPower / 1000.0f;
    j["brakeForce_kN"] = tc.maxBrakeForce / 1000.0f;
    j["maxSpeed_kmh"] = tc.maxSpeed * 3.6f;
    j["adhesion"] = tc.adhesion;
    j["couplingGap_m"] = tc.couplingGap;

    nlohmann::json cars = nlohmann::json::array();
    for (size_t i = 0; i < tc.cars.size();) {
        const CarConfig& c = tc.cars[i];
        size_t n = 1;
        while (i + n < tc.cars.size()) {
            const CarConfig& d = tc.cars[i + n];
            if (d.model != c.model || d.length != c.length || d.bogieSpacing != c.bogieSpacing || d.mass != c.mass || d.powered != c.powered) break;
            ++n;
        }
        nlohmann::json cj = nlohmann::json::object();
        cj["model"] = c.model;
        cj["length_m"] = c.length;
        cj["bogieSpacing_m"] = c.bogieSpacing;
        cj["mass_t"] = c.mass / 1000.0f;
        cj["powered"] = c.powered;
        cj["count"] = static_cast<int>(n);
        cars.push_back(cj);
        i += n;
    }
    j["cars"] = cars;

    std::error_code ec;
    fs::create_directories(folderPath(baseDir), ec);
    const std::string path = folderPath(baseDir) + "/" + stem + ".json";
    const std::string tmp = path + ".tmp";
    {
        std::ofstream out(tmp, std::ios::trunc);
        if (!out) return false;
        out << j.dump(2) << "\n";
        if (!out) return false;
    }
    fs::rename(tmp, path, ec);
    if (ec) { std::cerr << "Zug-Datei: Umbenennen fehlgeschlagen (" << ec.message() << ")" << std::endl; return false; }
    return true;
}

// Neuer Zug aus einem Modell (ein Wagen mit Standardwerten). Modellpfad relativ zum exe-Ordner.
inline TrainConfig makeFromModel(const std::string& modelRel) {
    TrainConfig tc;
    tc.cars.clear();
    CarConfig c;
    c.model = modelRel;
    tc.cars.push_back(c);
    return tc;
}

}  // namespace trainlib
