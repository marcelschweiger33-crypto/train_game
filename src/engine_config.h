#pragma once
// ============================================================================
// TSC Engine - Engine-Einstellungen in <exe-Ordner>/conf.json
//
// Enthaelt NUR Werte, die zur Engine bzw. zum Rechner gehoeren (Fenster, Grafik, Culling, Eingabe).
// Alles, was zur Map gehoert (Assets, Nebel, Startkamera, Ladeumkreis ...), steht in den Map-Dateien.
//
// Regeln:
//  - Fehlt die Datei oder ein Schluessel, gelten die Standardwerte im Code (die Engine startet immer).
//  - Kaputtes JSON: Meldung in der Konsole, Standardwerte, die Datei wird NICHT ueberschrieben.
//  - Unbekannte Schluessel bleiben beim Speichern erhalten.
//  - Werte werden beim Lesen begrenzt (z.B. renderScale 0.25 .. 2, MSAA 0/2/4/8).
//  - Speichern ist atomar (conf.json.tmp -> conf.json).
//
// Ablauf in main.cpp: load() -> Fenster -> presetFromConfig() + applyTo() -> beim Beenden capture() + save().
// ============================================================================

#include <SDL3/SDL.h>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <stdexcept>
#include <type_traits>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>

#include "renderer/renderer.h"

class EngineConfig {
public:
    // --- Fenster ---
    int  windowW = 1280;
    int  windowH = 720;
    bool fullscreen = false;

    // --- Eingabe / Kamera ---
    float mouseSensitivity = 0.0025f;   // Radiant pro Pixel
    float cameraSpeed      = 15.0f;     // m/s (freie Kamera)
    float fovDeg           = 60.0f;

    // --- Physik-Anzeige (Taste F3): Linienfarbe ---
    bool  physCustomColor  = true;
    float physColor[3]     = { 1.0f, 0.85f, 0.1f };

    // Gelesen aus conf.json (false = Standardwerte; Datei fehlte oder war kaputt)
    bool existed() const { return m_existed; }

    bool load(const std::string& path) {
        m_path = path;
        m_root = nlohmann::json::object();
        m_existed = false;
        m_broken = false;

        std::ifstream in(path);
        if (!in) return false;                      // keine Datei: Standardwerte, main legt sie an
        m_existed = true;
        try {
            m_root = nlohmann::json::parse(in);
            if (!m_root.is_object()) throw std::runtime_error("Wurzel ist kein Objekt");
        } catch (const std::exception& e) {
            std::cerr << "conf.json ist nicht lesbar (" << e.what() << ") - Standardwerte, Datei wird nicht ueberschrieben." << std::endl;
            m_root = nlohmann::json::object();
            m_broken = true;
            return false;
        }

        if (const nlohmann::json* w = section("window")) {
            rd(*w, "width", windowW);
            rd(*w, "height", windowH);
            rd(*w, "fullscreen", fullscreen);
        }
        if (const nlohmann::json* i = section("input")) {
            rd(*i, "mouseSensitivity", mouseSensitivity);
            rd(*i, "cameraSpeed", cameraSpeed);
            rd(*i, "fovDeg", fovDeg);
        }
        if (const nlohmann::json* d = section("debug")) {
            if (const nlohmann::json* p = subsection(*d, "physics")) {
                rd(*p, "customColor", physCustomColor);
                auto it = p->find("color");
                if (it != p->end() && it->is_array() && it->size() == 3) {
                    for (int k = 0; k < 3; ++k) if ((*it)[k].is_number()) physColor[k] = std::clamp((*it)[k].get<float>(), 0.0f, 1.0f);
                }
            }
        }
        windowW = std::clamp(windowW, 320, 16384);
        windowH = std::clamp(windowH, 240, 16384);
        mouseSensitivity = std::clamp(mouseSensitivity, 0.0001f, 0.05f);
        cameraSpeed = std::clamp(cameraSpeed, 0.1f, 5000.0f);
        fovDeg = std::clamp(fovDeg, 20.0f, 120.0f);
        return true;
    }

    // Qualitaetsstufe ("low" / "medium" / "high"); ohne Eintrag bleibt preset unveraendert
    void presetFromConfig(QualityPreset& preset) const {
        const nlohmann::json* g = section("graphics");
        if (!g) return;
        auto it = g->find("preset");
        if (it == g->end() || !it->is_string()) return;
        std::string s = it->get<std::string>();
        std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        if (s == "low" || s == "niedrig")        preset = QualityPreset::Low;
        else if (s == "medium" || s == "mittel") preset = QualityPreset::Medium;
        else if (s == "high" || s == "hoch")     preset = QualityPreset::High;
        else std::cerr << "conf.json: unbekannte Qualitaetsstufe \"" << s << "\" (low/medium/high)" << std::endl;
    }

    // Einzelwerte ueber die Qualitaetsstufe legen (nur was in der Datei steht)
    void applyTo(RenderSettings& rs) const {
        if (const nlohmann::json* g = section("graphics")) {
            rd(*g, "renderScale", rs.renderScale);
            rd(*g, "anisotropy", rs.anisotropy);
            rd(*g, "maxTextureSize", rs.maxTextureSize);
            rd(*g, "msaa", rs.msaaSamples);
            rd(*g, "vsync", rs.vsync);
            rd(*g, "maxFps", rs.maxFps);
            rd(*g, "drawSky", rs.drawSky);
            rd(*g, "renderOnChange", rs.renderOnChange);
            rd(*g, "renderOnChangeRefresh", rs.renderOnChangeRefresh);
            if (const nlohmann::json* f = subsection(*g, "foliage")) {
                rd(*f, "thinStart", rs.foliageThinStart);
                rd(*f, "thinEnd", rs.foliageThinEnd);
                rd(*f, "thinKeep", rs.foliageThinKeep);
                rd(*f, "sort", rs.sortFoliage);
            }
            if (const nlohmann::json* d = subsection(*g, "dynamicResolution")) {
                rd(*d, "enabled", rs.dynamicResolution);
                rd(*d, "targetMs", rs.dynamicTargetMs);
                rd(*d, "minScale", rs.dynamicMinScale);
            }
        }
        if (const nlohmann::json* c = section("culling")) {
            rd(*c, "frustum", rs.frustumCulling);
            rd(*c, "occlusion", rs.occlusionCulling);
            rd(*c, "cullBeyondFog", rs.cullBeyondFog);
            rd(*c, "drawDistance", rs.drawDistance);
            rd(*c, "minObjectPixels", rs.minObjectPixels);
            rd(*c, "lodDistance", rs.lodDistance);
        }
        if (const nlohmann::json* d = section("debug")) rd(*d, "profiling", rs.profiling);
        clampSettings(rs);
    }

    // Aktuelle Werte in die Datenstruktur uebernehmen (vor save())
    void capture(const RenderSettings& rs, QualityPreset preset, SDL_Window* window, float camSpeed, float fov) {
        if (window) {
            const bool fs = (SDL_GetWindowFlags(window) & SDL_WINDOW_FULLSCREEN) != 0;
            fullscreen = fs;
            if (!fs) {                              // Fenstergroesse nur im Fenstermodus merken
                int w = 0, h = 0;
                SDL_GetWindowSize(window, &w, &h);
                if (w >= 320 && h >= 240) { windowW = w; windowH = h; }
            }
        }
        cameraSpeed = camSpeed;
        fovDeg = fov;

        m_root["version"] = 1;
        nlohmann::json& w = obj(m_root, "window");
        w["width"] = windowW;
        w["height"] = windowH;
        w["fullscreen"] = fullscreen;

        nlohmann::json& g = obj(m_root, "graphics");
        g["preset"] = preset == QualityPreset::High ? "high" : preset == QualityPreset::Medium ? "medium" : "low";   // Ausgangsbasis; die Einzelwerte darunter gewinnen
        g["renderScale"] = rs.renderScale;
        g["anisotropy"] = rs.anisotropy;
        g["maxTextureSize"] = rs.maxTextureSize;
        g["msaa"] = rs.msaaSamples;
        g["vsync"] = rs.vsync;
        g["maxFps"] = rs.maxFps;
        g["drawSky"] = rs.drawSky;
        g["renderOnChange"] = rs.renderOnChange;
        g["renderOnChangeRefresh"] = rs.renderOnChangeRefresh;
        nlohmann::json& fo = obj(g, "foliage");
        fo["thinStart"] = rs.foliageThinStart;
        fo["thinEnd"] = rs.foliageThinEnd;
        fo["thinKeep"] = rs.foliageThinKeep;
        fo["sort"] = rs.sortFoliage;
        nlohmann::json& d = obj(g, "dynamicResolution");
        d["enabled"] = rs.dynamicResolution;
        d["targetMs"] = rs.dynamicTargetMs;
        d["minScale"] = rs.dynamicMinScale;

        nlohmann::json& c = obj(m_root, "culling");
        c["frustum"] = rs.frustumCulling;
        c["occlusion"] = rs.occlusionCulling;
        c["cullBeyondFog"] = rs.cullBeyondFog;
        c["drawDistance"] = rs.drawDistance;
        c["minObjectPixels"] = rs.minObjectPixels;
        c["lodDistance"] = rs.lodDistance;

        nlohmann::json& i = obj(m_root, "input");
        i["mouseSensitivity"] = mouseSensitivity;
        i["cameraSpeed"] = cameraSpeed;
        i["fovDeg"] = fovDeg;

        nlohmann::json& dbg = obj(m_root, "debug");
        dbg["profiling"] = rs.profiling;
        nlohmann::json& phys = obj(dbg, "physics");
        phys["customColor"] = physCustomColor;
        phys["color"] = nlohmann::json::array({ physColor[0], physColor[1], physColor[2] });
    }

    // Atomar schreiben. false = nicht geschrieben (kaputte Datei oder Fehler).
    bool save() const {
        if (m_path.empty() || m_broken) return false;
        const std::string tmp = m_path + ".tmp";
        {
            std::ofstream out(tmp, std::ios::trunc);
            if (!out) { std::cerr << "conf.json konnte nicht geschrieben werden: " << tmp << std::endl; return false; }
            out << m_root.dump(2) << "\n";
            if (!out) return false;
        }
        std::error_code ec;
        std::filesystem::rename(tmp, m_path, ec);   // ersetzt eine vorhandene Datei
        if (ec) { std::cerr << "conf.json: Umbenennen fehlgeschlagen (" << ec.message() << ")" << std::endl; return false; }
        return true;
    }

private:
    std::string    m_path;
    nlohmann::json m_root = nlohmann::json::object();
    bool m_existed = false;
    bool m_broken  = false;

    const nlohmann::json* section(const char* name) const { return subsection(m_root, name); }
    static const nlohmann::json* subsection(const nlohmann::json& parent, const char* name) {
        auto it = parent.find(name);
        return (it != parent.end() && it->is_object()) ? &*it : nullptr;
    }
    // Unterobjekt holen bzw. anlegen (ein Eintrag mit falschem Typ wird ersetzt)
    static nlohmann::json& obj(nlohmann::json& parent, const char* name) {
        nlohmann::json& o = parent[name];
        if (!o.is_object()) o = nlohmann::json::object();
        return o;
    }
    // Wert lesen; falscher Typ -> Meldung und Standardwert behalten (int und float werden ineinander umgewandelt)
    template <class T>
    static void rd(const nlohmann::json& o, const char* key, T& v) {
        auto it = o.find(key);
        if (it == o.end()) return;
        try {
            if constexpr (std::is_same_v<T, bool>) {
                if (!it->is_boolean()) throw std::runtime_error("kein true/false");
            } else {
                if (!it->is_number()) throw std::runtime_error("keine Zahl");
            }
            v = it->template get<T>();
        } catch (const std::exception&) {
            std::cerr << "conf.json: Wert \"" << key << "\" hat den falschen Typ - Standardwert bleibt." << std::endl;
        }
    }
    static void clampSettings(RenderSettings& rs) {
        rs.renderScale = std::clamp(rs.renderScale, 0.25f, 2.0f);
        rs.anisotropy = std::clamp(rs.anisotropy, 1.0f, 16.0f);
        rs.maxTextureSize = std::clamp(rs.maxTextureSize, 0, 16384);
        rs.msaaSamples = rs.msaaSamples >= 8 ? 8 : rs.msaaSamples >= 4 ? 4 : rs.msaaSamples >= 2 ? 2 : 0;
        rs.maxFps = std::clamp(rs.maxFps, 0, 1000);
        rs.drawDistance = std::max(rs.drawDistance, 0.0f);
        rs.minObjectPixels = std::max(rs.minObjectPixels, 0.0f);
        rs.lodDistance = std::max(rs.lodDistance, 0.0f);
        rs.foliageThinStart = std::max(rs.foliageThinStart, 0.0f);
        rs.foliageThinEnd = std::max(rs.foliageThinEnd, rs.foliageThinStart + 1.0f);
        rs.foliageThinKeep = std::clamp(rs.foliageThinKeep, 0.05f, 1.0f);
        rs.renderOnChangeRefresh = std::max(rs.renderOnChangeRefresh, 0.0f);
        rs.dynamicTargetMs = std::clamp(rs.dynamicTargetMs, 4.0f, 100.0f);
        rs.dynamicMinScale = std::clamp(rs.dynamicMinScale, 0.25f, 1.0f);
    }
};