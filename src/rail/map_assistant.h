#pragma once
// ============================================================================
// Map-Assistent: Checkliste (Gelaende -> Gleise -> Planum -> Szenerie -> Betrieb -> Pruefung), Fehlerliste mit Sprung zur Stelle,
// Tunnel-Werkzeug, Wasser, Fern-Gelaende und Bewuchs-Regeln.
// ============================================================================
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <string>
#include <vector>

#include <imgui.h>
#include <glm/glm.hpp>

#include "rail/operations.h"
#include "script/lua_api.h"
#include "terrain/terrain.h"
#include "terrain/vegetation.h"

namespace assist {

struct Issue { int sev = 0; std::string text; glm::dvec3 pos = glm::dvec3(0.0); bool hasPos = false; };   // sev: 0 Info, 1 Warnung, 2 Fehler

struct Limits { float minRadius = 150.0f; float maxGradePct = 4.0f; };   // Pruefgrenzen (Hauptbahn-Richtwerte; je nach Linie anpassen)

struct State {
    std::vector<Issue> issues;
    bool checked = false;
    Limits limits;
    int tunnelTrack = -1; double tunnelStartS = 0.0; bool tunnelStartSet = false;
    float tunnelRadius = 6.0f;
    std::string status;
};

// Aufeinanderfolgende Probepunkte mit demselben Problem werden zu EINEM Eintrag (mit dem schlimmsten Wert) zusammengefasst
struct Run {
    bool on = false; double worst = 0.0; glm::dvec3 pos = glm::dvec3(0.0); double s0 = 0.0;
    void feed(bool bad, double value, bool higherIsWorse, const glm::dvec3& p, double s) {
        if (!bad) return;
        if (!on) { on = true; worst = value; pos = p; s0 = s; return; }
        if (higherIsWorse ? value > worst : value < worst) { worst = value; pos = p; }
    }
};

// Die Pruefregeln liegen in scripts/s_validate.lua (Lua) und lesen die Welt ueber script::refs(). Hier nur die Uebersetzung der Ergebnisse.
inline std::vector<Issue> validate(const Limits& lim) {
    std::vector<Issue> out;
    for (const script::ValidationIssue& v : script::validate(lim.minRadius, lim.maxGradePct)) {
        Issue i;
        i.sev = v.sev; i.text = v.text;
        if (v.hasPos) { i.pos = glm::dvec3(v.x, v.y, v.z); i.hasPos = true; }
        out.push_back(std::move(i));
    }
    return out;
}

struct Context {
    bool& open; State& st; Terrain& terrain; RailWorld& rail; const Train& train; ops::Data& opsData; bool& opsDirty;
    veg::ScatterLayer& scatter; const std::string& mapDir; const std::string& baseDir; glm::dvec3& camPos;
};

inline void draw(Context& c) {
    if (!c.open) return;
    State& st = c.st;
    ImGui::SetNextWindowSize(ImVec2(470, 640), ImGuiCond_FirstUseEver);
    if (!ImGui::Begin("Map-Assistent", &c.open)) { ImGui::End(); return; }
    int validTracks = 0;
    for (const Track& t : c.rail.tracks) validTracks += t.valid() ? 1 : 0;
    int errors = 0;
    for (const Issue& i : st.issues) errors += i.sev == 2 ? 1 : 0;

    // --- Checkliste ---
    struct Item { bool done; const char* title; const char* hint; };
    const Item items[] = {
        { c.terrain.chunkCount() > 0 || c.terrain.farChunkCount() > 0, "1  Gelaende", "Editor > Gelaende: Hoehenkarte importieren oder Gelaende anlegen" },
        { validTracks > 0,                                              "2  Gleise",   "Editor > Gleis: Strecke mit dem Kurvenplaner bauen" },
        { c.terrain.hasFitLayer(),                                      "3  Planum",   "Editor > Gelaende: an Gleise anpassen (aendert man ein Gleis, wird neu berechnet)" },
        { !c.scatter.rules().species.empty(),                           "4  Szenerie", "unten: Bewuchs-Regeln mit mindestens einer Art" },
        { !c.opsData.signals.empty() || c.opsData.hasMission(),         "5  Betrieb",  "F8: Signale, Tempolimits, Bahnhoefe, Fahrplan" },
        { st.checked && errors == 0,                                    "6  Pruefung", "Pruefen druecken, Fehler beheben" },
    };
    for (const Item& it : items) {
        ImGui::TextColored(it.done ? ImVec4(0.4f, 1, 0.5f, 1) : ImVec4(0.7f, 0.7f, 0.7f, 1), "%s %s", it.done ? "[x]" : "[ ]", it.title);
        if (!it.done) { ImGui::SameLine(); ImGui::TextDisabled("- %s", it.hint); }
    }
    ImGui::Separator();

    // --- Pruefen ---
    if (ImGui::Button("Pruefen")) {
        if (ops::relinkAll(c.rail, c.opsData) > 0) c.opsDirty = true;
        st.issues = validate(st.limits);
        st.checked = true;
    }
    ImGui::SameLine(); ImGui::SetNextItemWidth(90); ImGui::DragFloat("Min. Radius", &st.limits.minRadius, 5.0f, 20.0f, 2000.0f, "%.0f m");
    ImGui::SameLine(); ImGui::SetNextItemWidth(90); ImGui::DragFloat("Max. Steigung", &st.limits.maxGradePct, 0.1f, 0.5f, 15.0f, "%.1f %%");
    if (st.checked) {
        if (st.issues.empty()) ImGui::TextColored(ImVec4(0.4f, 1, 0.5f, 1), "Keine Probleme gefunden.");
        ImGui::BeginChild("##issues", ImVec2(0, 150), true);
        for (size_t i = 0; i < st.issues.size(); ++i) {
            const Issue& is = st.issues[i];
            const ImVec4 col = is.sev == 2 ? ImVec4(1, 0.4f, 0.35f, 1) : is.sev == 1 ? ImVec4(1, 0.85f, 0.3f, 1) : ImVec4(0.75f, 0.75f, 0.75f, 1);
            ImGui::PushID(static_cast<int>(i));
            ImGui::TextColored(col, "%s", is.sev == 2 ? "FEHLER" : is.sev == 1 ? "Warnung" : "Info");
            ImGui::SameLine(); ImGui::TextWrapped("%s", is.text.c_str());
            if (is.hasPos) { ImGui::SameLine(); if (ImGui::SmallButton("Hin")) c.camPos = is.pos + glm::dvec3(0.0, 40.0, 0.0); }
            ImGui::PopID();
        }
        ImGui::EndChild();
    }

    // --- Gelaende: Fernsicht, Wasser ---
    if (ImGui::CollapsingHeader("Gelaende: Fernsicht und Wasser")) {
        float far = c.terrain.farRadius();
        if (ImGui::SliderFloat("Fernsicht (m, 0 = aus)", &far, 0.0f, 10000.0f, "%.0f")) c.terrain.setFarRadius(far);
        ImGui::TextDisabled("Sichtweite (Far-Plane) und Nebelende des Renderers muessen mindestens so weit reichen.");
        bool wo = c.terrain.waterOn(); float wl = c.terrain.waterLevel();
        const bool a = ImGui::Checkbox("Wasser", &wo);
        ImGui::SameLine(); ImGui::SetNextItemWidth(120);
        const bool b2 = ImGui::DragFloat("Wasserhoehe (m)", &wl, 0.1f, -500.0f, 5000.0f, "%.1f");
        if (a || b2) c.terrain.setWater(wo, wl);
    }

    // --- Tunnel ---
    if (ImGui::CollapsingHeader("Tunnel")) {
        ImGui::TextDisabled("Zug an den Tunnelanfang setzen, dann an das Ende; das Gelaende darueber wird ausgeschnitten.");
        ImGui::SliderFloat("Radius (halbe Breite)", &st.tunnelRadius, 2.0f, 25.0f, "%.1f m");
        ImGui::BeginDisabled(!c.train.valid());
        if (ImGui::Button("Tunnelanfang hier")) { st.tunnelTrack = c.train.trackIndex(); st.tunnelStartS = c.train.position(); st.tunnelStartSet = true; st.status = "Anfang gesetzt."; }
        ImGui::SameLine();
        if (ImGui::Button("Tunnelende hier") && st.tunnelStartSet) {
            if (c.train.trackIndex() != st.tunnelTrack) st.status = "Anfang und Ende muessen auf demselben Gleis liegen.";
            else {
                const Track& t = c.rail.tracks[st.tunnelTrack];
                double s0 = std::min(st.tunnelStartS, c.train.position()), s1 = std::max(st.tunnelStartS, c.train.position());
                if (s1 - s0 < 10.0) st.status = "Tunnel ist zu kurz (mindestens 10 m).";
                else {
                    Terrain::Tunnel tn; tn.radius = st.tunnelRadius;
                    for (double s = s0; s < s1 + 0.001; s += 5.0) { glm::dvec3 p, f; t.sample(std::min(s, s1), p, f); tn.path.push_back(p); }
                    auto list = c.terrain.tunnels(); list.push_back(std::move(tn)); c.terrain.setTunnels(std::move(list));
                    st.tunnelStartSet = false; st.status = "Tunnel angelegt (" + std::to_string(static_cast<int>(s1 - s0)) + " m). Speichern mit der Map.";
                }
            }
        }
        ImGui::EndDisabled();
        if (!st.status.empty()) ImGui::TextDisabled("%s", st.status.c_str());
        int del = -1;
        const auto& tl = c.terrain.tunnels();
        for (size_t i = 0; i < tl.size(); ++i) {
            ImGui::PushID(static_cast<int>(i + 500));
            ImGui::Text("Tunnel %zu: %d Punkte, Radius %.1f m", i + 1, static_cast<int>(tl[i].path.size()), tl[i].radius);
            ImGui::SameLine(); if (ImGui::SmallButton("Hin") && !tl[i].path.empty()) c.camPos = tl[i].path.front() + glm::dvec3(0, 40, 0);
            ImGui::SameLine(); if (ImGui::SmallButton("x")) del = static_cast<int>(i);
            ImGui::PopID();
        }
        if (del >= 0) { auto list = c.terrain.tunnels(); list.erase(list.begin() + del); c.terrain.setTunnels(std::move(list)); }
    }

    // --- Bewuchs ---
    if (ImGui::CollapsingHeader("Bewuchs (Regeln)")) {
        veg::Rules& r = c.scatter.rules();
        bool ch = false;
        int seed = static_cast<int>(r.seed);
        ImGui::SetNextItemWidth(100); if (ImGui::InputInt("Seed", &seed)) { r.seed = static_cast<uint32_t>(std::max(seed, 0)); ch = true; }
        ImGui::SameLine(); ImGui::SetNextItemWidth(100); ch |= ImGui::DragFloat("Abstand Gleis (m)", &r.trackClearance, 0.5f, 0.0f, 15.0f, "%.1f");
        ImGui::SetNextItemWidth(120); ch |= ImGui::DragFloat("Radius um Kamera (m)", &r.radius, 10.0f, 50.0f, 2000.0f, "%.0f");
        if (ImGui::Button("Art hinzufuegen")) { veg::Species s; s.model = "assets/"; r.species.push_back(s); ch = true; }
        int del = -1;
        for (size_t i = 0; i < r.species.size(); ++i) {
            veg::Species& s = r.species[i];
            ImGui::PushID(static_cast<int>(i + 900));
            char mb[200]; std::snprintf(mb, sizeof(mb), "%s", s.model.c_str());
            ImGui::SetNextItemWidth(260); if (ImGui::InputText("Modell", mb, sizeof(mb))) { s.model = mb; ch = true; }
            ImGui::SameLine(); if (ImGui::SmallButton("x")) del = static_cast<int>(i);
            ImGui::SetNextItemWidth(90); ch |= ImGui::DragFloat("je km2", &s.perKm2, 50.0f, 0.0f, 100000.0f, "%.0f");
            ImGui::SameLine(); ImGui::SetNextItemWidth(70); ch |= ImGui::DragFloat("max Neig.", &s.maxSlopeDeg, 0.5f, 0.0f, 80.0f, "%.0f");
            ImGui::SameLine(); ImGui::SetNextItemWidth(70); ch |= ImGui::DragFloat("max Hoehe", &s.maxHeight, 10.0f, -1000.0f, 9000.0f, "%.0f");
            ImGui::SetNextItemWidth(70); ch |= ImGui::DragFloat("Groesse von", &s.scaleMin, 0.01f, 0.1f, 5.0f, "%.2f");
            ImGui::SameLine(); ImGui::SetNextItemWidth(70); ch |= ImGui::DragFloat("bis", &s.scaleMax, 0.01f, 0.1f, 5.0f, "%.2f");
            ImGui::Separator();
            ImGui::PopID();
        }
        if (del >= 0) { r.species.erase(r.species.begin() + del); ch = true; }
        if (ch) c.scatter.invalidate();
        ImGui::Text("%zu Objekte erzeugt", c.scatter.count());
        if (ImGui::Button("Regeln speichern")) { if (veg::save(c.mapDir, r)) st.status = "vegetation.json gespeichert."; else st.status = "Speichern fehlgeschlagen."; }
    }
    ImGui::End();
}

}  // namespace assist