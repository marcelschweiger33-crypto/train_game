#pragma once
// ============================================================================
// Oberflaeche fuer den Betrieb (ImGui): Anzeige waehrend der Fahrt, 3D-Markierungen, Ergebnis, Editor-Fenster, Hauptmenue.
// ============================================================================
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include <imgui.h>
#include <glm/glm.hpp>
#include <nlohmann/json.hpp>

#include "rail/operations.h"
#include "rail/ops_runtime.h"

namespace opsui {

inline std::string fmtTime(double sec) {
    const int s = static_cast<int>(std::max(sec, 0.0));
    char b[32];
    std::snprintf(b, sizeof(b), "%d:%02d", s / 60, s % 60);
    return b;
}
inline std::string fmtDist(double m) {
    char b[32];
    if (m >= 1000.0) std::snprintf(b, sizeof(b), "%.1f km", m / 1000.0); else std::snprintf(b, sizeof(b), "%d m", static_cast<int>(m));
    return b;
}

// --- Projektion (wie der Mausstrahl in main.cpp) ---------------------------------------------------------------
struct View { glm::dvec3 cam; glm::vec3 f, r; float tanHalf = 1.0f; ImVec2 ds; };

inline bool project(const View& v, const glm::dvec3& p, ImVec2& out, float& depth) {
    const glm::dvec3 d = p - v.cam;
    const glm::dvec3 f(v.f), r(v.r);
    const glm::dvec3 u = glm::cross(r, f);
    depth = static_cast<float>(glm::dot(d, f));
    if (depth < 0.5f) return false;
    const float aspect = v.ds.x / std::max(v.ds.y, 1.0f);
    const float x = static_cast<float>(glm::dot(d, r)) / (depth * v.tanHalf * aspect);
    const float y = static_cast<float>(glm::dot(d, u)) / (depth * v.tanHalf);
    out = ImVec2((x * 0.5f + 0.5f) * v.ds.x, (0.5f - y * 0.5f) * v.ds.y);
    return out.x > -50.0f && out.x < v.ds.x + 50.0f && out.y > -50.0f && out.y < v.ds.y + 50.0f;
}

inline bool trackPoint(const RailWorld& w, int track, double s, glm::dvec3& p, glm::dvec3& f) {
    if (track < 0 || track >= static_cast<int>(w.tracks.size()) || !w.tracks[track].valid()) return false;
    const Track& t = w.tracks[track];
    w.tracks[track].sample(std::clamp(s, 0.0, t.length()), p, f);
    return true;
}

// Signale, Tempotafeln und Bahnhoefe als Markierungen in der Welt
// labelsOnly: nur Beschriftungen (die 3D-Modelle kommen aus signal_models.h)
inline void drawMarkers(const View& v, const ops::Data& d, const RailWorld& w, double clock, double maxDist = 800.0, bool labelsOnly = false) {
    ImDrawList* dl = ImGui::GetBackgroundDrawList();
    const float u = std::max(v.ds.y / 1080.0f, 0.6f);
    auto near = [&](const glm::dvec3& p) { return glm::length(p - v.cam) <= maxDist; };
    char buf[64];
    for (const ops::SpeedLimit& L : d.limits) {
        glm::dvec3 p, f;
        if (!trackPoint(w, L.track, L.s, p, f) || !near(p)) continue;
        ImVec2 a, b; float z;
        if (!project(v, p + glm::dvec3(0, 4.0, 0), a, z) || !project(v, p, b, z)) continue;
        const float r = std::clamp(300.0f / z, 7.0f, 26.0f) * u;
        if (!labelsOnly) {
        dl->AddLine(a, b, IM_COL32(200, 200, 200, 200), 2.0f);
        dl->AddCircleFilled(a, r, IM_COL32(255, 255, 255, 235));
        dl->AddCircle(a, r, IM_COL32(210, 30, 30, 255), 0, std::max(2.0f, r * 0.22f));
        }
        std::snprintf(buf, sizeof(buf), "%d", static_cast<int>(L.kmh));
        const ImVec2 ts = ImGui::CalcTextSize(buf);
        dl->AddText(ImVec2(a.x - ts.x * 0.5f, a.y - ts.y * 0.5f), IM_COL32(20, 20, 20, 255), buf);
    }
    for (const ops::Signal& S : d.signals) {
        glm::dvec3 p, f;
        if (!trackPoint(w, S.track, S.s, p, f) || !near(p)) continue;
        ImVec2 a, b; float z;
        if (!project(v, p + glm::dvec3(0, 5.0, 0), a, z) || !project(v, p, b, z)) continue;
        const float r = std::clamp(260.0f / z, 6.0f, 22.0f) * u;
        const bool halt = ops::signalIsHalt(S, clock);
        if (!labelsOnly) {
        dl->AddLine(a, b, IM_COL32(60, 60, 60, 230), 3.0f);
        dl->AddRectFilled(ImVec2(a.x - r, a.y - r * 1.2f), ImVec2(a.x + r, a.y + r * 1.2f), IM_COL32(25, 25, 25, 230), r * 0.3f);
        dl->AddCircleFilled(a, r * 0.75f, halt ? IM_COL32(235, 40, 40, 255) : IM_COL32(50, 220, 90, 255));
        }
        std::snprintf(buf, sizeof(buf), "%s", S.name.c_str());
        dl->AddText(ImVec2(a.x + r * 1.3f, a.y - r), IM_COL32(255, 255, 255, 220), buf);
    }
    for (const ops::Station& St : d.stations) {
        glm::dvec3 p, f;
        if (!trackPoint(w, St.track, St.s, p, f) || !near(p)) continue;
        ImVec2 a, b; float z;
        if (!project(v, p + glm::dvec3(0, 6.0, 0), a, z) || !project(v, p, b, z)) continue;
        const float r = std::clamp(300.0f / z, 7.0f, 24.0f) * u;
        if (!labelsOnly) {
        dl->AddLine(a, b, IM_COL32(120, 190, 255, 220), 3.0f);
        dl->AddTriangleFilled(ImVec2(a.x, a.y - r), ImVec2(a.x + r * 1.6f, a.y - r * 0.5f), ImVec2(a.x, a.y), IM_COL32(40, 130, 230, 255));
        }
        std::snprintf(buf, sizeof(buf), "%s  (%s)", St.name.c_str(), fmtDist(glm::length(p - v.cam)).c_str());
        dl->AddText(ImVec2(a.x + 4.0f, a.y + 2.0f), IM_COL32(190, 225, 255, 255), buf);
    }
}

// --- Anzeige waehrend der Fahrt -----------------------------------------------------------------------------------
inline void drawHud(const ops::Runtime& rt, const ops::Data& d, ImVec2 ds) {
    if (!rt.active()) return;
    const ops::Runtime::Hud& h = rt.hud();
    ImGui::SetNextWindowPos(ImVec2(ds.x * 0.5f, 10.0f), ImGuiCond_Always, ImVec2(0.5f, 0.0f));
    ImGui::SetNextWindowBgAlpha(0.55f);
    const ImGuiWindowFlags fl = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing;
    if (ImGui::Begin("##opshud", nullptr, fl)) {
        ImGui::TextColored(h.overspeed ? ImVec4(1, 0.35f, 0.3f, 1) : ImVec4(1, 1, 1, 1), "Limit %d km/h", static_cast<int>(h.limitKmh));
        ImGui::SameLine(0.0f, 24.0f);
        ImGui::Text("Zeit %s", fmtTime(rt.clock()).c_str());
        if (h.hasNextLimit) ImGui::TextDisabled("Danach %d km/h in %s", static_cast<int>(h.nextLimitKmh), fmtDist(h.nextLimitDist).c_str());
        if (h.hasSignal && h.signalDist < 2500.0)
            ImGui::TextColored(h.signalHalt ? ImVec4(1, 0.4f, 0.35f, 1) : ImVec4(0.4f, 1, 0.5f, 1), "%s: %s in %s", h.signalName.c_str(), h.signalHalt ? "HALT" : "frei", fmtDist(h.signalDist).c_str());
        if (d.hasMission() && h.hasStop) {
            if (h.dwelling) ImGui::TextColored(ImVec4(0.5f, 0.8f, 1, 1), "%s - Fahrgastwechsel, Abfahrt in %d s", h.stopName.c_str(), static_cast<int>(h.dwellLeft) + 1);
            else if (h.stopDist >= 0.0) ImGui::TextColored(ImVec4(0.5f, 0.8f, 1, 1), "Halt %s in %s  (Soll %s)", h.stopName.c_str(), fmtDist(h.stopDist).c_str(), fmtTime(h.stopPlanned).c_str());
            else ImGui::TextColored(ImVec4(1, 0.8f, 0.3f, 1), "Halt %s: %d m zu weit", h.stopName.c_str(), static_cast<int>(-h.stopDist));
        }
        if (h.brakeAdvice) ImGui::TextColored(ImVec4(1, 0.8f, 0.2f, 1), "BREMSEN!");
        if (rt.emergency()) ImGui::TextColored(ImVec4(1, 0.2f, 0.2f, 1), "ZWANGSBREMSUNG");
    }
    ImGui::End();

    const auto& msgs = rt.messages();
    if (!msgs.empty()) {
        ImGui::SetNextWindowPos(ImVec2(ds.x * 0.5f, ds.y - 120.0f), ImGuiCond_Always, ImVec2(0.5f, 1.0f));
        ImGui::SetNextWindowBgAlpha(0.5f);
        if (ImGui::Begin("##opsmsg", nullptr, fl)) {
            for (const auto& m : msgs) {
                const ImVec4 c = m.level == 2 ? ImVec4(1, 0.35f, 0.3f, 1) : m.level == 1 ? ImVec4(1, 0.8f, 0.3f, 1) : ImVec4(1, 1, 1, 1);
                ImGui::TextColored(c, "%s", m.text.c_str());
            }
        }
        ImGui::End();
    }
}

// Ergebnis am Ende der Fahrt. Rueckgabe: 0 = offen, 1 = nochmal, 2 = Hauptmenue
inline int drawResult(const ops::Runtime& rt, ImVec2 ds) {
    if (!rt.finished()) return 0;
    int action = 0;
    ImGui::SetNextWindowPos(ImVec2(ds.x * 0.5f, ds.y * 0.5f), ImGuiCond_Always, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowBgAlpha(0.95f);
    if (ImGui::Begin("Fahrt beendet", nullptr, ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoSavedSettings)) {
        const float sc = rt.score();
        ImGui::Text("Wertung: %d Punkte   Note %s", static_cast<int>(sc), ops::Runtime::rating(sc));
        ImGui::Text("Abzuege (Verstoesse): %d", static_cast<int>(rt.penalties()));
        ImGui::Separator();
        for (const ops::StopResult& r : rt.results()) {
            if (r.missed) { ImGui::TextColored(ImVec4(1, 0.35f, 0.3f, 1), "%s: Halt verpasst", r.station.c_str()); continue; }
            ImGui::Text("%s: Soll %s, Ist %s, Haltepunkt %+.1f m  ->  Puenktlichkeit %d, Halteposition %d",
                        r.station.c_str(), fmtTime(r.planned).c_str(), fmtTime(r.arrived).c_str(), -r.posError, r.punctPts, r.posPts);
        }
        ImGui::Separator();
        if (ImGui::Button("Nochmal", ImVec2(140, 0))) action = 1;
        ImGui::SameLine();
        if (ImGui::Button("Hauptmenue", ImVec2(140, 0))) action = 2;
    }
    ImGui::End();
    return action;
}

// --- Editor-Fenster "Betrieb" -----------------------------------------------------------------------------------------
// Objekte werden an der Zugspitze gesetzt (Zug an die gewuenschte Stelle fahren/setzen, dann "Hier setzen").
inline void drawEditor(bool& open, ops::Data& d, const RailWorld& w, const Train& train, bool& dirty, bool& saveRequested, bool& testRequested) {
    if (!open) return;
    ImGui::SetNextWindowSize(ImVec2(430, 520), ImGuiCond_FirstUseEver);
    if (!ImGui::Begin("Betrieb (Signale, Limits, Fahrplan)", &open)) { ImGui::End(); return; }
    const bool haveTrain = train.valid();
    const int trk = train.trackIndex(), dir = train.direction();
    const double s = train.position();
    auto mark = [&] { dirty = true; };
    char buf[96];

    ImGui::TextDisabled("Objekte entstehen an der Zugspitze, in Fahrtrichtung des Zuges.");
    { char tb[96]; std::snprintf(tb, sizeof(tb), "%s", d.title.c_str()); if (ImGui::InputText("Titel", tb, sizeof(tb))) { d.title = tb; mark(); } }
    if (ImGui::DragFloat("Hoechstgeschwindigkeit ohne Tafel (km/h)", &d.defaultLimitKmh, 1.0f, 10.0f, 400.0f)) mark();
    if (ImGui::Button("Speichern")) saveRequested = true;
    ImGui::SameLine();
    ImGui::BeginDisabled(!d.hasMission());
    if (ImGui::Button("Fahrt testen (F10 wechselt zurueck)")) testRequested = true;
    ImGui::EndDisabled();
    if (dirty) { ImGui::SameLine(); ImGui::TextColored(ImVec4(1, 0.8f, 0.3f, 1), "ungespeichert"); }

    auto trackDirEditor = [&](auto& o) {   // Gleis, Strecke, Richtung bearbeiten; die Weltposition wird dabei neu gemerkt
        ImGui::SetNextItemWidth(60); if (ImGui::InputInt("Gleis", &o.track, 0, 0)) { o.track = std::max(o.track, 0); ops::stamp(w, o); mark(); }
        ImGui::SameLine(); ImGui::SetNextItemWidth(90); if (ImGui::InputDouble("s", &o.s, 0.0, 0.0, "%.1f")) { o.s = std::max(o.s, 0.0); ops::stamp(w, o); mark(); }
        ImGui::SameLine(); bool fw = o.dir > 0; if (ImGui::Checkbox("vorwaerts", &fw)) { o.dir = fw ? 1 : -1; mark(); }
    };

    if (ImGui::CollapsingHeader("Tempolimits", ImGuiTreeNodeFlags_DefaultOpen)) {
        ImGui::BeginDisabled(!haveTrain);
        if (ImGui::Button("Tafel hier setzen")) { ops::SpeedLimit L; L.track = trk; L.s = s; L.dir = dir; L.kmh = 80.0f; ops::stamp(w, L); d.limits.push_back(L); mark(); }
        ImGui::EndDisabled();
        int del = -1;
        for (size_t i = 0; i < d.limits.size(); ++i) {
            ImGui::PushID(static_cast<int>(i)); ops::SpeedLimit& L = d.limits[i];
            ImGui::SetNextItemWidth(80); if (ImGui::DragFloat("km/h", &L.kmh, 1.0f, 5.0f, 400.0f, "%.0f")) mark();
            ImGui::SameLine(); trackDirEditor(L);
            ImGui::SameLine(); if (ImGui::SmallButton("x")) del = static_cast<int>(i);
            ImGui::PopID();
        }
        if (del >= 0) { d.limits.erase(d.limits.begin() + del); mark(); }
    }
    if (ImGui::CollapsingHeader("Signale", ImGuiTreeNodeFlags_DefaultOpen)) {
        ImGui::BeginDisabled(!haveTrain);
        if (ImGui::Button("Signal hier setzen")) { ops::Signal sg; sg.name = "Signal " + std::to_string(d.signals.size() + 1); sg.track = trk; sg.s = s; sg.dir = dir; ops::stamp(w, sg); d.signals.push_back(sg); mark(); }
        ImGui::EndDisabled();
        int del = -1;
        for (size_t i = 0; i < d.signals.size(); ++i) {
            ImGui::PushID(static_cast<int>(i + 1000)); ops::Signal& g = d.signals[i];
            char nb[64]; std::snprintf(nb, sizeof(nb), "%s", g.name.c_str());
            ImGui::SetNextItemWidth(120); if (ImGui::InputText("##n", nb, sizeof(nb))) { g.name = nb; mark(); }
            ImGui::SameLine(); int m = static_cast<int>(g.mode); ImGui::SetNextItemWidth(100);
            if (ImGui::Combo("##m", &m, "Frei\0Halt\0Takt\0")) { g.mode = static_cast<ops::SignalMode>(m); mark(); }
            ImGui::SameLine(); if (ImGui::SmallButton("x")) del = static_cast<int>(i);
            trackDirEditor(g);
            if (g.mode == ops::SignalMode::Cycle) {
                ImGui::SetNextItemWidth(80); if (ImGui::DragFloat("Takt s", &g.cycle, 1.0f, 5.0f, 600.0f, "%.0f")) mark();
                ImGui::SameLine(); ImGui::SetNextItemWidth(80); if (ImGui::SliderFloat("frei", &g.openFraction, 0.0f, 1.0f, "%.2f")) mark();
                ImGui::SameLine(); ImGui::SetNextItemWidth(80); if (ImGui::DragFloat("Versatz s", &g.phase, 1.0f, 0.0f, 600.0f, "%.0f")) mark();
            }
            ImGui::Separator(); ImGui::PopID();
        }
        if (del >= 0) { d.signals.erase(d.signals.begin() + del); mark(); }
    }
    if (ImGui::CollapsingHeader("Bahnhoefe", ImGuiTreeNodeFlags_DefaultOpen)) {
        ImGui::BeginDisabled(!haveTrain);
        if (ImGui::Button("Haltepunkt hier setzen (Zugspitze)")) { ops::Station st; st.name = "Bahnhof " + std::to_string(d.stations.size() + 1); st.track = trk; st.s = s; st.dir = dir; ops::stamp(w, st); d.stations.push_back(st); mark(); }
        ImGui::EndDisabled();
        int del = -1;
        for (size_t i = 0; i < d.stations.size(); ++i) {
            ImGui::PushID(static_cast<int>(i + 2000)); ops::Station& st = d.stations[i];
            char nb[64]; std::snprintf(nb, sizeof(nb), "%s", st.name.c_str());
            ImGui::SetNextItemWidth(160); if (ImGui::InputText("##n", nb, sizeof(nb))) { st.name = nb; mark(); }
            ImGui::SameLine(); if (ImGui::SmallButton("x")) del = static_cast<int>(i);
            trackDirEditor(st);
            ImGui::Separator(); ImGui::PopID();
        }
        if (del >= 0) {
            d.stations.erase(d.stations.begin() + del);
            for (auto& m : d.mission) { if (m.station == del) m.station = 0; else if (m.station > del) --m.station; }
            mark();
        }
    }
    if (ImGui::CollapsingHeader("Fahrplan", ImGuiTreeNodeFlags_DefaultOpen)) {
        ImGui::BeginDisabled(d.stations.empty());
        if (ImGui::Button("Halt hinzufuegen")) {
            ops::MissionStop m; m.station = 0; m.arrive = d.mission.empty() ? 120.0f : d.mission.back().arrive + d.mission.back().dwell + 180.0f; d.mission.push_back(m); mark();
        }
        ImGui::EndDisabled();
        int del = -1;
        for (size_t i = 0; i < d.mission.size(); ++i) {
            ImGui::PushID(static_cast<int>(i + 3000)); ops::MissionStop& m = d.mission[i];
            const int si = std::clamp(m.station, 0, std::max(static_cast<int>(d.stations.size()) - 1, 0));
            const std::string cur = d.stations.empty() ? std::string("-") : d.stations[si].name;
            ImGui::SetNextItemWidth(140);
            if (ImGui::BeginCombo("##st", cur.c_str())) {
                for (size_t k = 0; k < d.stations.size(); ++k) if (ImGui::Selectable(d.stations[k].name.c_str(), static_cast<int>(k) == si)) { m.station = static_cast<int>(k); mark(); }
                ImGui::EndCombo();
            }
            ImGui::SameLine(); ImGui::SetNextItemWidth(80); if (ImGui::DragFloat("an s", &m.arrive, 1.0f, 0.0f, 36000.0f, "%.0f")) mark();
            ImGui::SameLine(); ImGui::SetNextItemWidth(70); if (ImGui::DragFloat("Halt s", &m.dwell, 1.0f, 5.0f, 600.0f, "%.0f")) mark();
            ImGui::SameLine(); std::snprintf(buf, sizeof(buf), "(%s)", fmtTime(m.arrive).c_str()); ImGui::TextDisabled("%s", buf);
            ImGui::SameLine(); if (ImGui::SmallButton("x")) del = static_cast<int>(i);
            ImGui::PopID();
        }
        if (del >= 0) { d.mission.erase(d.mission.begin() + del); mark(); }
    }
    ImGui::End();
}

// --- Hauptmenue -----------------------------------------------------------------------------------------------------------
struct MapEntry { std::string folder, title; bool hasMission = false; };

inline std::vector<MapEntry> listMaps(const std::string& mapsRoot) {
    namespace fs = std::filesystem;
    std::vector<MapEntry> out;
    std::error_code ec;
    for (fs::directory_iterator it(mapsRoot, ec), end; !ec && it != end; it.increment(ec)) {
        if (!it->is_directory() || !fs::exists(it->path() / "map.json")) continue;
        MapEntry e;
        e.folder = it->path().filename().string();
        e.title = e.folder;
        try {
            std::ifstream f(it->path() / "map.json");
            const nlohmann::json j = nlohmann::json::parse(f);
            const std::string n = j.value("name", std::string());
            if (!n.empty()) e.title = n;
        } catch (...) {}
        e.hasMission = fs::exists(it->path() / "operations.json");
        out.push_back(std::move(e));
    }
    std::sort(out.begin(), out.end(), [](const MapEntry& a, const MapEntry& b) { return a.title < b.title; });
    return out;
}

// Rueckgabe: 0 = nichts, 1 = Fahrt starten (chosen = Ordnername), 2 = Editor, 3 = Beenden
inline int drawMainMenu(ImVec2 ds, const std::vector<MapEntry>& maps, int& sel, std::string& chosen) {
    int action = 0;
    ImGui::SetNextWindowPos(ImVec2(ds.x * 0.5f, ds.y * 0.5f), ImGuiCond_Always, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowSize(ImVec2(std::min(ds.x * 0.9f, 460.0f), 0.0f));
    ImGui::SetNextWindowBgAlpha(0.93f);
    if (ImGui::Begin("Zugsimulator", nullptr, ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoSavedSettings)) {
        ImGui::TextUnformatted("Strecke waehlen");
        ImGui::BeginChild("##maps", ImVec2(0, 180), true);
        for (size_t i = 0; i < maps.size(); ++i) {
            std::string label = maps[i].title + (maps[i].hasMission ? "   [Fahrplan]" : "");
            if (ImGui::Selectable(label.c_str(), static_cast<int>(i) == sel, ImGuiSelectableFlags_AllowDoubleClick)) {
                sel = static_cast<int>(i);
                if (ImGui::IsMouseDoubleClicked(0)) { chosen = maps[i].folder; action = 1; }
            }
        }
        if (maps.empty()) ImGui::TextDisabled("Keine Maps im Ordner maps/ gefunden.");
        ImGui::EndChild();
        const bool ok = sel >= 0 && sel < static_cast<int>(maps.size());
        ImGui::BeginDisabled(!ok);
        if (ImGui::Button("Fahrt starten", ImVec2(-1, 0))) { chosen = maps[sel].folder; action = 1; }
        ImGui::EndDisabled();
        if (ImGui::Button("Editor", ImVec2(-1, 0))) { if (ok) chosen = maps[sel].folder; action = 2; }
        if (ImGui::Button("Beenden", ImVec2(-1, 0))) action = 3;
    }
    ImGui::End();
    return action;
}

}  // namespace opsui