#pragma once
// ============================================================================
// Rudolfsbahn Engine - Editor-Oberflaeche (ImGui)
//
// Header-only (einfach nach src/ui/editor_ui.h legen, keine CMake-Aenderung noetig).
//
// Aufgeraeumt: Map-Tab nach Haeufigkeit sortiert (Hinzufuegen, Objektliste, Auswahl zuerst; Datei, Kamera, Chunks
// eingeklappt), Gleis-Tab mit einklappbarer Liste/Eigenschaften, Zug-Tab mit eingeklappten Wagen (Kurzinfo im Titel).
//
// Layout (feste Panels, funktioniert mit jeder ImGui-Version, kein Docking noetig):
//   oben    : Hauptmenue (Datei / Bearbeiten / Ansicht / Render / Hilfe)
//   rechts  : Inspector mit Tabs (Szene / Map / Gleis / Zug / Gelaende / Grafik), Bereiche einklappbar
//   unten   : Tabs Profiler (Frame-/GPU-Zeit-Verlauf, Statistik) und Assets (Asset-Browser)
//   ganz unten: Statusleiste
//   Mitte   : freie 3D-Ansicht mit kleinem Overlay (Kameraposition, Chunk, Geschwindigkeit)
//
// Tasten (in main.cpp): F1 UI an/aus, F2 Wireframe, G Raster (Hoehe 0), F5 Map speichern, F9 Map neu laden,
//                       Strg+Z / Strg+Y Undo / Redo, Entf loeschen, C Fuehrerstand-Kamera.
// Alle Texte bewusst ASCII (kein Umlaut-Problem je nach Compiler-Codepage).
// ============================================================================

#include <imgui.h>
#include <ImGuizmo.h>
#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/type_ptr.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <limits>
#include <fstream>
#include <random>
#include <functional>
#include <unordered_map>
#include <unordered_set>
#include <string>
#include <vector>

#include "renderer/renderer.h"
#include "map/map.h"
#include "rail/track.h"
#include "rail/train.h"
#include "rail/train_library.h"
#include "terrain/terrain.h"
#include "terrain/terrain_import.h"
#include "terrain/geo_overlay.h"
#include "ui/tool_runner.h"
#include "physics/physics_world.h"
#include "physics/physics_debug_draw.h"

// Alles, was die UI lesen oder aendern darf. Die Referenzen gehoeren main.cpp.
struct EditorContext {
    Renderer& renderer;
    float     dt;          // Roh-Frame-Zeit in Sekunden

    // Szene
    float& hour;          // 0..24
    float& timeScale;     // Spielminuten pro echte Sekunde (0 = Pause)
    bool&  headlight;
    bool&  drawScene;

    // Kamera
    glm::dvec3& camPos;
    float&      camSpeed;
    float&      fovDeg;
    float&      camYaw;       // Blickrichtung (Bogenmass), fuer Lesezeichen / Start-Kamera
    float&      camPitch;

    // Zug
    Train& train;
    float  throttle;      // -1..1 (nur Anzeige)
    float  brake;         // 0..1  (nur Anzeige)
    bool&  cabCamera;     // Fuehrerstand-Kamera an/aus

    // Map
    MapData&           map;
    MapScene&          mapScene;
    std::string&       mapPath;       // Ordner der aktuellen Map (z.B. <exe>/maps/default)
    const std::string& baseDir;       // exe-Ordner, Modellpfade der Map sind relativ dazu
    bool&              mapReadOnly;   // Map-Datei war beschaedigt -> Speichern gesperrt

    // Gleise
    RailWorld& rail;
    RailScene& railScene;

    // Gelaende
    Terrain& terrain;

    // Gizmo / Platzieren
    glm::mat4 viewRotation;                                   // Kameradrehung des Frames (ohne Verschiebung)
    std::function<glm::dvec3(float, float)> mouseRay;         // Fensterpunkt (Pixel) -> Strahlrichtung (normalisiert)

    // Physik-Anzeige
    PhysicsWorld&     physics;
    PhysicsDebugDraw& physDraw;
};

class EditorUI {
public:
    bool visible        = true;
    bool showHierarchy  = true;
    bool showInspector  = true;
    bool showProfiler   = true;
    bool showOverlay    = true;
    bool  showGrid      = true;    // Orientierungsraster bei Hoehe 0 (Taste G)
    float gridCell      = 1.0f;    // kleinste Rasterweite in m (groebere Stufen: 10x und 100x)
    bool requestQuit    = false;
    int  mapSelected    = -1;   // gewaehltes Map-Objekt (-1 = keins); main.cpp setzt es beim Anklicken
    bool showAssets     = true;
    bool physTracks     = true;    // Physik-Anzeige: Gleis-Collider bauen/zeigen (Tab "Physik")
    bool physCars       = true;    // Physik-Anzeige: Wagen-Collider bauen/zeigen

    // Gizmo: 0 = Verschieben, 1 = Drehen, 2 = Skalieren (in main.cpp auf den Tasten 1 / 2 / 3)
    int  gizmoOp        = 0;
    bool gizmoLocal     = false;
    bool gizmoSnap      = false;   // Raster an/aus (Schrittweiten unten)
    // Achsensperre fuer Gizmo UND Ziehen im Bild: 0 = frei, 1 = nur X, 2 = nur Y, 3 = nur Z (Welt- bzw. Objektachse laut "Lokal")
    int  axisLock       = 0;
    float snapMove      = 0.5f;    // m
    float snapRotate    = 15.0f;   // Grad
    float snapScale     = 0.1f;

    // Gleis-Modus: aktiv, solange der Tab "Gleis" offen ist (Klick waehlt dann Gleispunkte statt Map-Objekte)
    bool trackMode      = false;
    bool showTracks     = true;    // Gleise als Linien im Bild
    int  trackSel       = -1;      // gewaehltes Gleis
    int  pointSel       = -1;      // gewaehlter Kontrollpunkt darin

    // Von main.cpp (Tasten) gesetzt, werden in draw() abgearbeitet
    bool requestUndo = false, requestRedo = false, requestDelete = false;
    bool requestSave = false, requestReload = false;
    // Map (Ordnername unter maps/) beim naechsten Frame oeffnen; speichert die aktuelle vorher (Hauptmenue)
    void requestOpenMap(const std::string& name) { m_pendingOpen = name; }
    bool mapDragActive = false;    // main.cpp: Objekt wird gerade mit der Maus gezogen (Undo-Eintrag erst beim Loslassen)
    bool requestCopy = false, requestPaste = false, requestSelectAll = false;
    bool toggleMap2D = false;      // main.cpp: Taste 9

    // Gelaende-Modus: aktiv, solange der Tab "Gelaende" offen ist (Linksklick malt dann)
    bool terrainMode = false;

    // Beenden: main.cpp setzt quitRequested (Fenster schliessen); bei ungespeicherten Aenderungen fragt der Editor nach
    // und setzt erst danach quitConfirmed. discardOnQuit = beim Beenden NICHT speichern.
    bool quitRequested = false, quitConfirmed = false, discardOnQuit = false;

    bool   autosave = true;              // geaenderte Map regelmaessig automatisch speichern
    float  autosaveSeconds = 120.0f;

    // Linksklick im 3D-Bild auf ein Objekt (hit = Index oder -1). additive (Strg) = zur Auswahl hinzufuegen/entfernen.
    // Setzt auch die Ausgangslage fuer Undo (vor dem Ziehen).
    void selectClick(MapData& map, int hit, bool additive) {
        if (!additive) clearSel(map);
        if (hit >= 0 && hit < static_cast<int>(map.objects.size())) {
            MapObject& o = map.objects[hit];
            o.selected = additive ? !o.selected : true;
            mapSelected = o.selected ? hit : firstSelected(map);
        } else if (!additive) {
            mapSelected = -1;
        }
        resnap(map);
    }
    bool hasUnsavedChanges() const { return m_dirty; }

    // true, solange die Maus ueber dem Gizmo ist oder es benutzt wird (dann nicht im 3D-Bild anklicken)
    bool gizmoBusy() const {
        const bool has = trackMode ? pointSel >= 0 : mapSelected >= 0;
        return visible && has && gizmoHot();
    }

    // true, solange das Gizmo wirklich gezogen wird (dann darf main.cpp das Objekt nicht zusaetzlich ziehen)
    bool gizmoUsing() const { return visible && anyGizmoUsing(); }

    // Verschieben nutzt das eigene Achsen-Gizmo (je Pfeil genau EINE Achse), Drehen/Skalieren weiter ImGuizmo.
    bool axisGizmoBusy() const { return m_axisHover || m_axisActive >= 0; }
    bool anyGizmoUsing() const { return m_axisActive >= 0 || ImGuizmo::IsUsing(); }
    bool gizmoHot() const {
        if (axisGizmoBusy()) return true;
        if (trackMode || gizmoOp == 0) return false;     // dort wird ImGuizmo nicht benutzt (sein Zustand waere veraltet)
        return ImGuizmo::IsOver() || ImGuizmo::IsUsing();
    }

    // Rastet X/Z auf das Raster ein (wenn "Raster" an ist); Y bleibt
    glm::dvec3 snapPoint(glm::dvec3 p) const {
        if (!gizmoSnap || snapMove <= 0.0f) return p;
        const double st = static_cast<double>(snapMove);
        p.x = std::round(p.x / st) * st;
        p.z = std::round(p.z / st) * st;
        return p;
    }

    // Nach ImGui::CreateContext() aufrufen.
    void init() { applyTheme(); }

    // Zwischen ImGui::NewFrame() und ImGui::Render().
    void draw(EditorContext& ctx) {
        // Verlaeufe fuer den Profiler (laufen auch bei ausgeblendeter UI weiter)
        m_frameMs[m_histPos] = ctx.dt * 1000.0f;
        m_gpuMs[m_histPos]   = ctx.renderer.timings().gpuTotalMs();
        m_histPos = (m_histPos + 1) % kHistory;

        if (!visible) { trackMode = false; terrainMode = false; handleRequests(ctx); return; }   // Tasten (F5, Undo, ...) wirken auch ohne UI

        drawMenuBar(ctx);
        handleRequests(ctx);

        // F6 (Laptop: fn + F6): Tab "Gelaende" mit Werkzeug "Vegetation" oeffnen bzw. zurueck zu "Gelaende malen"
        if (!ImGui::GetIO().WantTextInput && ImGui::IsKeyPressed(ImGuiKey_F6, false)) {
            if (terrainMode && m_terrainTool == 1) m_terrainTool = 0;   // zurueck zum Hoehenpinsel
            else { m_terrainTool = 1; m_selectTerrainTab = true; }
        }

        ImGuizmo::BeginFrame();
        drawGizmo(ctx);
        syncMinRadius(ctx);
        drawRailOverlay(ctx);
        drawMap2D(ctx);
        pollTool(ctx);
        if (!trackMode) m_switchPlaceMode = false;
        if (trackMode) { handleTrackClick(ctx); handleSwitchPlace(ctx); drawTrackSnapPreview(ctx); }
        if (terrainMode) {
            if (m_terrainTool == 1) handleVegetationBrush(ctx);
            else if (m_terrainTool == 2) handleMeasure(ctx);
            else if (m_terrainTool == 3) handlePath(ctx);
            else handleTerrainBrush(ctx);
        }
        else if (!trackMode) handleBoxSelect(ctx);
        if ((!terrainMode || m_terrainTool != 0) && m_painting) { m_painting = false; commitStroke(ctx); }   // Tab/Werkzeug waehrend eines Strichs gewechselt
        if ((!terrainMode || m_terrainTool != 1) && m_vegPainting) { m_vegPainting = false; commitVegStroke(ctx); }
        drawSelectionOverlay(ctx);
        drawBrushOverlay(ctx);
        drawToolOverlays(ctx);

        const ImGuiViewport* vp = ImGui::GetMainViewport();
        const float fs      = ImGui::GetFontSize();
        const float statusH = fs * 1.9f;
        const ImVec2 wp = vp->WorkPos, ws = vp->WorkSize;
        const float areaH = std::max(ws.y - statusH, 100.0f);

        float lw = 0.0f;
        float rw = showInspector ? fs * 31.0f : 0.0f;
        const float maxSide = ws.x * 0.7f;
        if (lw + rw > maxSide && lw + rw > 0.0f) { const float k = maxSide / (lw + rw); lw *= k; rw *= k; }
        const bool showBottom = showProfiler || showAssets;
        const float bh = showBottom ? std::min(fs * 14.0f, areaH * 0.45f) : 0.0f;

        const ImGuiWindowFlags panel = ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoResize |
                                       ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoSavedSettings;

        m_trackModeNext = false;
        m_terrainModeNext = false;
        if (showInspector) {
            ImGui::SetNextWindowPos(ImVec2(wp.x + ws.x - rw, wp.y));
            ImGui::SetNextWindowSize(ImVec2(rw, areaH));
            if (ImGui::Begin("Inspector", &showInspector, panel)) drawInspector(ctx);
            ImGui::End();
        }
        trackMode = showInspector && m_trackModeNext;
        terrainMode = showInspector && m_terrainModeNext;

        if (showBottom) {
            ImGui::SetNextWindowPos(ImVec2(wp.x + lw, wp.y + areaH - bh));
            ImGui::SetNextWindowSize(ImVec2(std::max(ws.x - lw - rw, 50.0f), bh));
            if (ImGui::Begin("Unten", nullptr, panel)) drawBottom(ctx);
            ImGui::End();
        }

        if (showOverlay) {
            ImGui::SetNextWindowPos(ImVec2(wp.x + ws.x - rw - 12.0f, wp.y + 12.0f), ImGuiCond_Always, ImVec2(1.0f, 0.0f));
            ImGui::SetNextWindowBgAlpha(0.45f);
            const ImGuiWindowFlags ov = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize |
                                        ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing |
                                        ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoInputs;
            if (ImGui::Begin("##overlay", nullptr, ov)) {
                const glm::dvec3& cp = ctx.camPos;
                const ChunkKey ck = ctx.map.chunkOf(cp);
                ImGui::Text("X %.1f   Y %.1f   Z %.1f", cp.x, cp.y, cp.z);
                ImGui::TextDisabled("Chunk %d / %d", static_cast<int>(ck.x), static_cast<int>(ck.z));
                if (ctx.train.valid()) ImGui::Text("%.1f km/h", std::abs(ctx.train.speed()) * 3.6f);
            }
            ImGui::End();
        }

        drawDialogs(ctx);
        drawQuitDialog(ctx);
        if (m_autoFitPending && !anyGizmoUsing() && !ImGui::IsAnyItemActive()) {   // Gelaende automatisch ans Gleis anpassen
            m_autoFitPending = false;
            if (m_autoFit && ctx.terrain.chunkCount() > 0 && m_autoFitTrack == trackSel) fitTerrainToTracks(ctx, true);   // Planum-Schicht neu berechnen (alte Anpassung wird zurueckgenommen)
        }
        undoWatch(ctx);
        drawStatusBar(ctx, wp, ws, statusH);
    }

private:
    // ------------------------------------------------------------------ Hilfsfunktionen
    static ImVec4 rgb(int r, int g, int b, float a = 1.0f) { return ImVec4(r / 255.0f, g / 255.0f, b / 255.0f, a); }
    static ImVec4 accent() { return rgb(96, 165, 250); }

    static std::string lowerAscii(std::string s) {
        for (char& c : s) if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
        return s;
    }

    static void sectionHeader(const char* text) {
        ImGui::Spacing();
        ImGui::TextColored(accent(), "%s", text);
        ImGui::Separator();
    }

    // Einklappbarer Bereich in den Inspector-Tabs (Zustand pro Tab, siehe PushID in drawInspector)
    static bool section(const char* label, bool openByDefault = false) {
        return ImGui::CollapsingHeader(label, openByDefault ? ImGuiTreeNodeFlags_DefaultOpen : ImGuiTreeNodeFlags_None);
    }

    static void helpMarker(const char* text) {
        ImGui::SameLine();
        ImGui::TextDisabled("(?)");
        if (ImGui::IsItemHovered()) {
            ImGui::BeginTooltip();
            ImGui::PushTextWrapPos(ImGui::GetFontSize() * 28.0f);
            ImGui::TextUnformatted(text);
            ImGui::PopTextWrapPos();
            ImGui::EndTooltip();
        }
    }

    static std::string humanCount(uint64_t v) {
        char buf[32];
        if (v >= 1000000ull)   std::snprintf(buf, sizeof(buf), "%.2f M", static_cast<double>(v) / 1e6);
        else if (v >= 1000ull) std::snprintf(buf, sizeof(buf), "%.1f k", static_cast<double>(v) / 1e3);
        else                   std::snprintf(buf, sizeof(buf), "%llu", static_cast<unsigned long long>(v));
        return buf;
    }

    // ------------------------------------------------------------------ Theme
    void applyTheme() {
        ImGuiStyle& s = ImGui::GetStyle();
        s.WindowRounding = 6.0f;  s.ChildRounding = 4.0f;  s.FrameRounding = 4.0f;
        s.PopupRounding = 4.0f;   s.ScrollbarRounding = 6.0f; s.GrabRounding = 4.0f; s.TabRounding = 4.0f;
        s.WindowBorderSize = 1.0f; s.FrameBorderSize = 0.0f; s.PopupBorderSize = 1.0f;
        s.WindowPadding = ImVec2(10, 10); s.FramePadding = ImVec2(8, 5);
        s.ItemSpacing = ImVec2(8, 6);     s.ItemInnerSpacing = ImVec2(6, 4);
        s.IndentSpacing = 16.0f; s.ScrollbarSize = 12.0f; s.GrabMinSize = 10.0f;
        s.WindowTitleAlign = ImVec2(0.0f, 0.5f);

        const ImVec4 acc   = rgb(59, 130, 246);
        const ImVec4 accHi = rgb(96, 165, 250);
        const ImVec4 accLo = rgb(37, 99, 235);

        ImVec4* c = s.Colors;
        c[ImGuiCol_Text]                 = rgb(226, 232, 240);
        c[ImGuiCol_TextDisabled]         = rgb(115, 127, 145);
        c[ImGuiCol_WindowBg]             = rgb(17, 20, 26, 0.94f);
        c[ImGuiCol_ChildBg]              = rgb(0, 0, 0, 0.0f);
        c[ImGuiCol_PopupBg]              = rgb(22, 26, 34, 0.98f);
        c[ImGuiCol_Border]               = rgb(46, 54, 68);
        c[ImGuiCol_BorderShadow]         = rgb(0, 0, 0, 0.0f);
        c[ImGuiCol_FrameBg]              = rgb(30, 36, 47);
        c[ImGuiCol_FrameBgHovered]       = rgb(40, 48, 62);
        c[ImGuiCol_FrameBgActive]        = rgb(48, 58, 76);
        c[ImGuiCol_TitleBg]              = rgb(22, 26, 34);
        c[ImGuiCol_TitleBgActive]        = rgb(27, 32, 42);
        c[ImGuiCol_TitleBgCollapsed]     = rgb(22, 26, 34);
        c[ImGuiCol_MenuBarBg]            = rgb(20, 24, 31);
        c[ImGuiCol_ScrollbarBg]          = rgb(0, 0, 0, 0.0f);
        c[ImGuiCol_ScrollbarGrab]        = rgb(58, 68, 86);
        c[ImGuiCol_ScrollbarGrabHovered] = rgb(76, 90, 112);
        c[ImGuiCol_ScrollbarGrabActive]  = rgb(96, 112, 138);
        c[ImGuiCol_CheckMark]            = accHi;
        c[ImGuiCol_SliderGrab]           = acc;
        c[ImGuiCol_SliderGrabActive]     = accHi;
        c[ImGuiCol_Button]               = rgb(38, 46, 60);
        c[ImGuiCol_ButtonHovered]        = accLo;
        c[ImGuiCol_ButtonActive]         = acc;
        c[ImGuiCol_Header]               = rgb(37, 99, 235, 0.35f);
        c[ImGuiCol_HeaderHovered]        = rgb(37, 99, 235, 0.55f);
        c[ImGuiCol_HeaderActive]         = rgb(37, 99, 235, 0.75f);
        c[ImGuiCol_Separator]            = rgb(46, 54, 68);
        c[ImGuiCol_SeparatorHovered]     = accHi;
        c[ImGuiCol_SeparatorActive]      = acc;
        c[ImGuiCol_ResizeGrip]           = rgb(58, 68, 86, 0.5f);
        c[ImGuiCol_ResizeGripHovered]    = accHi;
        c[ImGuiCol_ResizeGripActive]     = acc;
        c[ImGuiCol_Tab]                  = rgb(24, 29, 38);
        c[ImGuiCol_TabHovered]           = accLo;
#if IMGUI_VERSION_NUM >= 19090
        c[ImGuiCol_TabSelected]          = rgb(37, 99, 235, 0.80f);
#else
        c[ImGuiCol_TabActive]            = rgb(37, 99, 235, 0.80f);
#endif
        c[ImGuiCol_PlotLines]            = accHi;
        c[ImGuiCol_PlotLinesHovered]     = rgb(251, 146, 60);
        c[ImGuiCol_PlotHistogram]        = acc;
        c[ImGuiCol_PlotHistogramHovered] = accHi;
        c[ImGuiCol_TableHeaderBg]        = rgb(27, 32, 42);
        c[ImGuiCol_TableBorderStrong]    = rgb(46, 54, 68);
        c[ImGuiCol_TableBorderLight]     = rgb(34, 41, 53);
        c[ImGuiCol_TableRowBg]           = rgb(0, 0, 0, 0.0f);
        c[ImGuiCol_TableRowBgAlt]        = rgb(255, 255, 255, 0.03f);
        c[ImGuiCol_TextSelectedBg]       = rgb(37, 99, 235, 0.45f);
        c[ImGuiCol_ModalWindowDimBg]     = rgb(0, 0, 0, 0.55f);
    }

    // ------------------------------------------------------------------ Hauptmenue
    void drawMenuBar(EditorContext& ctx) {
        if (!ImGui::BeginMainMenuBar()) return;
        RenderSettings& rs = ctx.renderer.settings;

        if (ImGui::BeginMenu("Datei")) {
            if (ImGui::MenuItem("Neue Map ...")) { m_popupMode = 0; m_nameBuf[0] = 0; m_openPopup = true; }
            if (ImGui::BeginMenu("Map oeffnen")) {
                refreshMaps(ctx);
                if (m_maps.empty()) ImGui::TextDisabled("(keine Maps gefunden)");
                const std::string cur = currentMapName(ctx);
                for (const std::string& n : m_maps)
                    if (ImGui::MenuItem(n.c_str(), nullptr, n == cur)) m_pendingOpen = n;
                ImGui::EndMenu();
            }
            ImGui::Separator();
            if (ImGui::MenuItem("Speichern", "F5")) mapSave(ctx);
            if (ImGui::MenuItem("Speichern unter ...")) { m_popupMode = 1; m_nameBuf[0] = 0; m_openPopup = true; }
            if (ImGui::MenuItem("Neu laden (Aenderungen verwerfen)", "F9")) mapReload(ctx);
            ImGui::Separator();
            if (ImGui::MenuItem("Beenden", "Alt+F4")) quitRequested = true;
            ImGui::EndMenu();
        }
        if (ImGui::BeginMenu("Bearbeiten")) {
            if (ImGui::MenuItem("Rueckgaengig", "Strg+Z", false, !m_undo.empty())) undo(ctx);
            if (ImGui::MenuItem("Wiederholen", "Strg+Y", false, !m_redo.empty())) redo(ctx);
            ImGui::Separator();
            if (ImGui::MenuItem("Alles auswaehlen", "Strg+A")) requestSelectAll = true;
            if (ImGui::MenuItem("Kopieren", "Strg+C")) requestCopy = true;
            if (ImGui::MenuItem("Einfuegen", "Strg+V", false, !m_clip.empty())) requestPaste = true;
            ImGui::Separator();
            ImGui::MenuItem("Einrasten (Gizmo / Platzieren)", nullptr, &gizmoSnap);
            ImGui::MenuItem("Autospeichern", nullptr, &autosave);
            ImGui::EndMenu();
        }
        if (ImGui::BeginMenu("Ansicht")) {
            ImGui::MenuItem("Inspector",  nullptr, &showInspector);
            ImGui::MenuItem("Profiler",   nullptr, &showProfiler);
            ImGui::MenuItem("Assets",     nullptr, &showAssets);
            ImGui::MenuItem("Overlay",    nullptr, &showOverlay);
            ImGui::MenuItem("Gleise im Bild", nullptr, &showTracks);
            ImGui::MenuItem("Raster (Hoehe 0)", "G", &showGrid);
            ImGui::Separator();
            if (ImGui::MenuItem("Oberflaeche ausblenden", "F1")) visible = false;
            ImGui::EndMenu();
        }
        if (ImGui::BeginMenu("Render")) {
            ImGui::MenuItem("Wireframe", "F2", &rs.wireframe);
            ImGui::MenuItem("Frustum-Culling", nullptr, &rs.frustumCulling);
            ImGui::MenuItem("VSync", nullptr, &rs.vsync);
            ImGui::MenuItem("Himmel", nullptr, &rs.drawSky);
            ImGui::MenuItem("Szene zeichnen", nullptr, &ctx.drawScene);
            ImGui::Separator();
            if (ImGui::MenuItem("Qualitaet: Niedrig")) ctx.renderer.setQualityPreset(QualityPreset::Low);
            if (ImGui::MenuItem("Qualitaet: Mittel"))  ctx.renderer.setQualityPreset(QualityPreset::Medium);
            if (ImGui::MenuItem("Qualitaet: Hoch"))    ctx.renderer.setQualityPreset(QualityPreset::High);
            ImGui::EndMenu();
        }
        if (ImGui::BeginMenu("Hilfe")) {
            ImGui::TextDisabled("Kamera");
            ImGui::BulletText("Rechte Maustaste halten + Maus: umschauen");
            ImGui::BulletText("W A S D: bewegen, Q / E: runter / hoch");
            ImGui::BulletText("Shift: 4x schneller");
            ImGui::Separator();
            ImGui::TextDisabled("Zug");
            ImGui::BulletText("Pfeil hoch / runter: Gas / Rueckwaerts");
            ImGui::BulletText("Leertaste: Bremse");
            ImGui::BulletText("C: Fuehrerstand-Kamera an / aus");
            ImGui::Separator();
            ImGui::TextDisabled("Map-Editor");
            ImGui::BulletText("Linksklick: Map-Objekt waehlen, gedrueckt halten: verschieben");
            ImGui::BulletText("1 / 2 / 3: Gizmo verschieben / drehen / skalieren");
            ImGui::BulletText("Strg+Z / Strg+Y: Rueckgaengig / Wiederholen");
            ImGui::BulletText("Entf: Objekt bzw. Gleispunkt loeschen");
            ImGui::BulletText("F5: speichern   F9: neu laden");
            ImGui::Separator();
            ImGui::TextDisabled("Gleise (Tab 'Gleis')");
            ImGui::BulletText("Klick: Kontrollpunkt waehlen");
            ImGui::BulletText("Strg+Klick: Punkt setzen (nach dem gewaehlten Punkt)");
            ImGui::BulletText("Gizmo: gewaehlten Punkt verschieben");
            ImGui::BulletText("Bogen / Gerade / Weiche: Abschnitte 'Bogen und Gerade' und 'Verbindungen und Weichen'");
            ImGui::BulletText("Gizmo-Pfeil ziehen: bewegt nur entlang dieser einen Achse");
            ImGui::BulletText("Abschnitt 'Einrasten (Snapping)': Strg gehalten zeigt den Fangring (Gleisende / Punkt / Gerade)");
            ImGui::BulletText("Abschnitt 'Streckenbau-Werkzeuge': Gelaende automatisch anpassen, Hoehenprofil glaetten, Vegetation raeumen");
            ImGui::Separator();
            ImGui::TextDisabled("Vegetations-Brush (Tab 'Gelaende', Werkzeug 'Vegetation')");
            ImGui::BulletText("F6 (Laptop: fn + F6): Vegetations-Brush an / aus");
            ImGui::BulletText("Linksklick halten: Baeume / Straeucher streuen, Strg+Linksklick: radieren");
            ImGui::BulletText("Erst Modelle in der Liste 'Modelle' hinzufuegen; Radius, Dichte, Zufall und Regeln einstellen");
            ImGui::BulletText("Ein Strich = ein Undo-Schritt (Strg+Z)");
            ImGui::Separator();
            ImGui::TextDisabled("Weitere Werkzeuge");
            ImGui::BulletText("Tab 'Gelaende', Abschnitt 'Texturen': Boden- und Schotter-Textur aus Bilddateien waehlen (.dds / .png / .jpg)");
            ImGui::BulletText("Tab 'Gelaende', Werkzeug 'Messen': zwei Klicks messen Entfernung, Hoehenunterschied und Steigung");
            ImGui::BulletText("Tab 'Gelaende', Werkzeug 'Pfad': Punkte klicken, dann Zaeune / Strassen / Mauern entlang des Pfads setzen");
            ImGui::BulletText("Tab 'Map', 'Pruefung (Fehlerliste)': findet zu enge Radien, zu steile Stellen, lose Gleisenden, Gleise unter dem Gelaende");
            ImGui::BulletText("Tab 'Map', 'Uebersichtskarte': Draufsicht, Klick setzt die Kamera");
            ImGui::BulletText("Tab 'Gleis', 'Streckenbau-Werkzeuge': Parallelgleis erzeugen");
            ImGui::Separator();
            ImGui::TextDisabled("F1: UI an / aus   F2: Wireframe   F6: Vegetations-Brush   G: Raster");
            ImGui::EndMenu();
        }

        char buf[64];
        std::snprintf(buf, sizeof(buf), "%.0f FPS  |  %.2f ms", ImGui::GetIO().Framerate, ctx.dt * 1000.0f);
        const float w = ImGui::CalcTextSize(buf).x + ImGui::GetStyle().ItemSpacing.x * 2.0f;
        ImGui::SameLine(ImGui::GetWindowWidth() - w);
        ImGui::TextDisabled("%s", buf);

        ImGui::EndMainMenuBar();
    }

    // ------------------------------------------------------------------ Statusleiste
    void drawStatusBar(EditorContext& ctx, const ImVec2& wp, const ImVec2& ws, float statusH) {
        const float fs = ImGui::GetFontSize();
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(12.0f, std::max((statusH - fs) * 0.5f, 0.0f)));
        ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0.0f);
        ImGui::SetNextWindowPos(ImVec2(wp.x, wp.y + ws.y - statusH));
        ImGui::SetNextWindowSize(ImVec2(ws.x, statusH));
        const ImGuiWindowFlags fl = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove |
                                    ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing |
                                    ImGuiWindowFlags_NoBringToFrontOnFocus;
        if (ImGui::Begin("##status", nullptr, fl)) {
            auto sep = [] { ImGui::SameLine(); ImGui::TextDisabled("|"); ImGui::SameLine(); };
            const RenderStats& st = ctx.renderer.stats();
            const int hh = static_cast<int>(ctx.hour) % 24;
            const int mm = static_cast<int>((ctx.hour - std::floor(ctx.hour)) * 60.0f) % 60;

            ImGui::TextColored(accent(), "Rudolfsbahn Engine");
            sep(); ImGui::TextDisabled("%s", ctx.renderer.gpuName().empty() ? "GPU" : ctx.renderer.gpuName().c_str());
            sep(); ImGui::Text("Draw-Calls %u", st.drawCalls);
            sep(); ImGui::Text("Dreiecke %s", humanCount(st.triangles).c_str());
            sep(); ImGui::Text("%02d:%02d", hh, mm);
            if (ctx.renderer.settings.wireframe) { sep(); ImGui::TextColored(rgb(251, 146, 60), "WIREFRAME"); }
            sep(); ImGui::TextDisabled("%s", currentMapName(ctx).c_str());
            if (m_dirty) { ImGui::SameLine(); ImGui::TextColored(rgb(251, 191, 36), "* ungespeichert"); }
            if (ctx.mapReadOnly) { sep(); ImGui::TextColored(rgb(248, 113, 113), "SCHREIBGESCHUETZT"); }
        }
        ImGui::End();
        ImGui::PopStyleVar(2);
    }

    // ------------------------------------------------------------------ Inspector
    void drawInspector(EditorContext& ctx) {
        if (!ImGui::BeginTabBar("##inspector", ImGuiTabBarFlags_FittingPolicyScroll | ImGuiTabBarFlags_TabListPopupButton)) return;
        if (ImGui::BeginTabItem("Szene"))    { ImGui::PushID("scene");   tabScene(ctx);   ImGui::PopID(); ImGui::EndTabItem(); }
        if (ImGui::BeginTabItem("Map"))      { ImGui::PushID("map");     tabMap(ctx);     ImGui::PopID(); ImGui::EndTabItem(); }
        if (ImGui::BeginTabItem("Gleis"))    { ImGui::PushID("rail");    tabRail(ctx);    ImGui::PopID(); ImGui::EndTabItem(); }
        if (ImGui::BeginTabItem("Zug"))      { ImGui::PushID("train");   tabTrain(ctx);   ImGui::PopID(); ImGui::EndTabItem(); }
        if (ImGui::BeginTabItem("Physik"))   { ImGui::PushID("physics"); tabPhysics(ctx); ImGui::PopID(); ImGui::EndTabItem(); }
        const ImGuiTabItemFlags terrainTabFlags = m_selectTerrainTab ? ImGuiTabItemFlags_SetSelected : ImGuiTabItemFlags_None;
        m_selectTerrainTab = false;
        if (ImGui::BeginTabItem("Gelaende", nullptr, terrainTabFlags)) { ImGui::PushID("terrain"); tabTerrain(ctx); ImGui::PopID(); ImGui::EndTabItem(); }
        if (ImGui::BeginTabItem("Grafik"))   { ImGui::PushID("render");  tabRender(ctx);  ImGui::PopID(); ImGui::EndTabItem(); }
        ImGui::EndTabBar();
    }

    void tabRender(EditorContext& ctx) {
        Renderer& r = ctx.renderer;
        RenderSettings& rs = r.settings;
        ImGuiIO& io = ImGui::GetIO();

        sectionHeader("Qualitaet");
        const float bw = (ImGui::GetContentRegionAvail().x - ImGui::GetStyle().ItemSpacing.x * 2.0f) / 3.0f;
        if (ImGui::Button("Niedrig", ImVec2(bw, 0))) r.setQualityPreset(QualityPreset::Low);
        ImGui::SameLine();
        if (ImGui::Button("Mittel", ImVec2(bw, 0)))  r.setQualityPreset(QualityPreset::Medium);
        ImGui::SameLine();
        if (ImGui::Button("Hoch", ImVec2(bw, 0)))    r.setQualityPreset(QualityPreset::High);

        sectionHeader("Aufloesung");
        ImGui::SliderFloat("Render-Skala", &rs.renderScale, 0.25f, 2.0f, "%.2f");
        const int winW = std::max(1, static_cast<int>(io.DisplaySize.x * io.DisplayFramebufferScale.x));
        const int winH = std::max(1, static_cast<int>(io.DisplaySize.y * io.DisplayFramebufferScale.y));
        const float sc = std::clamp(r.effectiveRenderScale(), 0.25f, 2.0f);
        ImGui::TextDisabled("Szene: %d x %d  (Fenster %d x %d)",
                            std::max(1, static_cast<int>(winW * sc)), std::max(1, static_cast<int>(winH * sc)), winW, winH);
        ImGui::Checkbox("Nur bei Aenderungen neu zeichnen", &rs.renderOnChange);
        helpMarker("Aendert sich nichts (Kamera, Zug, Tageszeit, Map, Gleise, Gelaende, Einstellungen), wird das letzte Szenenbild "
                   "wiederverwendet. Das spart fast die gesamte GPU-Last im Stand. Zur Sicherheit wird in der eingestellten Zeit trotzdem aufgefrischt.");
        if (rs.renderOnChange) {
            ImGui::SliderFloat("Auffrischung", &rs.renderOnChangeRefresh, 0.0f, 5.0f, rs.renderOnChangeRefresh > 0.0f ? "alle %.1f s" : "nie");
            ImGui::TextDisabled(r.sceneReused() ? "Szene: gespeichertes Bild" : "Szene: neu gezeichnet");
        }
        ImGui::Checkbox("Dynamische Aufloesung", &rs.dynamicResolution);
        helpMarker("Senkt die Szenen-Aufloesung automatisch, wenn die GPU-Zeit ueber dem Ziel liegt, und hebt sie wieder an, wenn Luft ist. "
                   "Braucht eingeschaltetes Profiling. Nie hoeher als die Render-Skala.");
        if (rs.dynamicResolution) {
            ImGui::SliderFloat("Ziel GPU-Zeit", &rs.dynamicTargetMs, 4.0f, 33.0f, "%.1f ms");
            ImGui::SliderFloat("Kleinster Faktor", &rs.dynamicMinScale, 0.25f, 1.0f, "%.2f");
        }

        static const float kAniso[] = { 1.0f, 2.0f, 4.0f, 8.0f, 16.0f };
        static const char* kAnisoNames[] = { "Aus", "2x", "4x", "8x", "16x" };
        int ai = 0;
        for (int i = 0; i < 5; ++i) if (rs.anisotropy >= kAniso[i]) ai = i;
        if (ImGui::Combo("Anisotropie", &ai, kAnisoNames, 5)) rs.anisotropy = kAniso[ai];

        static const int   kMsaa[] = { 0, 2, 4, 8 };
        static const char* kMsaaNames[] = { "Aus", "2x", "4x", "8x" };
        int mi = 0;
        for (int i = 0; i < 4; ++i) if (rs.msaaSamples >= kMsaa[i]) mi = i;
        if (ImGui::Combo("Kantenglaettung (MSAA)", &mi, kMsaaNames, 4)) rs.msaaSamples = kMsaa[mi];
        helpMarker("Glaettet Kanten der Szene (Gleise, Gebaeude, Masten). Kostet GPU-Zeit und Speicher, bei schwachen Grafikkarten besser aus lassen "
                   "oder die Render-Skala erhoehen. Laub mit Alpha-Test wird dadurch nicht glatter.");
        if (r.activeMsaaSamples() != (rs.msaaSamples >= 2 ? r.activeMsaaSamples() : 0))
            ImGui::TextDisabled("Aktiv: %dx (Grafikkarte begrenzt)", r.activeMsaaSamples());

        sectionHeader("Sichtbarkeit");
        ImGui::Checkbox("Frustum-Culling", &rs.frustumCulling);
        ImGui::SliderFloat("Sichtweite", &rs.drawDistance, 0.0f, 5000.0f, rs.drawDistance <= 0.0f ? "Nebel-Ende" : "%.0f m");
        ImGui::Separator();
        ImGui::TextDisabled("Laub (Baeume, Straeucher)");
        ImGui::SliderFloat("Mip-Ausgleich", &rs.alphaMipBoost, 0.0f, 0.6f, "%.2f");
        helpMarker("Blaetter aus Bildkarten (Alpha-Test) werden mit Entfernung sonst duenn und verschwinden. Hoeher = fuellt die Baeume in der Ferne mehr.");
        ImGui::SliderFloat("Licht durch Blaetter", &rs.foliageTranslucency, 0.0f, 1.0f, "%.2f");
        helpMarker("Die Sonnenabgewandte Seite eines Baums scheint leicht hell durch die Blaetter, statt schwarz zu sein.");
        ImGui::SliderFloat("Weiche Beleuchtung", &rs.foliageNormalSmooth, 0.0f, 1.0f, "%.2f");
        helpMarker("Glaettet die Normalen der Blattkarten Richtung oben: Kronen wirken rund statt wie einzelne Karten.");
        ImGui::TextDisabled("Wald-Leistung");
        ImGui::SliderFloat("Ausduennen ab", &rs.foliageThinStart, 0.0f, 2000.0f, rs.foliageThinStart <= 0.0f ? "aus" : "%.0f m");
        helpMarker("Weit entfernte Baeume werden zufaellig (pro Baum fest, ohne Flackern) weggelassen. Die Dichte sinkt von 100 % bei dieser Entfernung auf 'Anteil am Ende'. "
                   "Spart Dreiecke und ueberlappende Blattflaechen im fernen Wald; im Nebel faellt es kaum auf. 0 = aus. Betrifft nur Modelle mit Laub (Alpha-Test), keine Gleise oder Gebaeude.");
        ImGui::BeginDisabled(rs.foliageThinStart <= 0.0f);
        ImGui::SliderFloat("Ausduennen bis", &rs.foliageThinEnd, 100.0f, 3000.0f, "%.0f m");
        ImGui::SliderFloat("Anteil am Ende", &rs.foliageThinKeep, 0.05f, 1.0f, "%.2f");
        ImGui::EndDisabled();
        if (rs.foliageThinEnd < rs.foliageThinStart + 1.0f) rs.foliageThinEnd = rs.foliageThinStart + 1.0f;
        ImGui::Checkbox("Laub von vorn nach hinten sortieren", &rs.sortFoliage);
        helpMarker("Zeichnet nahe Baeume grob von vorn nach hinten. Die Grafikkarte verwirft dann dahinterliegende Blaetter, bevor der Laub-Shader laeuft "
                   "(Ueberzeichnung ist im dichten Wald der groesste Leistungsfresser). Kostet etwas CPU-Zeit ab 256 sichtbaren Baeumen eines Modells.");
        ImGui::Checkbox("Transparente Blaetter als Cutout laden", &rs.foliageBlendToCutout);
        helpMarker("Blatt-Materialien (Name enthaelt z.B. leaf, bush, tree, blatt) mit Transparenz-Mischen werden als Cutout geladen: "
                   "richtige Tiefe, kein Durchscheinen der Aeste, weniger Rechenzeit. Gilt nur fuer danach geladene Modelle.");
        ImGui::Separator();
        ImGui::Checkbox("Occlusion Culling (Gelaende)", &rs.occlusionCulling);
        helpMarker("Weit entfernte Objekte (ab 60 m), die hinter einem Bergruecken oder Huegel liegen, werden nicht gezeichnet. "
                   "Bewusst vorsichtig gerechnet: Es werden lieber zu wenige als zu viele Objekte weggelassen. "
                   "Die Anzahl steht im Profiler unter 'Verdeckt'.");
        ImGui::Checkbox("Backface Culling", &rs.backfaceCulling);
        helpMarker("Rueckseiten von Flaechen nicht zeichnen. Nur zum Fehlersuchen ausschalten (dann ist alles doppelseitig). "
                   "Doppelseitige transparente Teile (Glas) werden immer in zwei Durchgaengen gezeichnet: erst innen, dann aussen.");
        ImGui::Checkbox("Hinter dem Nebel nicht zeichnen", &rs.cullBeyondFog);
        helpMarker("Bei Sichtweite = Nebel-Ende: Alles, was weiter weg ist als das Nebel-Ende, ist ohnehin voll im Nebel und wird gar nicht erst gezeichnet. "
                   "Das aendert das Bild nicht, spart aber Draw-Calls und Dreiecke."); 
        ImGui::SliderFloat("Min. Objektgroesse", &rs.minObjectPixels, 0.0f, 16.0f, "%.1f px");
        helpMarker("Objekte, die kleiner als so viele Pixel erscheinen, werden uebersprungen.");
        ImGui::SliderFloat("LOD-Distanz", &rs.lodDistance, 0.0f, 1000.0f, rs.lodDistance <= 0.0f ? "aus" : "%.0f m");
        helpMarker("Modell-LOD: Bis zu dieser Entfernung wird das volle Mesh (Name_LOD_0) gezeichnet, dahinter die vereinfachte Stufe (Name_LOD_1) - \n"
                   "immer nur eine von beiden, bei allen Modellen. Teile ohne passendes Gegenstueck werden immer gezeichnet. "
                   "Schwellen (Name mit \"schwelle\"/\"sleeper\") verschwinden jenseits dieser Entfernung ganz. 0 = aus (immer LOD_0). "
                   "Wie viele Teile gerade weggelassen werden, steht im Profiler unter LOD.");
        drawLodBillboardList(ctx);

        sectionHeader("Darstellung");
        ImGui::Checkbox("Himmel", &rs.drawSky);
        ImGui::SameLine();
        ImGui::Checkbox("Wireframe", &rs.wireframe);
        ImGui::SameLine();
        ImGui::Checkbox("Szene", &ctx.drawScene);

        sectionHeader("Ausgabe");
        ImGui::Checkbox("VSync", &rs.vsync);
        ImGui::SameLine();
        ImGui::Checkbox("GPU-Profiling", &rs.profiling);
        ImGui::BeginDisabled(rs.vsync);
        ImGui::SliderInt("Max. FPS", &rs.maxFps, 0, 360, rs.maxFps <= 0 ? "unbegrenzt" : "%d");
        ImGui::EndDisabled();
    }

    // Szene: alles, was die Welt und den Blick darauf betrifft (frueher "Umgebung" + "Kamera")
    void tabScene(EditorContext& ctx) {
        Environment& env = ctx.renderer.env;

        if (section("Tageszeit", true)) {
            ImGui::SliderFloat("Uhrzeit", &ctx.hour, 0.0f, 24.0f, "%.2f h");
            const int hh = static_cast<int>(ctx.hour) % 24;
            const int mm = static_cast<int>((ctx.hour - std::floor(ctx.hour)) * 60.0f) % 60;
            ImGui::TextDisabled("%02d:%02d Uhr", hh, mm);
            ImGui::SliderFloat("Zeitraffer", &ctx.timeScale, 0.0f, 60.0f, ctx.timeScale <= 0.0f ? "Pause" : "%.1f min/s");
            ImGui::ProgressBar(env.nightFactor, ImVec2(-1.0f, 0.0f), "Nacht");
        }

        if (section("Kamera", true)) {
            double pos[3] = { ctx.camPos.x, ctx.camPos.y, ctx.camPos.z };
            if (ImGui::DragScalarN("Position", ImGuiDataType_Double, pos, 3, 0.1f)) ctx.camPos = glm::dvec3(pos[0], pos[1], pos[2]);
            ImGui::DragFloat("Geschwindigkeit", &ctx.camSpeed, 0.1f, 0.1f, 1000.0f, "%.1f m/s");
            ctx.camSpeed = std::max(ctx.camSpeed, 0.01f);
            ImGui::SliderFloat("Sichtfeld (FOV)", &ctx.fovDeg, 30.0f, 110.0f, "%.0f Grad");
            ImGui::Checkbox("Fuehrerstand-Kamera (C)", &ctx.cabCamera);
            ImGui::TextDisabled("Rechte Maustaste + WASD / QE, Shift = schneller");
        }

        if (section("Raster und Orientierung", true)) {
            ImGui::Checkbox("Raster bei Hoehe 0 anzeigen (G)", &showGrid);
            ImGui::BeginDisabled(!showGrid);
            ImGui::DragFloat("Rasterweite", &gridCell, 0.1f, 0.1f, 100.0f, "%.1f m");
            gridCell = std::max(gridCell, 0.1f);
            ImGui::TextDisabled("Linien alle %.4g m, kraeftiger alle %.4g m und %.4g m", gridCell, gridCell * 10.0f, gridCell * 100.0f);
            ImGui::EndDisabled();
            ImGui::TextDisabled("Rot = X-Achse, Blau = Z-Achse, Kreuzung = Weltursprung");
            const float bw = (ImGui::GetContentRegionAvail().x - ImGui::GetStyle().ItemSpacing.x) * 0.5f;
            if (ImGui::Button("Einrasten = Raster", ImVec2(bw, 0))) snapMove = gridCell;
            helpMarker("Setzt die Schrittweite fuer Gizmo / Platzieren (Menue Bearbeiten > Einrasten) auf die Rasterweite.");
            ImGui::SameLine();
            if (ImGui::Button("Kamera zum Ursprung", ImVec2(-1.0f, 0.0f))) ctx.camPos = glm::dvec3(0.0, 30.0, 0.0);
        }

        if (section("Nebel und Licht")) {
            ImGui::DragFloat("Nebel Start", &env.fogStart, 5.0f, 0.0f, 20000.0f, "%.0f m");
            ImGui::DragFloat("Sichtweite (Nebel Ende)", &env.fogEnd, 5.0f, 1.0f, 20000.0f, "%.0f m");
            env.fogStart = std::max(env.fogStart, 0.0f);
            env.fogEnd   = std::max(env.fogEnd, env.fogStart + 1.0f);
            helpMarker("Wird mit der Map gespeichert.");
            ImGui::Checkbox("Scheinwerfer an der Kamera", &ctx.headlight);
        }
    }

    // ------------------------------------------------------------------ Map
    static void mapRebuild(EditorContext& ctx) { ctx.mapScene.build(ctx.renderer, ctx.map, ctx.baseDir); ctx.renderer.markSceneDirty(); }

    static std::string mapsRoot(const EditorContext& ctx) { return ctx.baseDir + "maps/"; }
    static std::string currentMapName(const EditorContext& ctx) {
        return std::filesystem::path(ctx.mapPath).filename().string();
    }

    // Name -> Ordnername (nur Buchstaben, Ziffern, _ und -)
    static std::string sanitizeName(const char* in) {
        std::string out;
        for (const char* p = in; *p; ++p) {
            const char c = *p;
            const bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-';
            out += ok ? c : '_';
        }
        return out;
    }

    void refreshMaps(const EditorContext& ctx) {
        if (m_mapsScanned && ImGui::GetTime() - m_mapsScanTime < 2.0) return;
        namespace sfs = std::filesystem;
        m_maps.clear();
        std::error_code ec;
        for (sfs::directory_iterator it(mapsRoot(ctx), ec), end; !ec && it != end; it.increment(ec)) {
            std::error_code ec2;
            if (it->is_directory(ec2) && sfs::exists(it->path() / "map.json", ec2)) m_maps.push_back(it->path().filename().string());
        }
        std::sort(m_maps.begin(), m_maps.end());
        m_mapsScanned = true;
        m_mapsScanTime = ImGui::GetTime();
    }

    // Merkt sich die zuletzt benutzte Map fuer den naechsten Start (main.cpp liest maps/last.txt)
    void rememberMap(const EditorContext& ctx) {
        std::ofstream f(mapsRoot(ctx) + "last.txt", std::ios::trunc);
        if (f) f << currentMapName(ctx);
    }

    // ------------------------------------------------------------------ Speichern / Oeffnen
    static bool sameTrainCfg(const TrainConfig& a, const TrainConfig& b) {
        if (a.cars.size() != b.cars.size()) return false;
        for (size_t i = 0; i < a.cars.size(); ++i) {
            const CarConfig& x = a.cars[i];
            const CarConfig& y = b.cars[i];
            if (x.model != y.model || x.length != y.length || x.bogieSpacing != y.bogieSpacing || x.mass != y.mass || x.powered != y.powered)
                return false;
        }
        return a.couplingGap == b.couplingGap && a.maxTractiveForce == b.maxTractiveForce && a.maxPower == b.maxPower &&
               a.maxBrakeForce == b.maxBrakeForce && a.maxSpeed == b.maxSpeed && a.adhesion == b.adhesion;
    }

    bool computeDirty(const EditorContext& ctx) const {
        return m_serial != m_savedSerial || ctx.terrain.anyDirty() || ctx.map.name != m_savedName ||
               !sameTrainCfg(ctx.rail.train, m_savedTrain) || ctx.rail.trainTrack != m_savedTrainTrack ||
               ctx.rail.trainS != m_savedTrainS || ctx.renderer.env.fogStart != m_savedFogS || ctx.renderer.env.fogEnd != m_savedFogE;
    }

    void markSaved(const EditorContext& ctx) {
        m_savedSerial = m_serial;
        m_savedTrain = ctx.rail.train;
        m_savedTrainTrack = ctx.rail.trainTrack;
        m_savedTrainS = ctx.rail.trainS;
        m_savedName = ctx.map.name;
        m_savedFogS = ctx.renderer.env.fogStart;
        m_savedFogE = ctx.renderer.env.fogEnd;
        m_lastSaveTime = ImGui::GetTime();
        m_dirty = false;
    }

    // Map + Gleise + Gelaende der aktuellen Map speichern (nur geaenderte Chunks werden geschrieben)
    bool saveCurrent(EditorContext& ctx) {
        if (ctx.mapReadOnly) return false;
        ctx.map.timeOfDay = ctx.hour;
        ctx.map.fogStart = ctx.renderer.env.fogStart;
        ctx.map.fogEnd = ctx.renderer.env.fogEnd;
        bool ok = ctx.map.save(ctx.mapPath);
        ok = ctx.rail.save(ctx.mapPath) && ok;
        ok = ctx.terrain.save(ctx.mapPath + "/terrain") && ok;
        if (ok) markSaved(ctx);
        return ok;
    }

    void mapSave(EditorContext& ctx) {
        if (ctx.mapReadOnly) {
            m_mapStatus = "Schreibgeschuetzt: Datei ist beschaedigt, Speichern gesperrt.";
            return;
        }
        m_mapStatus = saveCurrent(ctx) ? "Gespeichert: " + ctx.mapPath : std::string("Speichern fehlgeschlagen!");
    }

    // Zustand, mit dem undoWatch() vergleicht (nach Oeffnen, Undo usw. neu setzen, damit keine falschen Eintraege entstehen)
    void resnapAll(EditorContext& ctx) {
        resnap(ctx.map);
        m_watchTrackIdx = -1;
        m_watchTrain = ctx.rail.train;
        m_watchTT = ctx.rail.trainTrack;
        m_watchTS = ctx.rail.trainS;
        m_watchName = ctx.map.name;
        m_watchFogS = ctx.renderer.env.fogStart;
        m_watchFogE = ctx.renderer.env.fogEnd;
    }

    // Oeffnet die Map im Ordner `dir`. saveFirst = die aktuelle Map vorher speichern.
    bool openMap(EditorContext& ctx, const std::string& dir, bool saveFirst) {
        if (saveFirst && !ctx.mapReadOnly) saveCurrent(ctx);
        if (!ctx.map.load(dir)) {
            m_mapStatus = "Oeffnen fehlgeschlagen: " + dir;
            return false;
        }
        ctx.mapPath = dir;
        ctx.mapReadOnly = false;
        ctx.renderer.setLodConfigDir(dir);      // LOD-Einstellungen gehoeren zur Map
        ctx.renderer.loadLodBillboards();
        ctx.hour = ctx.map.timeOfDay;
        if (ctx.map.fogEnd > 0.0f) {   // gespeicherte Sicht/Nebel und Start-Kamera der Map uebernehmen
            if (ctx.map.fogStart >= 0.0f) ctx.renderer.env.fogStart = ctx.map.fogStart;
            ctx.renderer.env.fogEnd = ctx.map.fogEnd;
        }
        if (ctx.map.hasCamera) {
            ctx.camPos = ctx.map.camPos;
            ctx.camYaw = ctx.map.camYaw;
            ctx.camPitch = ctx.map.camPitch;
        }
        if (!ctx.rail.load(dir)) {
            ctx.mapReadOnly = true;
            m_mapStatus = "rail.json ist beschaedigt - Map ist schreibgeschuetzt.";
        } else {
            m_mapStatus = "Geladen: " + dir;
        }
        ctx.railScene.invalidate();
        ctx.train.reset(ctx.rail);

        ctx.terrain.configure(ctx.map.chunkSize);
        ctx.terrain.open(dir + "/terrain");
        ctx.terrain.stream(ctx.camPos, ctx.map.loadRadius, ctx.map.unloadRadius, true);

        mapSelected = -1;
        trackSel = -1;
        pointSel = -1;
        m_undo.clear();
        m_redo.clear();
        m_serial = 0;
        m_savedSerial = 0;
        m_stroke.clear();

        ctx.map.stream(ctx.camPos, mapSelected, true);   // Chunks um die Kamera laden
        mapRebuild(ctx);
        rememberMap(ctx);
        resnapAll(ctx);
        markSaved(ctx);
        return true;
    }

    void mapReload(EditorContext& ctx) { openMap(ctx, ctx.mapPath, false); }

    void newMap(EditorContext& ctx, const std::string& name) {
        namespace sfs = std::filesystem;
        const std::string dir = mapsRoot(ctx) + name;
        std::error_code ec;
        if (sfs::exists(sfs::path(dir) / "map.json", ec)) { m_mapStatus = "Map existiert schon: " + name; return; }
        if (!ctx.mapReadOnly) saveCurrent(ctx);

        MapData fresh;
        fresh.name = name;
        fresh.timeOfDay = ctx.hour;
        RailWorld emptyRail;
        if (!fresh.save(dir) || !emptyRail.save(dir)) { m_mapStatus = "Anlegen fehlgeschlagen: " + dir; return; }
        m_mapsScanned = false;
        openMap(ctx, dir, false);
    }

    // Kopiert den ganzen Ordner (auch die gerade nicht geladenen Chunks) und schreibt dann den aktuellen Stand hinein
    void saveAs(EditorContext& ctx, const std::string& name) {
        namespace sfs = std::filesystem;
        if (ctx.mapReadOnly) { m_mapStatus = "Schreibgeschuetzt: Speichern unter gesperrt."; return; }
        const std::string dir = mapsRoot(ctx) + name;
        std::error_code ec;
        if (sfs::exists(dir, ec)) { m_mapStatus = "Ordner existiert schon: " + name; return; }

        sfs::copy(ctx.mapPath, dir, sfs::copy_options::recursive, ec);
        if (ec) { m_mapStatus = "Kopieren fehlgeschlagen: " + ec.message(); return; }

        ctx.map.name = name;
        ctx.map.timeOfDay = ctx.hour;
        ctx.map.fogStart = ctx.renderer.env.fogStart;
        ctx.map.fogEnd = ctx.renderer.env.fogEnd;
        bool ok = ctx.map.save(dir);   // anderer Ordner -> schreibt alle geladenen Chunks
        ok = ctx.rail.save(dir) && ok;
        ok = ctx.terrain.save(dir + "/terrain") && ok;
        if (!ok) { m_mapStatus = "Speichern unter fehlgeschlagen!"; return; }
        ctx.mapPath = dir;
        ctx.renderer.setLodConfigDir(dir);      // die Kopie enthaelt lod_billboards.txt bereits
        m_mapsScanned = false;
        rememberMap(ctx);
        markSaved(ctx);
        m_mapStatus = "Gespeichert unter: " + dir;
    }

    void drawDialogs(EditorContext& ctx) {
        if (m_openPopup) { ImGui::OpenPopup("Map-Name"); m_openPopup = false; }
        if (!ImGui::BeginPopupModal("Map-Name", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) return;

        const float fs = ImGui::GetFontSize();
        ImGui::TextUnformatted(m_popupMode == 0 ? "Name der neuen Map:" : "Speichern unter (neuer Name):");
        if (ImGui::IsWindowAppearing()) ImGui::SetKeyboardFocusHere();
        ImGui::SetNextItemWidth(fs * 18.0f);
        bool ok = ImGui::InputText("##mapname", m_nameBuf, sizeof(m_nameBuf), ImGuiInputTextFlags_EnterReturnsTrue);
        ImGui::TextDisabled("Erlaubt: Buchstaben, Ziffern, _ und -");
        if (ImGui::Button("OK", ImVec2(fs * 6.0f, 0))) ok = true;
        ImGui::SameLine();
        const bool cancel = ImGui::Button("Abbrechen", ImVec2(fs * 6.0f, 0));

        if (ok) {
            const std::string n = sanitizeName(m_nameBuf);
            if (n.empty()) {
                m_mapStatus = "Bitte einen Namen eingeben.";
            } else {
                if (m_popupMode == 0) newMap(ctx, n); else saveAs(ctx, n);
                ImGui::CloseCurrentPopup();
            }
        }
        if (cancel) ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }

    void drawQuitDialog(EditorContext& ctx) {
        if (m_openQuitPopup) { ImGui::OpenPopup("Beenden?"); m_openQuitPopup = false; }
        if (!ImGui::BeginPopupModal("Beenden?", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) return;
        ImGui::TextUnformatted("Es gibt ungespeicherte Aenderungen.");
        ImGui::BeginDisabled(ctx.mapReadOnly);
        if (ImGui::Button("Speichern und beenden")) {
            if (saveCurrent(ctx)) { quitConfirmed = true; ImGui::CloseCurrentPopup(); }
            else m_mapStatus = "Speichern fehlgeschlagen!";
        }
        ImGui::EndDisabled();
        ImGui::SameLine();
        if (ImGui::Button("Verwerfen und beenden")) {
            discardOnQuit = true;
            quitConfirmed = true;
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if (ImGui::Button("Abbrechen")) {
            quitRequested = false;
            m_quitDialog = false;
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }

    // ------------------------------------------------------------------ Auswahl
    static void clearSel(MapData& map) { for (MapObject& o : map.objects) o.selected = false; }
    static int firstSelected(const MapData& map) {
        for (size_t i = 0; i < map.objects.size(); ++i)
            if (map.objects[i].selected) return static_cast<int>(i);
        return -1;
    }
    static int selectedCount(const MapData& map) {
        int n = 0;
        for (const MapObject& o : map.objects) if (o.selected) ++n;
        return n;
    }
    // Ausgangszustand der ausgewaehlten Objekte merken (Vergleichsbasis fuer Undo)
    void resnap(const MapData& map) {
        m_watch.clear();
        for (const MapObject& o : map.objects) if (o.selected) m_watch.push_back(o);
    }
    void selectOnly(MapData& map, int idx) {
        clearSel(map);
        if (idx >= 0 && idx < static_cast<int>(map.objects.size())) { map.objects[idx].selected = true; mapSelected = idx; }
        else mapSelected = -1;
        resnap(map);
    }
    void selectAll(MapData& map) {
        for (MapObject& o : map.objects) o.selected = true;
        mapSelected = map.objects.empty() ? -1 : 0;
        resnap(map);
    }

    // ------------------------------------------------------------------ Undo / Redo
    // Befehle beziehen sich auf stabile Objekt-IDs (nicht auf Indizes), damit das Chunk-Streaming nichts durcheinanderbringt.
    // Aenderungen an Objekten/Gleisen/Zug/Einstellungen werden automatisch erkannt: undoWatch() vergleicht jeden Frame, sobald
    // gerade nichts mehr gezogen/getippt wird, den aktuellen Zustand mit dem davor. Gelaende-Striche legt der Pinsel selbst an.
    struct UndoCmd {
        enum Type { ObjModify, ObjAdd, ObjDelete, TrackModify, TrackAdd, TrackDelete, TerrainStroke, TrainCfg, Settings };
        Type type = ObjModify;
        std::vector<std::pair<MapObject, MapObject>> mods;   // ObjModify: (vorher, nachher) je Objekt
        std::vector<MapObject> objs;                         // ObjAdd / ObjDelete
        int   trackIndex = -1;
        Track trackBefore, trackAfter;
        HeightSnapshot hBefore, hAfter;                      // TerrainStroke
        TrainConfig trainBefore, trainAfter;                 // TrainCfg
        int ttBefore = -1, ttAfter = -1;
        double tsBefore = 0.0, tsAfter = 0.0;
        std::string nameBefore, nameAfter;                   // Settings
        float fogSBefore = 0, fogEBefore = 0, fogSAfter = 0, fogEAfter = 0;
    };

    static bool sameObject(const MapObject& a, const MapObject& b) {
        return a.model == b.model && a.position == b.position && a.rotation == b.rotation && a.scale == b.scale;
    }
    static bool sameTrack(const Track& a, const Track& b) {
        return a.name == b.name && a.model == b.model && a.pieceLength == b.pieceLength && a.railModel == b.railModel &&
               a.sleeperModel == b.sleeperModel && a.railGauge == b.railGauge && a.sleeperSpacing == b.sleeperSpacing &&
               a.ballast == b.ballast && a.ballastWidth == b.ballastWidth && a.lineType == b.lineType && a.points == b.points && a.banks == b.banks;
    }

    void pushUndo(UndoCmd c) {
        if (c.type == UndoCmd::TerrainStroke) m_ovDirty = true;   // 2D-Karte neu berechnen
        m_redo.clear();
        m_undo.push_back(std::move(c));
        if (m_undo.size() > 200) m_undo.erase(m_undo.begin());
        ++m_serial;
    }

    void undoWatch(EditorContext& ctx) {
        MapData& map = ctx.map;
        const bool busy = ImGui::IsAnyItemActive() || anyGizmoUsing() || mapDragActive;

        // Hauptauswahl und Auswahl-Flags in Einklang halten (main.cpp / Streaming setzen nur den Index)
        if (mapSelected >= static_cast<int>(map.objects.size())) mapSelected = -1;
        if (mapSelected >= 0) map.objects[mapSelected].selected = true;
        else mapSelected = firstSelected(map);

        if (!busy) {
            std::vector<const MapObject*> cur;
            for (const MapObject& o : map.objects) if (o.selected) cur.push_back(&o);

            bool same = (cur.size() == m_watch.size());
            std::vector<std::pair<MapObject, MapObject>> mods;
            if (same) {
                std::unordered_map<uint32_t, const MapObject*> before;
                for (const MapObject& w : m_watch) before.emplace(w.id, &w);
                for (const MapObject* c : cur) {
                    const auto it = before.find(c->id);
                    if (it == before.end()) { same = false; break; }
                    if (!sameObject(*c, *it->second)) mods.emplace_back(*it->second, *c);
                }
            }
            if (!same) {
                resnap(map);   // Auswahl hat sich anders als durch uns geaendert (z.B. Chunk entladen): neue Basis
            } else if (!mods.empty()) {
                UndoCmd c;
                c.type = UndoCmd::ObjModify;
                c.mods = std::move(mods);
                pushUndo(std::move(c));
                resnap(map);
            }
        }

        if (trackSel >= 0 && trackSel < static_cast<int>(ctx.rail.tracks.size())) {
            const Track& cur = ctx.rail.tracks[trackSel];
            if (m_watchTrackIdx != trackSel) {
                m_watchTrack = cur;
                m_watchTrackIdx = trackSel;
            } else if (!busy && !sameTrack(cur, m_watchTrack)) {
                if (m_autoFit && m_watchTrack.points != cur.points) { m_autoFitPending = true; m_autoFitTrack = trackSel; }
                UndoCmd c;
                c.type = UndoCmd::TrackModify;
                c.trackIndex = trackSel;
                c.trackBefore = m_watchTrack;
                c.trackAfter = cur;
                pushUndo(std::move(c));
                m_watchTrack = cur;
            }
        } else {
            m_watchTrackIdx = -1;
        }

        if (!busy) {
            if (!sameTrainCfg(ctx.rail.train, m_watchTrain) || ctx.rail.trainTrack != m_watchTT || ctx.rail.trainS != m_watchTS) {
                UndoCmd c;
                c.type = UndoCmd::TrainCfg;
                c.trainBefore = m_watchTrain;
                c.trainAfter = ctx.rail.train;
                c.ttBefore = m_watchTT;
                c.ttAfter = ctx.rail.trainTrack;
                c.tsBefore = m_watchTS;
                c.tsAfter = ctx.rail.trainS;
                pushUndo(std::move(c));
                m_watchTrain = ctx.rail.train;
                m_watchTT = ctx.rail.trainTrack;
                m_watchTS = ctx.rail.trainS;
            }
            if (map.name != m_watchName || ctx.renderer.env.fogStart != m_watchFogS || ctx.renderer.env.fogEnd != m_watchFogE) {
                UndoCmd c;
                c.type = UndoCmd::Settings;
                c.nameBefore = m_watchName;
                c.nameAfter = map.name;
                c.fogSBefore = m_watchFogS;
                c.fogEBefore = m_watchFogE;
                c.fogSAfter = ctx.renderer.env.fogStart;
                c.fogEAfter = ctx.renderer.env.fogEnd;
                pushUndo(std::move(c));
                m_watchName = map.name;
                m_watchFogS = ctx.renderer.env.fogStart;
                m_watchFogE = ctx.renderer.env.fogEnd;
            }
        }
    }

    void eraseTrack(EditorContext& ctx, int idx) {
        RailWorld& rail = ctx.rail;
        const int oldTrain = rail.trainTrack;
        rail.tracks.erase(rail.tracks.begin() + idx);
        if (rail.trainTrack == idx) rail.trainTrack = -1;
        else if (rail.trainTrack > idx) --rail.trainTrack;
        trackSel = -1;
        pointSel = -1;
        rail.touch();
        if (rail.trainTrack != oldTrain) ctx.train.reset(rail);
    }

    void insertTrack(EditorContext& ctx, int idx, Track t) {
        RailWorld& rail = ctx.rail;
        const int oldTrain = rail.trainTrack;
        idx = std::clamp(idx, 0, static_cast<int>(rail.tracks.size()));
        rail.tracks.insert(rail.tracks.begin() + idx, std::move(t));
        if (rail.trainTrack >= idx) ++rail.trainTrack;
        trackSel = idx;
        pointSel = -1;
        rail.touch();
        if (rail.trainTrack != oldTrain) ctx.train.reset(rail);
    }

    // Rueckgabe false = nicht ausfuehrbar (z.B. Objekt liegt in einem entladenen Chunk)
    bool applyCmd(EditorContext& ctx, const UndoCmd& c, bool undoing) {
        MapData& map = ctx.map;
        RailWorld& rail = ctx.rail;
        bool ok = true;

        switch (c.type) {
        case UndoCmd::ObjModify: {
            std::unordered_map<uint32_t, int> idx;
            for (size_t i = 0; i < map.objects.size(); ++i) idx.emplace(map.objects[i].id, static_cast<int>(i));
            int done = 0;
            for (const auto& pr : c.mods) {
                const MapObject& src = undoing ? pr.first : pr.second;
                const auto it = idx.find(src.id);
                if (it == idx.end()) continue;
                const bool sel = map.objects[it->second].selected;
                map.objects[it->second] = src;
                map.objects[it->second].selected = sel;
                ++done;
            }
            if (!done) { ok = false; break; }
            mapRebuild(ctx);
            break;
        }
        case UndoCmd::ObjAdd:
        case UndoCmd::ObjDelete: {
            // Add rueckgaengig = entfernen, Delete rueckgaengig = wieder einfuegen
            const bool remove = (c.type == UndoCmd::ObjAdd) == undoing;
            if (remove) {
                std::unordered_set<uint32_t> ids;
                for (const MapObject& o : c.objs) ids.insert(o.id);
                const size_t before = map.objects.size();
                map.objects.erase(std::remove_if(map.objects.begin(), map.objects.end(),
                                                 [&](const MapObject& o) { return ids.count(o.id) != 0; }),
                                  map.objects.end());
                if (map.objects.size() == before) { ok = false; break; }
                mapSelected = firstSelected(map);
            } else {
                clearSel(map);
                for (const MapObject& o : c.objs) {
                    MapObject n = o;
                    n.selected = true;
                    mapSelected = map.addObject(n);   // behaelt die alte id
                }
            }
            mapRebuild(ctx);
            break;
        }
        case UndoCmd::TrackModify: {
            if (c.trackIndex < 0 || c.trackIndex >= static_cast<int>(rail.tracks.size())) { ok = false; break; }
            rail.tracks[c.trackIndex] = undoing ? c.trackBefore : c.trackAfter;
            rail.touch(c.trackIndex);
            trackSel = c.trackIndex;
            pointSel = -1;
            break;
        }
        case UndoCmd::TrackAdd:
        case UndoCmd::TrackDelete: {
            const bool remove = (c.type == UndoCmd::TrackAdd) == undoing;
            const Track& t = (c.type == UndoCmd::TrackAdd) ? c.trackAfter : c.trackBefore;
            if (remove) {
                if (c.trackIndex < 0 || c.trackIndex >= static_cast<int>(rail.tracks.size())) { ok = false; break; }
                eraseTrack(ctx, c.trackIndex);
            } else {
                insertTrack(ctx, c.trackIndex, t);
            }
            break;
        }
        case UndoCmd::TerrainStroke:
            ctx.terrain.applyHeights(undoing ? c.hBefore : c.hAfter);
            break;
        case UndoCmd::TrainCfg:
            rail.train = undoing ? c.trainBefore : c.trainAfter;
            rail.trainTrack = undoing ? c.ttBefore : c.ttAfter;
            rail.trainS = undoing ? c.tsBefore : c.tsAfter;
            ctx.train.reset(rail);
            break;
        case UndoCmd::Settings:
            map.name = undoing ? c.nameBefore : c.nameAfter;
            ctx.renderer.env.fogStart = undoing ? c.fogSBefore : c.fogSAfter;
            ctx.renderer.env.fogEnd = undoing ? c.fogEBefore : c.fogEAfter;
            break;
        }

        resnapAll(ctx);
        ++m_serial;
        return ok;
    }

    void undo(EditorContext& ctx) {
        if (m_undo.empty()) return;
        UndoCmd c = std::move(m_undo.back());
        m_undo.pop_back();
        if (applyCmd(ctx, c, true)) m_redo.push_back(std::move(c));
        else m_mapStatus = "Rueckgaengig nicht moeglich (Objekt ist gerade nicht geladen).";
    }

    void redo(EditorContext& ctx) {
        if (m_redo.empty()) return;
        UndoCmd c = std::move(m_redo.back());
        m_redo.pop_back();
        if (applyCmd(ctx, c, false)) m_undo.push_back(std::move(c));
        else m_mapStatus = "Wiederholen nicht moeglich (Objekt ist gerade nicht geladen).";
    }

    // ------------------------------------------------------------------ Objekt-Werkzeuge
    // Fuegt Objekte hinzu (neue ids), waehlt sie aus und legt EINEN Undo-Eintrag an
    void addObjectsRec(EditorContext& ctx, std::vector<MapObject> list) {
        if (list.empty()) return;
        MapData& map = ctx.map;
        clearSel(map);
        UndoCmd c;
        c.type = UndoCmd::ObjAdd;
        for (MapObject& o : list) {
            o.id = 0;
            o.selected = true;
            const int idx = map.addObject(o);
            mapSelected = idx;
            c.objs.push_back(map.objects[idx]);
        }
        pushUndo(std::move(c));
        resnap(map);
        mapRebuild(ctx);
    }

    void addObjectRec(EditorContext& ctx, MapObject o) {
        std::vector<MapObject> v;
        v.push_back(std::move(o));
        addObjectsRec(ctx, std::move(v));
    }

    void deleteSelection(EditorContext& ctx) {
        MapData& map = ctx.map;
        UndoCmd c;
        c.type = UndoCmd::ObjDelete;
        for (const MapObject& o : map.objects) if (o.selected) c.objs.push_back(o);
        if (c.objs.empty()) return;
        map.objects.erase(std::remove_if(map.objects.begin(), map.objects.end(), [](const MapObject& o) { return o.selected; }),
                          map.objects.end());
        pushUndo(std::move(c));
        mapSelected = -1;
        resnap(map);
        mapRebuild(ctx);
    }

    void duplicateSelection(EditorContext& ctx) {
        std::vector<MapObject> v;
        for (const MapObject& o : ctx.map.objects) if (o.selected) v.push_back(o);
        addObjectsRec(ctx, std::move(v));   // die Kopien werden ausgewaehlt, die Originale nicht mehr
    }

    void copySelection(EditorContext& ctx) {
        MapData& map = ctx.map;
        const int p = (mapSelected >= 0 && mapSelected < static_cast<int>(map.objects.size()) && map.objects[mapSelected].selected)
                          ? mapSelected : firstSelected(map);
        if (p < 0) return;
        m_clip.clear();
        const glm::dvec3 origin = map.objects[p].position;
        for (const MapObject& o : map.objects) {
            if (!o.selected) continue;
            MapObject c = o;
            c.position -= origin;   // relativ zum Hauptobjekt merken
            m_clip.push_back(c);
        }
        m_mapStatus = std::to_string(m_clip.size()) + " Objekt(e) kopiert";
    }

    void pasteClipboard(EditorContext& ctx) {
        if (m_clip.empty()) return;
        const glm::dvec3 base = snapPoint(placementPoint(ctx));
        std::vector<MapObject> v = m_clip;
        for (MapObject& o : v) o.position += base;
        addObjectsRec(ctx, std::move(v));
    }

    // ------------------------------------------------------------------ Gleis-Werkzeuge
    void addTrackRec(EditorContext& ctx, Track t) {
        t.rebuild();
        const int idx = static_cast<int>(ctx.rail.tracks.size());
        UndoCmd c;
        c.type = UndoCmd::TrackAdd;
        c.trackIndex = idx;
        c.trackAfter = t;
        pushUndo(std::move(c));
        ctx.rail.tracks.push_back(std::move(t));
        trackSel = idx;
        pointSel = -1;
        ctx.rail.touch();
        m_watchTrackIdx = -1;
    }

    void deleteTrack(EditorContext& ctx) {
        if (trackSel < 0 || trackSel >= static_cast<int>(ctx.rail.tracks.size())) return;
        UndoCmd c;
        c.type = UndoCmd::TrackDelete;
        c.trackIndex = trackSel;
        c.trackBefore = ctx.rail.tracks[trackSel];
        pushUndo(std::move(c));
        eraseTrack(ctx, trackSel);
        m_watchTrackIdx = -1;
    }

    void newTrack(EditorContext& ctx) {
        Track t;
        t.name = "Gleis " + std::to_string(ctx.rail.tracks.size() + 1);
        t.model = m_defaultTrackModel;
        t.railModel = m_defaultRailModel;
        t.sleeperModel = m_defaultSleeperModel;
        const glm::dvec3 a = snapPoint(placementPoint(ctx));
        // waagerechte Blickrichtung der Kamera (-dritte Zeile der Drehmatrix)
        glm::vec3 f = -glm::vec3(ctx.viewRotation[0][2], ctx.viewRotation[1][2], ctx.viewRotation[2][2]);
        f.y = 0.0f;
        f = glm::length(f) > 1e-3f ? glm::normalize(f) : glm::vec3(0.0f, 0.0f, 1.0f);
        t.points = { a, a + glm::dvec3(f) * 20.0 };
        addTrackRec(ctx, std::move(t));
        pointSel = 1;
    }

    void deleteSelectedPoint(EditorContext& ctx) {
        if (trackSel < 0 || trackSel >= static_cast<int>(ctx.rail.tracks.size())) return;
        Track& tr = ctx.rail.tracks[trackSel];
        if (pointSel < 0 || pointSel >= static_cast<int>(tr.points.size())) return;
        tr.erasePoint(pointSel);   // undoWatch legt den Undo-Eintrag an
        pointSel = std::min(pointSel, static_cast<int>(tr.points.size()) - 1);
        ctx.rail.touch(trackSel);
    }

    void insertPointNear(EditorContext& ctx, bool after) {
        Track& tr = ctx.rail.tracks[trackSel];
        const int i = pointSel, n = static_cast<int>(tr.points.size());
        const int j = after ? i + 1 : i - 1;   // Nachbar in der Richtung
        glm::dvec3 np;
        if (j >= 0 && j < n) {
            np = (tr.points[i] + tr.points[j]) * 0.5;
        } else {
            const int k = after ? i - 1 : i + 1;   // am Ende: entlang der letzten Strecke verlaengern
            np = (k >= 0 && k < n) ? tr.points[i] + (tr.points[i] - tr.points[k]) : tr.points[i] + glm::dvec3(0.0, 0.0, 10.0);
        }
        const int at = after ? i + 1 : i;
        tr.insertPoint(at, np, tr.bank(i));
        pointSel = at;
        ctx.rail.touch(trackSel);
    }

    // Erster/letzter Punkt eines Gleises: an ein nahes Ende eines anderen Gleises einrasten (damit sie verbunden sind)
    bool snapEndpoint(EditorContext& ctx, int ti, int pi, double maxDist = 3.0) {
        if (ti < 0 || ti >= static_cast<int>(ctx.rail.tracks.size())) return false;
        Track& tr = ctx.rail.tracks[ti];
        if (pi < 0 || pi >= static_cast<int>(tr.points.size())) return false;
        if (pi != 0 && pi != static_cast<int>(tr.points.size()) - 1) return false;
        glm::dvec3 best(0.0);
        double bestD = maxDist;
        for (int oi = 0; oi < static_cast<int>(ctx.rail.tracks.size()); ++oi) {
            const Track& o = ctx.rail.tracks[oi];
            if (o.points.empty()) continue;
            for (int e = 0; e < 2; ++e) {
                if (oi == ti && ((e == 0) == (pi == 0))) continue;   // nicht an sich selbst
                const glm::dvec3& q = (e == 0) ? o.points.front() : o.points.back();
                const double d = glm::length(q - tr.points[pi]);
                if (d < bestD) { bestD = d; best = q; }
            }
        }
        if (bestD >= maxDist) return false;
        tr.points[pi] = best;
        ctx.rail.touch(ti);
        return true;
    }

    // Objekte im gleichen Abstand entlang des gewaehlten Gleises setzen (Masten, Zaeune, Schotter ...). Ein Undo-Schritt.
    void placeAlongTrack(EditorContext& ctx) {
        if (trackSel < 0 || trackSel >= static_cast<int>(ctx.rail.tracks.size())) return;
        const Track& tr = ctx.rail.tracks[trackSel];
        if (!tr.valid() || m_alongModel.empty()) { m_mapStatus = "Gleis oder Modell fehlt."; return; }

        const double spacing = std::max(0.5, static_cast<double>(m_alongSpacing));
        const double len = tr.length();
        std::vector<MapObject> made;
        for (double sv = std::max(0.0, static_cast<double>(m_alongStart)); sv <= len + 1e-6; sv += spacing) {
            glm::dvec3 p, f, up;
            tr.sample(sv, p, f, &up);
            const glm::dvec3 right = glm::normalize(glm::cross(f, up));   // rechte Seite in Fahrtrichtung
            const double yaw = glm::degrees(std::atan2(f.x, f.z));
            for (int side = (m_alongBoth ? -1 : 1); side <= 1; side += 2) {
                const double sgn = m_alongBoth ? static_cast<double>(side) : (m_alongRight ? 1.0 : -1.0);
                MapObject o;
                o.model = m_alongModel;
                o.position = p + right * (sgn * static_cast<double>(m_alongOffset)) + up * static_cast<double>(m_alongHeight);
                if (m_alongToTerrain) {
                    double gy;
                    if (ctx.terrain.heightAt(o.position.x, o.position.z, gy)) o.position.y = gy + m_alongHeight;
                }
                o.rotation = glm::vec3(0.0f, static_cast<float>(yaw) + m_alongYaw + (sgn < 0.0 ? 180.0f : 0.0f), 0.0f);
                made.push_back(std::move(o));
                if (!m_alongBoth) break;
            }
        }
        const size_t n = made.size();
        if (n > 20000) { m_mapStatus = "Zu viele Objekte (" + std::to_string(n) + ") - Abstand vergroessern."; return; }
        addObjectsRec(ctx, std::move(made));
        m_mapStatus = std::to_string(n) + " Objekte entlang des Gleises gesetzt";
    }

    void commitStroke(EditorContext& ctx) {
        if (m_stroke.empty()) return;
        UndoCmd c;
        c.type = UndoCmd::TerrainStroke;
        c.hBefore = std::move(m_stroke);
        c.hAfter = ctx.terrain.snapshotOf(c.hBefore);
        pushUndo(std::move(c));
        m_stroke.clear();
    }

    // ------------------------------------------------------------------ Hilfstypen (Vegetation / Gleiskorridor)
    struct VegEntry {
        std::string model;
        float weight   = 1.0f;     // relativer Anteil beim Streuen
        float scaleMin = 0.8f, scaleMax = 1.3f;
    };

    // Schneller Test "liegt (x/z) naeher als `clear` an einem Gleis?" (Raster ueber den Polylinien-Segmenten)
    struct SegGrid {
        double cell = 8.0, clear = 0.0;
        std::vector<std::pair<glm::dvec2, glm::dvec2>> segs;
        std::unordered_map<uint64_t, std::vector<int>> cells;

        static uint64_t key(int64_t cx, int64_t cz) {
            return (static_cast<uint64_t>(cx) << 32) ^ (static_cast<uint64_t>(cz) & 0xffffffffull);
        }
        static double distSeg2(const glm::dvec2& p, const glm::dvec2& a, const glm::dvec2& b) {
            const glm::dvec2 ab = b - a;
            const double l2 = glm::dot(ab, ab);
            double t = l2 > 1e-12 ? glm::dot(p - a, ab) / l2 : 0.0;
            t = std::clamp(t, 0.0, 1.0);
            const glm::dvec2 d = p - (a + ab * t);
            return glm::dot(d, d);
        }
        void add(const glm::dvec2& a, const glm::dvec2& b) {
            const double len = glm::length(b - a);
            const int parts = std::max(1, static_cast<int>(std::ceil(len / (cell * 2.0))));
            for (int k = 0; k < parts; ++k) {   // lange Segmente zerlegen, damit die Rasterzellen-Zahl klein bleibt
                const glm::dvec2 p0 = a + (b - a) * (static_cast<double>(k) / parts);
                const glm::dvec2 p1 = a + (b - a) * (static_cast<double>(k + 1) / parts);
                const int idx = static_cast<int>(segs.size());
                segs.emplace_back(p0, p1);
                const int64_t x0 = static_cast<int64_t>(std::floor((std::min(p0.x, p1.x) - clear) / cell));
                const int64_t x1 = static_cast<int64_t>(std::floor((std::max(p0.x, p1.x) + clear) / cell));
                const int64_t z0 = static_cast<int64_t>(std::floor((std::min(p0.y, p1.y) - clear) / cell));
                const int64_t z1 = static_cast<int64_t>(std::floor((std::max(p0.y, p1.y) + clear) / cell));
                for (int64_t cx = x0; cx <= x1; ++cx)
                    for (int64_t cz = z0; cz <= z1; ++cz) cells[key(cx, cz)].push_back(idx);
            }
        }
        bool near(double x, double z) const {
            const auto it = cells.find(key(static_cast<int64_t>(std::floor(x / cell)), static_cast<int64_t>(std::floor(z / cell))));
            if (it == cells.end()) return false;
            const glm::dvec2 p(x, z);
            const double c2 = clear * clear;
            for (int idx : it->second)
                if (distSeg2(p, segs[idx].first, segs[idx].second) <= c2) return true;
            return false;
        }
    };

    // Polylinien der Gleise ins Raster. onlyTrack >= 0 = nur dieses Gleis. center/reach: nur Segmente in der Naehe (reach <= 0 = alle)
    void gridAddTracks(EditorContext& ctx, SegGrid& g, int onlyTrack, const glm::dvec3* center, double reach) const {
        for (int ti = 0; ti < static_cast<int>(ctx.rail.tracks.size()); ++ti) {
            if (onlyTrack >= 0 && ti != onlyTrack) continue;
            const Track& tr = ctx.rail.tracks[ti];
            if (!tr.valid()) continue;
            const std::vector<glm::dvec3>& poly = tr.polyline();
            for (size_t i = 1; i < poly.size(); ++i) {
                if (center && reach > 0.0) {
                    const double dx = poly[i].x - center->x, dz = poly[i].z - center->z;
                    if (dx * dx + dz * dz > reach * reach) continue;
                }
                g.add(glm::dvec2(poly[i - 1].x, poly[i - 1].z), glm::dvec2(poly[i].x, poly[i].z));
            }
        }
    }

    // ------------------------------------------------------------------ Gleis-Snapping
    // Naechstes Fangziel um den Mauszeiger (Pixel): Gleisende (Vorrang), sonst Kontrollpunkt eines ANDEREN Gleises.
    // kind: 0 = Gleisende, 1 = Kontrollpunkt
    bool findSnapTarget(EditorContext& ctx, const ImVec2& mouse, glm::dvec3& out, int& kind) {
        const ImGuiIO& io = ImGui::GetIO();
        if (io.DisplaySize.x < 1.0f || io.DisplaySize.y < 1.0f) return false;
        const glm::mat4 vp = projectionFor(ctx) * ctx.viewRotation;
        const float maxD2 = m_snapPixels * m_snapPixels;
        float best = 1.0e30f;
        bool found = false;
        for (int ti = 0; ti < static_cast<int>(ctx.rail.tracks.size()); ++ti) {
            if (ti == trackSel) continue;
            const Track& tr = ctx.rail.tracks[ti];
            const int n = static_cast<int>(tr.points.size());
            for (int i = 0; i < n; ++i) {
                const bool isEnd = (i == 0 || i == n - 1);
                if (!isEnd && !m_snapPoints) continue;
                ImVec2 c;
                if (!projectPoint(vp, ctx.camPos, tr.points[i], io.DisplaySize, c)) continue;
                const float dx = c.x - mouse.x, dy = c.y - mouse.y;
                const float d2 = dx * dx + dy * dy;
                if (d2 > maxD2) continue;
                const float score = isEnd ? d2 * 0.25f : d2;   // Enden bevorzugen
                if (score < best) { best = score; out = tr.points[i]; kind = isEnd ? 0 : 1; found = true; }
            }
        }
        return found;
    }

    // Naechstes Ende eines ANDEREN Gleises (3D, in Metern) fuer Punkt pi von Gleis ti
    bool nearestForeignEnd(EditorContext& ctx, int ti, int pi, double maxDist, glm::dvec3& q) const {
        if (ti < 0 || ti >= static_cast<int>(ctx.rail.tracks.size())) return false;
        const Track& tr = ctx.rail.tracks[ti];
        if (pi < 0 || pi >= static_cast<int>(tr.points.size())) return false;
        double bestD = maxDist;
        bool found = false;
        for (int oi = 0; oi < static_cast<int>(ctx.rail.tracks.size()); ++oi) {
            if (oi == ti) continue;
            const Track& o = ctx.rail.tracks[oi];
            if (o.points.empty()) continue;
            for (int e = 0; e < 2; ++e) {
                const glm::dvec3& c = (e == 0) ? o.points.front() : o.points.back();
                const double d = glm::length(c - tr.points[pi]);
                if (d < bestD) { bestD = d; q = c; found = true; }
            }
        }
        return found;
    }

    // Zielpunkt fuer Strg+Klick: Strahl -> Gelaende/Ebene, Raster, Fang an Gleisenden/-punkten, Tangenten-Fang.
    // kind: -1 = frei, 0 = Gleisende, 1 = Kontrollpunkt, 2 = Verlaengerung der Gleisrichtung
    bool trackPointCandidate(EditorContext& ctx, const ImVec2& mouse, glm::dvec3& hit, int& kind) {
        kind = -1;
        if (!ctx.mouseRay) return false;
        const glm::dvec3 dir = ctx.mouseRay(mouse.x, mouse.y);

        bool have = false;
        hit = glm::dvec3(0.0);
        if (m_trackToTerrain && ctx.terrain.chunkCount() > 0 && ctx.terrain.raycast(ctx.camPos, dir, 5000.0, hit)) {
            hit.y += static_cast<double>(m_trackHeightOffset);
            have = true;
        }

        const bool haveTrack = trackSel >= 0 && trackSel < static_cast<int>(ctx.rail.tracks.size());
        if (!have) {
            // Hoehe: wie der gewaehlte (sonst letzte) Punkt des Gleises, sonst Bodenhoehe 0
            double planeY = 0.0;
            if (haveTrack) {
                const Track& tr = ctx.rail.tracks[trackSel];
                if (pointSel >= 0 && pointSel < static_cast<int>(tr.points.size())) planeY = tr.points[pointSel].y;
                else if (!tr.points.empty()) planeY = tr.points.back().y;
            }
            hit = ctx.camPos + dir * 30.0;   // Ersatz, wenn der Strahl die Ebene nicht trifft
            if (std::abs(dir.y) > 1e-6) {
                const double t = (planeY - ctx.camPos.y) / dir.y;
                if (t > 0.0 && t < 5000.0) hit = ctx.camPos + dir * t;
            }
        }
        hit = snapPoint(hit);
        if (!m_trackSnap) return true;

        glm::dvec3 st(0.0);
        int k = -1;
        if (findSnapTarget(ctx, mouse, st, k)) {   // Gleisende / Kontrollpunkt (exakt, inkl. Hoehe)
            hit = st;
            kind = k;
            return true;
        }

        if (m_snapTangent && haveTrack) {          // Gerade fortsetzen
            const Track& tr = ctx.rail.tracks[trackSel];
            const int n = static_cast<int>(tr.points.size());
            if (tr.valid() && n >= 2 && (pointSel < 0 || pointSel == n - 1)) {
                glm::dvec3 p, f;
                tr.sample(tr.length(), p, f);
                glm::dvec2 d(f.x, f.z);
                const double dl = glm::length(d);
                if (dl > 1e-6) {
                    d /= dl;
                    const glm::dvec2 last(tr.points.back().x, tr.points.back().z);
                    const glm::dvec2 v = glm::dvec2(hit.x, hit.z) - last;
                    const double vl = glm::length(v);
                    if (vl > 2.0 && glm::dot(v, d) / vl > std::cos(glm::radians(static_cast<double>(m_snapAngle)))) {
                        const glm::dvec2 q = last + d * glm::dot(v, d);
                        hit.x = q.x;
                        hit.z = q.y;
                        double gy;
                        if (m_trackToTerrain && ctx.terrain.heightAt(hit.x, hit.z, gy)) hit.y = gy + static_cast<double>(m_trackHeightOffset);
                        kind = 2;
                    }
                }
            }
        }
        return true;
    }

    // Vorschau: Fangring am Mauszeiger (Strg gedrueckt) bzw. beim Ziehen eines Endpunkts
    void drawTrackSnapPreview(EditorContext& ctx) {
        if (!m_trackSnap || m_switchPlaceMode) return;
        const ImGuiIO& io = ImGui::GetIO();
        if (io.DisplaySize.x < 1.0f || io.DisplaySize.y < 1.0f) return;
        const glm::mat4 vp = projectionFor(ctx) * ctx.viewRotation;
        ImDrawList* dl = ImGui::GetBackgroundDrawList();

        if (m_axisActive >= 0) {   // Gizmo zieht gerade einen Gleispunkt
            if (trackSel < 0 || trackSel >= static_cast<int>(ctx.rail.tracks.size())) return;
            const Track& tr = ctx.rail.tracks[trackSel];
            const int n = static_cast<int>(tr.points.size());
            if (pointSel < 0 || pointSel >= n || (pointSel != 0 && pointSel != n - 1)) return;
            glm::dvec3 q;
            if (!nearestForeignEnd(ctx, trackSel, pointSel, static_cast<double>(m_snapDist), q)) return;
            ImVec2 a, b;
            if (projectPoint(vp, ctx.camPos, q, io.DisplaySize, b)) {
                dl->AddCircle(b, 11.0f, IM_COL32(74, 222, 128, 255), 24, 2.5f);
                if (projectPoint(vp, ctx.camPos, tr.points[pointSel], io.DisplaySize, a)) dl->AddLine(a, b, IM_COL32(74, 222, 128, 200), 2.0f);
            }
            return;
        }

        if (!io.KeyCtrl || io.WantCaptureMouse || ImGui::IsMouseDown(ImGuiMouseButton_Right)) return;
        glm::dvec3 hit;
        int kind;
        if (!trackPointCandidate(ctx, io.MousePos, hit, kind)) return;
        ImVec2 c;
        if (!projectPoint(vp, ctx.camPos, hit, io.DisplaySize, c)) return;

        if (kind < 0) { dl->AddCircleFilled(c, 3.5f, IM_COL32(230, 230, 230, 200)); return; }
        const ImU32 col = kind == 0 ? IM_COL32(74, 222, 128, 255) : kind == 1 ? IM_COL32(34, 211, 238, 255) : IM_COL32(251, 146, 60, 255);
        const char* label = kind == 0 ? "Gleisende" : kind == 1 ? "Gleispunkt" : "Gerade fortsetzen";
        if (kind == 2 && trackSel >= 0 && trackSel < static_cast<int>(ctx.rail.tracks.size()) && !ctx.rail.tracks[trackSel].points.empty()) {
            ImVec2 a;
            if (projectPoint(vp, ctx.camPos, ctx.rail.tracks[trackSel].points.back(), io.DisplaySize, a)) dl->AddLine(a, c, col, 2.0f);
        }
        dl->AddCircle(c, 11.0f, col, 24, 2.5f);
        dl->AddText(ImVec2(c.x + 16.0f, c.y + 10.0f), col, label);
    }

    // Alle Gleisenden, die naeher als die Fangdistanz an einem fremden Gleisende liegen, exakt darauf ziehen
    void joinTrackEnds(EditorContext& ctx) {
        RailWorld& rail = ctx.rail;
        const int n = static_cast<int>(rail.tracks.size());
        const std::vector<Track> before = rail.tracks;
        std::vector<char> changed(static_cast<size_t>(n), 0);
        int moved = 0;
        for (int ti = 0; ti < n; ++ti) {
            Track& tr = rail.tracks[ti];
            if (tr.points.size() < 2) continue;
            for (int e = 0; e < 2; ++e) {
                const int pi = (e == 0) ? 0 : static_cast<int>(tr.points.size()) - 1;
                glm::dvec3 q;
                if (!nearestForeignEnd(ctx, ti, pi, static_cast<double>(m_snapDist), q)) continue;
                if (glm::length(q - tr.points[pi]) < 1.0e-6) continue;   // schon exakt verbunden
                tr.points[pi] = q;
                changed[ti] = 1;
                ++moved;
            }
        }
        for (int ti = 0; ti < n; ++ti) {
            if (!changed[ti]) continue;
            UndoCmd c;
            c.type = UndoCmd::TrackModify;
            c.trackIndex = ti;
            c.trackBefore = before[ti];
            c.trackAfter = rail.tracks[ti];
            pushUndo(std::move(c));
            rail.touch(ti);
        }
        m_watchTrackIdx = -1;   // undoWatch neu aufsetzen (keine doppelten Eintraege)
        char buf[96];
        if (moved) std::snprintf(buf, sizeof(buf), "%d Gleisende(n) verbunden.", moved);
        else std::snprintf(buf, sizeof(buf), "Keine losen Gleisenden in %.1f m Naehe.", static_cast<double>(m_snapDist));
        m_mapStatus = buf;
    }

    // ------------------------------------------------------------------ Hoehenprofil des Gleises
    // Glaettet die Kontrollpunkt-Hoehen und begrenzt die Steigung (Grenze = "Warnung ueber Steigung"). Erster/letzter Punkt fest.
    void smoothTrackProfile(EditorContext& ctx) {
        if (trackSel < 0 || trackSel >= static_cast<int>(ctx.rail.tracks.size())) return;
        Track& tr = ctx.rail.tracks[trackSel];
        const int n = static_cast<int>(tr.points.size());
        if (n < 3) { m_mapStatus = "Hoehenprofil: mindestens 3 Punkte noetig."; return; }

        std::vector<double> s(static_cast<size_t>(n), 0.0), y(static_cast<size_t>(n));
        for (int i = 0; i < n; ++i) {
            y[i] = tr.points[i].y;
            if (i > 0) {
                const double dx = tr.points[i].x - tr.points[i - 1].x, dz = tr.points[i].z - tr.points[i - 1].z;
                s[i] = s[i - 1] + std::max(std::sqrt(dx * dx + dz * dz), 0.01);
            }
        }
        auto maxGrade = [&](const std::vector<double>& h) {
            double g = 0.0;
            for (int i = 0; i + 1 < n; ++i) g = std::max(g, std::abs(h[i + 1] - h[i]) / (s[i + 1] - s[i]));
            return g;
        };
        const double gBefore = maxGrade(y);
        const double g = std::max(static_cast<double>(m_maxGradeLimitPct), 0.1) / 100.0;

        for (int pass = 0; pass < m_profPasses; ++pass) {   // zur Linie zwischen den Nachbarn hinziehen
            std::vector<double> t = y;
            for (int i = 1; i < n - 1; ++i) {
                const double a = s[i] - s[i - 1], b = s[i + 1] - s[i];
                const double avg = (y[i - 1] * b + y[i + 1] * a) / (a + b);
                t[i] = y[i] + (avg - y[i]) * 0.5;
            }
            y.swap(t);
        }
        for (int it = 0; it < 300; ++it) {                   // Steigung begrenzen (vor- und rueckwaerts)
            bool ch = false;
            for (int i = 0; i + 1 < n - 1; ++i) {
                const double m = g * (s[i + 1] - s[i]);
                const double lo = y[i] - m, hi = y[i] + m;
                if (y[i + 1] > hi) { y[i + 1] = hi; ch = true; }
                else if (y[i + 1] < lo) { y[i + 1] = lo; ch = true; }
            }
            for (int i = n - 1; i > 1; --i) {
                const double m = g * (s[i] - s[i - 1]);
                const double lo = y[i] - m, hi = y[i] + m;
                if (y[i - 1] > hi) { y[i - 1] = hi; ch = true; }
                else if (y[i - 1] < lo) { y[i - 1] = lo; ch = true; }
            }
            if (!ch) break;
        }
        for (int i = 1; i < n - 1; ++i) tr.points[i].y = y[i];   // undoWatch legt den Undo-Eintrag an
        ctx.rail.touch(trackSel);

        char buf[160];
        const double gAfter = maxGrade(y);
        std::snprintf(buf, sizeof(buf), "Hoehenprofil: max. Steigung %.1f %% -> %.1f %%%s", gBefore * 100.0, gAfter * 100.0,
                      gAfter > g + 1e-4 ? " (Grenze nicht erreichbar: Endpunkte zu verschieden hoch)" : "");
        m_mapStatus = buf;
    }

    // ------------------------------------------------------------------ Vegetations-Brush
    float rnd(float a, float b) {
        if (b <= a) return a;
        return std::uniform_real_distribution<float>(a, b)(m_rng);
    }

    std::unordered_set<std::string> vegModelSet() const {
        std::unordered_set<std::string> s;
        for (const VegEntry& e : m_vegList) if (!e.model.empty()) s.insert(e.model);
        return s;
    }

    const VegEntry* pickVeg(float total) {
        float r = rnd(0.0f, total);
        const VegEntry* last = nullptr;
        for (const VegEntry& e : m_vegList) {
            if (e.model.empty() || e.weight <= 0.0f) continue;
            last = &e;
            r -= e.weight;
            if (r <= 0.0f) return &e;
        }
        return last;
    }

    // Ein "Stempel": Zufallspunkte in der Kreisscheibe, Regeln pruefen, Objekte anlegen (Undo kommt erst beim Loslassen)
    void vegScatter(EditorContext& ctx) {
        float total = 0.0f;
        for (const VegEntry& e : m_vegList) if (!e.model.empty() && e.weight > 0.0f) total += e.weight;
        if (total <= 0.0f) { m_mapStatus = "Vegetation: Modell-Liste ist leer (Bereich 'Modelle')."; return; }
        if (m_vegAdded.size() >= 50000) { m_mapStatus = "Vegetation: Strichgrenze (50000 Objekte) erreicht - Maus loslassen."; return; }

        MapData& map = ctx.map;
        const double R = static_cast<double>(m_vegRadius);
        const double minD = std::max(0.0, static_cast<double>(m_vegMinDist));
        const double reach = R + minD;
        const std::unordered_set<std::string> vm = vegModelSet();

        std::vector<glm::dvec2> taken;   // vorhandene Vegetation in Reichweite (Mindestabstand)
        for (const MapObject& o : map.objects) {
            if (!vm.count(o.model)) continue;
            const double dx = o.position.x - m_brushPos.x, dz = o.position.z - m_brushPos.z;
            if (dx * dx + dz * dz <= reach * reach) taken.emplace_back(o.position.x, o.position.z);
        }

        SegGrid corridor;
        corridor.clear = static_cast<double>(m_vegTrackClear);
        corridor.cell  = std::max(8.0, corridor.clear * 1.5);
        if (m_vegAvoidTrack) gridAddTracks(ctx, corridor, -1, &m_brushPos, reach + corridor.clear + 20.0);

        const bool haveTerrain = ctx.terrain.chunkCount() > 0;
        // Dichte = Zielwert fuer die Flaeche: Vegetation, die schon im Kreis steht, zaehlt mit, es wird nur aufgefuellt.
        // Mehrmaliges Ueberfahren derselben Stelle fuegt deshalb nichts mehr hinzu.
        const int target = static_cast<int>(std::lround(static_cast<double>(m_vegDensity) * 3.14159265358979 * R * R / 100.0));
        int existing = 0;
        for (const glm::dvec2& q : taken) {
            const double dx = q.x - m_brushPos.x, dz = q.y - m_brushPos.z;
            if (dx * dx + dz * dz <= R * R) ++existing;
        }
        const int missing = std::min(target - existing, 400);
        if (missing <= 0) return;
        const int attempts = std::min(missing * 4 + 8, 1600);   // Versuche (Mindestabstand/Regeln lehnen manche Punkte ab)
        int placed = 0;
        for (int k = 0; k < attempts && placed < missing; ++k) {
            const double rr = R * std::sqrt(static_cast<double>(rnd(0.0f, 1.0f)));
            const double aa = 6.283185307179586 * static_cast<double>(rnd(0.0f, 1.0f));
            glm::dvec3 p(m_brushPos.x + std::cos(aa) * rr, m_brushPos.y, m_brushPos.z + std::sin(aa) * rr);

            glm::vec3 nrm(0.0f, 1.0f, 0.0f);
            if (haveTerrain) {
                double gy;
                if (!ctx.terrain.heightAt(p.x, p.z, gy)) continue;
                p.y = gy;
                if (terrainNormalAt(ctx, p.x, p.z, nrm) &&
                    glm::degrees(std::acos(std::clamp(nrm.y, -1.0f, 1.0f))) > m_vegMaxSlope) continue;   // zu steil
            }
            if (m_vegAvoidTrack && corridor.near(p.x, p.z)) continue;

            bool blocked = false;
            for (const glm::dvec2& q : taken) {
                const double dx = q.x - p.x, dz = q.y - p.z;
                if (dx * dx + dz * dz < minD * minD) { blocked = true; break; }
            }
            if (blocked) continue;

            const VegEntry* e = pickVeg(total);
            if (!e) break;
            MapObject o;
            o.model = e->model;
            o.position = p;
            glm::vec3 rot(0.0f, m_vegRandYaw ? rnd(0.0f, 360.0f) : 0.0f, 0.0f);
            if (m_vegAlignTerrain && haveTerrain) rot = tiltToNormal(rot, nrm);
            else if (m_vegTiltMax > 0.0f) { rot.x = rnd(-m_vegTiltMax, m_vegTiltMax); rot.z = rnd(-m_vegTiltMax, m_vegTiltMax); }
            o.rotation = rot;
            o.scale = std::max(rnd(e->scaleMin, e->scaleMax), 0.001f);
            o.id = 0;
            o.selected = false;
            const int idx = map.addObject(o);
            m_vegAdded.push_back(map.objects[idx]);
            taken.emplace_back(p.x, p.z);
            ++placed;
        }
        if (placed) mapRebuild(ctx);
    }

    // Radieren: entfernt Objekte aus der Modell-Liste im Kreis
    void vegErase(EditorContext& ctx) {
        const std::unordered_set<std::string> vm = vegModelSet();
        if (vm.empty()) return;
        const double R2 = static_cast<double>(m_vegRadius) * static_cast<double>(m_vegRadius);
        std::unordered_set<uint32_t> ids;
        for (const MapObject& o : ctx.map.objects) {
            if (!vm.count(o.model)) continue;
            const double dx = o.position.x - m_brushPos.x, dz = o.position.z - m_brushPos.z;
            if (dx * dx + dz * dz <= R2) { ids.insert(o.id); m_vegRemoved.push_back(o); }
        }
        if (ids.empty()) return;
        ctx.map.objects.erase(std::remove_if(ctx.map.objects.begin(), ctx.map.objects.end(),
                                             [&](const MapObject& o) { return ids.count(o.id) != 0; }),
                              ctx.map.objects.end());
        mapSelected = -1;
        mapRebuild(ctx);
    }

    // Linksklick halten: streut (oder radiert mit Strg bzw. im Modus "Radieren"). Beim Loslassen EIN Undo-Schritt.
    void handleVegetationBrush(EditorContext& ctx) {
        const ImGuiIO& io = ImGui::GetIO();
        const bool over = io.WantCaptureMouse || ImGui::IsMouseDown(ImGuiMouseButton_Right);

        m_brushHit = false;
        if (!over && ctx.mouseRay) {
            const glm::dvec3 dir = ctx.mouseRay(io.MousePos.x, io.MousePos.y);
            glm::dvec3 hit;
            if (ctx.terrain.chunkCount() > 0 && ctx.terrain.raycast(ctx.camPos, dir, 5000.0, hit)) {
                m_brushPos = hit;
                m_brushHit = true;
            } else if (std::abs(dir.y) > 1e-6) {   // noch kein Gelaende: Ebene auf Hoehe 0
                const double t = -ctx.camPos.y / dir.y;
                if (t > 0.0 && t < 5000.0) { m_brushPos = ctx.camPos + dir * t; m_brushHit = true; }
            }
        }

        const bool down = ImGui::IsMouseDown(ImGuiMouseButton_Left) && !over;
        if (down && m_brushHit) {
            bool first = false;
            if (!m_vegPainting) {
                m_vegPainting = true;
                first = true;
                m_vegAdded.clear();
                m_vegRemoved.clear();
                clearSel(ctx.map);   // Auswahl loesen (Indizes aendern sich beim Hinzufuegen/Entfernen)
                mapSelected = -1;
                resnap(ctx.map);
            }
            const double moved = first ? 0.0 : glm::length(m_brushPos - m_vegLastPos);
            if (first || moved >= static_cast<double>(m_vegRadius) * 0.25) {   // nur beim Klick und bei Bewegung, nicht beim Stehen
                m_vegLastPos = m_brushPos;
                const bool erase = (m_vegMode == 1) != io.KeyCtrl;
                if (erase) vegErase(ctx); else vegScatter(ctx);
            }
        } else if (m_vegPainting) {
            m_vegPainting = false;
            commitVegStroke(ctx);
        }
    }

    void commitVegStroke(EditorContext& ctx) {
        (void)ctx;
        if (!m_vegAdded.empty()) {
            UndoCmd c;
            c.type = UndoCmd::ObjAdd;
            c.objs = std::move(m_vegAdded);
            pushUndo(std::move(c));
        }
        if (!m_vegRemoved.empty()) {
            UndoCmd c;
            c.type = UndoCmd::ObjDelete;
            c.objs = std::move(m_vegRemoved);
            pushUndo(std::move(c));
        }
        m_vegAdded.clear();
        m_vegRemoved.clear();
    }

    // Vegetation (Modelle der Liste) wieder auf die Gelaendehoehe setzen, z.B. nach dem Anpassen des Gelaendes. Ein Undo-Schritt.
    void regroundVegetation(EditorContext& ctx) {
        const std::unordered_set<std::string> vm = vegModelSet();
        if (vm.empty() || ctx.terrain.chunkCount() == 0) { m_mapStatus = "Vegetation: keine Modelle in der Liste oder kein Gelaende."; return; }
        UndoCmd c;
        c.type = UndoCmd::ObjModify;
        for (MapObject& o : ctx.map.objects) {
            if (!vm.count(o.model)) continue;
            double gy;
            if (!ctx.terrain.heightAt(o.position.x, o.position.z, gy) || std::abs(gy - o.position.y) < 0.01) continue;
            const MapObject before = o;
            o.position.y = gy;
            c.mods.emplace_back(before, o);
        }
        if (c.mods.empty()) { m_mapStatus = "Vegetation sitzt schon auf dem Gelaende."; return; }
        const size_t n = c.mods.size();
        pushUndo(std::move(c));
        resnap(ctx.map);
        mapRebuild(ctx);
        m_mapStatus = std::to_string(n) + " Objekte aufs Gelaende gesetzt";
    }

    // Vegetation (Modelle der Liste) im Freiraum um das Gleis entfernen. Ein Undo-Schritt.
    void clearVegetationAlongTrack(EditorContext& ctx, bool all) {
        const std::unordered_set<std::string> vm = vegModelSet();
        if (vm.empty()) { m_mapStatus = "Vegetation: Modell-Liste ist leer."; return; }
        const int only = all ? -1 : trackSel;
        if (!all && (trackSel < 0 || trackSel >= static_cast<int>(ctx.rail.tracks.size()))) return;
        SegGrid g;
        g.clear = static_cast<double>(m_vegTrackClear);
        g.cell  = std::max(8.0, g.clear * 1.5);
        gridAddTracks(ctx, g, only, nullptr, 0.0);

        UndoCmd c;
        c.type = UndoCmd::ObjDelete;
        std::unordered_set<uint32_t> ids;
        for (const MapObject& o : ctx.map.objects) {
            if (!vm.count(o.model) || !g.near(o.position.x, o.position.z)) continue;
            ids.insert(o.id);
            c.objs.push_back(o);
        }
        if (ids.empty()) { m_mapStatus = "Keine Vegetation im Freiraum."; return; }
        ctx.map.objects.erase(std::remove_if(ctx.map.objects.begin(), ctx.map.objects.end(),
                                             [&](const MapObject& o) { return ids.count(o.id) != 0; }),
                              ctx.map.objects.end());
        const size_t n = c.objs.size();
        pushUndo(std::move(c));
        mapSelected = firstSelected(ctx.map);
        resnap(ctx.map);
        mapRebuild(ctx);
        m_mapStatus = std::to_string(n) + " Objekte im Freiraum entfernt";
    }

    // Inhalt des Gelaende-Tabs, wenn das Werkzeug "Vegetation" gewaehlt ist
    void tabVegetation(EditorContext& ctx) {
        if (!m_glbScanned) scanModels(ctx.baseDir);

        sectionHeader("Vegetation-Brush");
        ImGui::TextDisabled("Linksklick im Bild streut. Strg = Gegenteil (Streuen <-> Radieren).");
        ImGui::RadioButton("Streuen", &m_vegMode, 0);
        ImGui::SameLine();
        ImGui::RadioButton("Radieren", &m_vegMode, 1);
        ImGui::DragFloat("Radius", &m_vegRadius, 0.5f, 1.0f, 300.0f, "%.0f m");
        if (m_vegMode == 0) {
            ImGui::DragFloat("Dichte", &m_vegDensity, 0.1f, 0.1f, 60.0f, "%.1f je 100 m2");
            helpMarker("Zielwert je 100 m2. Vegetation, die schon im Pinselkreis steht (Modelle aus der Liste), zaehlt mit - es wird nur "
                       "aufgefuellt. Mehrmals ueber dieselbe Stelle zu fahren aendert die Dichte nicht. Der Mindestabstand kann die "
                       "erreichbare Dichte begrenzen."); 
            ImGui::DragFloat("Mindestabstand", &m_vegMinDist, 0.05f, 0.0f, 50.0f, "%.2f m");
        } else {
            ImGui::TextDisabled("Entfernt nur Modelle aus der Liste unten.");
        }
        if (!m_vegAdded.empty() || !m_vegRemoved.empty())
            ImGui::TextDisabled("Strich: +%zu / -%zu", m_vegAdded.size(), m_vegRemoved.size());

        if (section("Modelle", true)) {
            const float fs = ImGui::GetFontSize();
            modelCombo("Modell##veg", m_vegPick);
            ImGui::BeginDisabled(m_vegPick.empty());
            if (ImGui::Button("Zur Liste hinzufuegen", ImVec2(-1.0f, 0.0f))) {
                bool exists = false;
                for (const VegEntry& e : m_vegList) if (e.model == m_vegPick) exists = true;
                if (!exists) { VegEntry e; e.model = m_vegPick; m_vegList.push_back(std::move(e)); }
            }
            ImGui::EndDisabled();
            if (m_vegList.empty()) ImGui::TextDisabled("Liste leer: Baum-/Strauchmodelle (.glb) hinzufuegen.");
            int removeIdx = -1;
            if (ImGui::BeginChild("##veglist", ImVec2(0, fs * 11.0f), true)) {
                for (int i = 0; i < static_cast<int>(m_vegList.size()); ++i) {
                    VegEntry& e = m_vegList[i];
                    ImGui::PushID(i);
                    ImGui::TextUnformatted(e.model.c_str());
                    ImGui::DragFloat("Anteil", &e.weight, 0.05f, 0.0f, 100.0f, "%.2f");
                    ImGui::DragFloatRange2("Groesse", &e.scaleMin, &e.scaleMax, 0.01f, 0.05f, 20.0f, "min %.2f", "max %.2f");
                    if (ImGui::SmallButton("Entfernen")) removeIdx = i;
                    ImGui::Separator();
                    ImGui::PopID();
                }
            }
            ImGui::EndChild();
            if (removeIdx >= 0) m_vegList.erase(m_vegList.begin() + removeIdx);
            helpMarker("Anteil = relative Haeufigkeit beim Streuen. Groesse = zufaellige Skalierung je Objekt (gleichmaessig).");
        }

        if (section("Zufall", true)) {
            ImGui::Checkbox("Zufaellige Drehung (Y)", &m_vegRandYaw);
            ImGui::DragFloat("Zufaellige Kippung", &m_vegTiltMax, 0.1f, 0.0f, 30.0f, "max %.1f Grad");
            helpMarker("Kleine zufaellige Neigung um X und Z. Wird ignoriert, wenn 'An Gelaende neigen' an ist.");
            ImGui::Checkbox("An Gelaende neigen", &m_vegAlignTerrain);
        }

        if (section("Regeln")) {
            ImGui::DragFloat("Max. Hangneigung", &m_vegMaxSlope, 0.5f, 1.0f, 90.0f, "%.0f Grad");
            helpMarker("Steilere Stellen bleiben frei.");
            ImGui::Checkbox("Abstand zum Gleis halten", &m_vegAvoidTrack);
            if (m_vegAvoidTrack) ImGui::DragFloat("Freiraum", &m_vegTrackClear, 0.1f, 0.5f, 50.0f, "%.1f m");
            if (ctx.terrain.chunkCount() == 0) ImGui::TextDisabled("Ohne Gelaende wird auf Hoehe des Mauspunkts gestreut.");
        }

        if (section("Anpassen")) {
            ImGui::BeginDisabled(ctx.terrain.chunkCount() == 0);
            if (ImGui::Button("Vegetation aufs Gelaende setzen", ImVec2(-1.0f, 0.0f))) regroundVegetation(ctx);
            ImGui::EndDisabled();
            helpMarker("Setzt alle Objekte mit Modellen aus der Liste auf die aktuelle Gelaendehoehe (nach Gelaende-Aenderungen).");
            ImGui::BeginDisabled(trackSel < 0);
            if (ImGui::Button("Gleis-Freiraum raeumen (gewaehltes Gleis)", ImVec2(-1.0f, 0.0f))) clearVegetationAlongTrack(ctx, false);
            ImGui::EndDisabled();
            if (ImGui::Button("Gleis-Freiraum raeumen (alle Gleise)", ImVec2(-1.0f, 0.0f))) clearVegetationAlongTrack(ctx, true);
        }
    }

    // ------------------------------------------------------------------ Messen / Pfad / Pruefung / Karte / Parallelgleis
    struct CheckIssue {
        int         kind = 0;          // 0 Radius, 1 Steigung, 2 unter Gelaende, 3 loses Gleisende, 4 Objekt im Lichtraum
        int         track = -1;
        uint32_t    objId = 0;
        glm::dvec3  pos = glm::dvec3(0.0);
        std::string text;
    };

    // Punkt unter dem Mauszeiger auf dem Gelaende (sonst Ebene y = 0). false, wenn die Maus ueber der UI liegt.
    bool pickGround(EditorContext& ctx, glm::dvec3& hit) {
        const ImGuiIO& io = ImGui::GetIO();
        if (io.WantCaptureMouse || ImGui::IsMouseDown(ImGuiMouseButton_Right) || !ctx.mouseRay) return false;
        const glm::dvec3 dir = ctx.mouseRay(io.MousePos.x, io.MousePos.y);
        if (ctx.terrain.chunkCount() > 0 && ctx.terrain.raycast(ctx.camPos, dir, 5000.0, hit)) return true;
        if (std::abs(dir.y) > 1e-6) {
            const double t = -ctx.camPos.y / dir.y;
            if (t > 0.0 && t < 5000.0) { hit = ctx.camPos + dir * t; return true; }
        }
        return false;
    }

    static std::string measureText(const glm::dvec3& a, const glm::dvec3& b) {
        const double dx = b.x - a.x, dz = b.z - a.z, dh = b.y - a.y;
        const double hor = std::sqrt(dx * dx + dz * dz);
        const double d3 = std::sqrt(hor * hor + dh * dh);
        char buf[160];
        std::snprintf(buf, sizeof(buf), "%.1f m (waagerecht %.1f m), Hoehe %+.1f m, Steigung %.1f %%", d3, hor, dh, hor > 0.01 ? dh / hor * 100.0 : 0.0);
        return buf;
    }

    // Messen: zwei Klicks, ein dritter Klick beginnt neu
    void handleMeasure(EditorContext& ctx) {
        m_brushHit = false;
        m_measHoverOk = false;
        glm::dvec3 hit;
        if (!pickGround(ctx, hit)) return;
        m_measHover = hit;
        m_measHoverOk = true;
        if (ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
            if (m_measCount >= 2) m_measCount = 0;
            if (m_measCount == 0) m_measA = hit; else m_measB = hit;
            ++m_measCount;
        }
    }

    void tabMeasure(EditorContext& ctx) {
        (void)ctx;
        sectionHeader("Messen");
        ImGui::TextDisabled("Linksklick im Bild setzt Punkt A, dann Punkt B. Ein weiterer Klick beginnt neu.");
        if (m_measCount >= 2) {
            const std::string t = measureText(m_measA, m_measB);
            ImGui::TextWrapped("%s", t.c_str());
            const double hor = std::sqrt((m_measB.x - m_measA.x) * (m_measB.x - m_measA.x) + (m_measB.z - m_measA.z) * (m_measB.z - m_measA.z));
            if (hor > 0.01) ImGui::TextDisabled("Neigungswinkel %.2f Grad", glm::degrees(std::atan((m_measB.y - m_measA.y) / hor)));
        } else {
            ImGui::TextDisabled(m_measCount == 1 ? "Punkt A gesetzt - Punkt B anklicken." : "Noch kein Punkt gesetzt.");
        }
        if (ImGui::Button("Zuruecksetzen", ImVec2(-1.0f, 0.0f))) m_measCount = 0;
    }

    // Pfad: Klicks setzen Punkte, daraus werden Objekte im gleichen Abstand (Zaeune, Strassenstuecke, Mauern ...)
    void handlePath(EditorContext& ctx) {
        m_brushHit = false;
        m_pathHoverOk = false;
        glm::dvec3 hit;
        if (!pickGround(ctx, hit)) return;
        m_pathHover = hit;
        m_pathHoverOk = true;
        if (ImGui::IsMouseClicked(ImGuiMouseButton_Left)) m_pathPts.push_back(hit);
    }

    // Pfad mit optionaler Glaettung (Chaikin) und Schliessen
    std::vector<glm::dvec3> pathPolyline() const {
        std::vector<glm::dvec3> p = m_pathPts;
        if (p.size() < 2) return p;
        if (m_pathClosed && p.size() >= 3) p.push_back(p.front());
        if (m_pathSmooth && p.size() >= 3) {
            for (int it = 0; it < 3; ++it) {
                std::vector<glm::dvec3> q;
                q.push_back(p.front());
                for (size_t i = 0; i + 1 < p.size(); ++i) {
                    q.push_back(p[i] * 0.75 + p[i + 1] * 0.25);
                    q.push_back(p[i] * 0.25 + p[i + 1] * 0.75);
                }
                q.push_back(p.back());
                p.swap(q);
            }
        }
        return p;
    }

    void placePath(EditorContext& ctx) {
        if (m_pathModel.empty()) { m_mapStatus = "Pfad: Objekt waehlen."; return; }
        const std::vector<glm::dvec3> poly = pathPolyline();
        if (poly.size() < 2) { m_mapStatus = "Pfad: mindestens 2 Punkte noetig."; return; }
        const double spacing = std::max(0.25, static_cast<double>(m_pathSpacing));
        std::vector<MapObject> made;
        double next = 0.0, acc = 0.0;
        for (size_t i = 1; i < poly.size(); ++i) {
            const glm::dvec3 a = poly[i - 1], b = poly[i];
            glm::dvec3 d = b - a;
            d.y = 0.0;
            const double len = glm::length(d);
            if (len < 1e-6) continue;
            const glm::dvec3 dir = d / len;
            const glm::dvec3 right(-dir.z, 0.0, dir.x);
            const double yaw = glm::degrees(std::atan2(dir.x, dir.z));
            while (next <= acc + len + 1e-9) {
                const double t = std::clamp(next - acc, 0.0, len);
                glm::dvec3 p = a + dir * t;
                p.y = a.y + (b.y - a.y) * (t / len);
                for (int side = (m_pathBoth ? -1 : 1); side <= 1; side += 2) {
                    const double sgn = static_cast<double>(side);
                    MapObject o;
                    o.model = m_pathModel;
                    const double jit = m_pathJitter > 0.0f ? static_cast<double>(rnd(-m_pathJitter, m_pathJitter)) : 0.0;
                    o.position = p + right * (sgn * static_cast<double>(m_pathOffset) + jit);
                    if (m_pathToTerrain) {
                        double gy;
                        if (ctx.terrain.heightAt(o.position.x, o.position.z, gy)) o.position.y = gy;
                    }
                    o.rotation = glm::vec3(0.0f, static_cast<float>(yaw) + m_pathYaw + (sgn < 0.0 ? 180.0f : 0.0f), 0.0f);
                    o.scale = std::max(m_pathScale, 0.001f);
                    made.push_back(std::move(o));
                    if (!m_pathBoth) break;
                }
                next += spacing;
                if (made.size() > 20000) break;
            }
            if (made.size() > 20000) break;
            acc += len;
        }
        const size_t n = made.size();
        if (n > 20000) { m_mapStatus = "Pfad: zu viele Objekte - Abstand vergroessern."; return; }
        if (n == 0) return;
        addObjectsRec(ctx, std::move(made));
        m_mapStatus = std::to_string(n) + " Objekte entlang des Pfads gesetzt";
    }

    void tabPath(EditorContext& ctx) {
        if (!m_glbScanned) scanModels(ctx.baseDir);
        sectionHeader("Pfad-Objekte");
        ImGui::TextDisabled("Linksklick im Bild setzt Pfadpunkte (%zu).", m_pathPts.size());
        modelCombo("Objekt##path", m_pathModel);
        ImGui::DragFloat("Abstand", &m_pathSpacing, 0.1f, 0.25f, 200.0f, "%.2f m");
        helpMarker("Stuecklaenge bei Strassen- oder Zaunelementen: so gross waehlen wie das Modell lang ist.");
        ImGui::DragFloat("Seitenabstand", &m_pathOffset, 0.05f, -50.0f, 50.0f, "%.2f m");
        ImGui::DragFloat("Drehung", &m_pathYaw, 1.0f, -180.0f, 180.0f, "%.0f Grad");
        ImGui::DragFloat("Groesse", &m_pathScale, 0.01f, 0.05f, 20.0f, "%.2f");
        ImGui::DragFloat("Zufallsversatz", &m_pathJitter, 0.05f, 0.0f, 10.0f, "%.2f m");
        ImGui::Checkbox("Beide Seiten", &m_pathBoth);
        ImGui::Checkbox("Pfad glaetten", &m_pathSmooth);
        ImGui::Checkbox("Pfad schliessen", &m_pathClosed);
        ImGui::Checkbox("Aufs Gelaende setzen", &m_pathToTerrain);
        const float hw = (ImGui::GetContentRegionAvail().x - ImGui::GetStyle().ItemSpacing.x) * 0.5f;
        ImGui::BeginDisabled(m_pathPts.empty());
        if (ImGui::Button("Letzten Punkt weg", ImVec2(hw, 0))) m_pathPts.pop_back();
        ImGui::SameLine();
        if (ImGui::Button("Pfad loeschen", ImVec2(-1.0f, 0))) m_pathPts.clear();
        ImGui::EndDisabled();
        ImGui::BeginDisabled(m_pathPts.size() < 2 || m_pathModel.empty());
        if (ImGui::Button("Platzieren", ImVec2(-1.0f, 0.0f))) placePath(ctx);
        ImGui::EndDisabled();
        helpMarker("Setzt das Objekt im Abstand entlang des Pfads, mit der Pfadrichtung ausgerichtet. Ein Undo-Schritt (Strg+Z).");
    }

    // Messlinie und Pfad im Bild zeichnen
    void drawToolOverlays(EditorContext& ctx) {
        if (!terrainMode || (m_terrainTool != 2 && m_terrainTool != 3)) return;
        const ImGuiIO& io = ImGui::GetIO();
        if (io.DisplaySize.x < 1.0f || io.DisplaySize.y < 1.0f) return;
        const glm::mat4 vp = projectionFor(ctx) * ctx.viewRotation;
        ImDrawList* dl = ImGui::GetBackgroundDrawList();
        auto P = [&](const glm::dvec3& w, ImVec2& c) { return projectPoint(vp, ctx.camPos, w, io.DisplaySize, c); };

        if (m_terrainTool == 2) {
            const ImU32 col = IM_COL32(34, 211, 238, 255);
            ImVec2 a, b;
            if (m_measCount >= 1 && P(m_measA, a)) dl->AddCircleFilled(a, 5.0f, col);
            const bool haveB = m_measCount >= 2;
            if (haveB || (m_measCount == 1 && m_measHoverOk)) {
                const glm::dvec3 e = haveB ? m_measB : m_measHover;
                if (P(m_measA, a) && P(e, b)) {
                    dl->AddLine(a, b, col, 2.5f);
                    if (haveB) dl->AddCircleFilled(b, 5.0f, col);
                    const std::string t = measureText(m_measA, e);
                    dl->AddText(ImVec2((a.x + b.x) * 0.5f + 8.0f, (a.y + b.y) * 0.5f + 8.0f), col, t.c_str());
                }
            }
            return;
        }

        const ImU32 col = IM_COL32(251, 146, 60, 255);
        ImVec2 prev(0, 0);
        bool prevOk = false;
        for (size_t i = 0; i < m_pathPts.size(); ++i) {
            ImVec2 c;
            const bool ok = P(m_pathPts[i], c);
            if (ok) dl->AddCircleFilled(c, 4.5f, col);
            if (ok && prevOk) dl->AddLine(prev, c, IM_COL32(251, 146, 60, 130), 1.5f);
            prev = c;
            prevOk = ok;
        }
        if (prevOk && m_pathHoverOk) {
            ImVec2 c;
            if (P(m_pathHover, c)) dl->AddLine(prev, c, IM_COL32(251, 146, 60, 90), 1.5f);
        }
        const std::vector<glm::dvec3> poly = pathPolyline();
        prevOk = false;
        for (const glm::dvec3& w : poly) {
            ImVec2 c;
            const bool ok = P(w, c);
            if (ok && prevOk) dl->AddLine(prev, c, col, 2.5f);
            prev = c;
            prevOk = ok;
        }
    }

    // Fehlerliste: Radien, Steigungen, Gleishoehe, lose Enden, Objekte im Lichtraum
    void runChecks(EditorContext& ctx) {
        m_issues.clear();
        m_checkRun = true;
        char buf[200];
        const int nT = static_cast<int>(ctx.rail.tracks.size());
        for (int ti = 0; ti < nT; ++ti) {
            const Track& tr = ctx.rail.tracks[ti];
            if (!tr.valid()) continue;
            const std::vector<glm::dvec3>& poly = tr.polyline();
            double worstR = 1.0e12, worstG = 0.0;
            size_t iR = 0, iG = 0;
            for (size_t i = 1; i < poly.size(); ++i) {
                const double r = static_cast<double>(tr.radiusAt(i));
                if (r < worstR) { worstR = r; iR = i; }
                const double g = std::abs(static_cast<double>(tr.gradeAt(i - 1))) * 100.0;
                if (g > worstG) { worstG = g; iG = i; }
            }
            if (worstR < static_cast<double>(minRadiusOf(tr))) {
                std::snprintf(buf, sizeof(buf), "Gleis %d: Radius %.0f m (Grenze %.0f m, %s)", ti + 1, worstR, minRadiusOf(tr), Track::lineTypeName(tr.lineType));
                CheckIssue is; is.kind = 0; is.track = ti; is.pos = poly[iR]; is.text = buf;
                m_issues.push_back(std::move(is));
            }
            if (worstG > static_cast<double>(m_maxGradeLimitPct)) {
                std::snprintf(buf, sizeof(buf), "Gleis %d: Steigung %.1f %% (Grenze %.1f %%)", ti + 1, worstG, m_maxGradeLimitPct);
                CheckIssue is; is.kind = 1; is.track = ti; is.pos = poly[iG]; is.text = buf;
                m_issues.push_back(std::move(is));
            }
            if (ctx.terrain.chunkCount() > 0) {
                double worstDepth = 0.3;
                glm::dvec3 where(0.0);
                bool found = false;
                for (const glm::dvec3& p : poly) {
                    double gy;
                    if (!ctx.terrain.heightAt(p.x, p.z, gy)) continue;
                    if (gy - p.y > worstDepth) { worstDepth = gy - p.y; where = p; found = true; }
                }
                if (found) {
                    std::snprintf(buf, sizeof(buf), "Gleis %d: bis %.1f m unter dem Gelaende", ti + 1, worstDepth);
                    CheckIssue is; is.kind = 2; is.track = ti; is.pos = where; is.text = buf;
                    m_issues.push_back(std::move(is));
                }
            }
            // lose Enden: naeher als 5 m an einem fremden Ende, aber nicht exakt verbunden (je Paar einmal)
            for (int e = 0; e < 2; ++e) {
                const glm::dvec3& p = (e == 0) ? tr.points.front() : tr.points.back();
                for (int oi = ti + 1; oi < nT; ++oi) {
                    const Track& o = ctx.rail.tracks[oi];
                    if (o.points.empty()) continue;
                    for (int oe = 0; oe < 2; ++oe) {
                        const glm::dvec3& q = (oe == 0) ? o.points.front() : o.points.back();
                        const double d = glm::length(q - p);
                        if (d > 0.01 && d <= 5.0) {
                            std::snprintf(buf, sizeof(buf), "Gleis %d / %d: Enden %.2f m auseinander", ti + 1, oi + 1, d);
                            CheckIssue is; is.kind = 3; is.track = ti; is.pos = p; is.text = buf;
                            m_issues.push_back(std::move(is));
                        }
                    }
                }
            }
        }
        if (nT > 0) {
            SegGrid g;
            g.clear = static_cast<double>(m_checkClear);
            g.cell = std::max(8.0, g.clear * 1.5);
            gridAddTracks(ctx, g, -1, nullptr, 0.0);
            int count = 0;
            for (const MapObject& o : ctx.map.objects) {
                if (!g.near(o.position.x, o.position.z)) continue;
                if (++count > 300) break;   // Liste begrenzen
                std::snprintf(buf, sizeof(buf), "Objekt im Lichtraum: %s", o.model.c_str());
                CheckIssue is; is.kind = 4; is.objId = o.id; is.pos = o.position; is.text = buf;
                m_issues.push_back(std::move(is));
            }
            if (count > 300) m_issues.push_back(CheckIssue{4, -1, 0, glm::dvec3(0.0), "... weitere Objekte im Lichtraum (Liste auf 300 begrenzt)"});
        }
        m_mapStatus = std::to_string(m_issues.size()) + " Probleme gefunden";
    }

    void jumpToIssue(EditorContext& ctx, const CheckIssue& is) {
        if (is.track >= 0 && is.track < static_cast<int>(ctx.rail.tracks.size())) { trackSel = is.track; pointSel = -1; }
        if (is.objId != 0) {
            for (int i = 0; i < static_cast<int>(ctx.map.objects.size()); ++i)
                if (ctx.map.objects[i].id == is.objId) { selectOnly(ctx.map, i); break; }
        }
        ctx.camPos = glm::dvec3(is.pos.x, is.pos.y + 40.0, is.pos.z);
        ctx.camPitch = -1.2f;
    }

    // Draufsicht auf Gleise und Objekte, zentriert auf die Kamera. Klick setzt die Kamera.
    void drawOverview(EditorContext& ctx) {
        const float side = std::max(ImGui::GetContentRegionAvail().x, 80.0f);
        const ImVec2 p0 = ImGui::GetCursorScreenPos();
        ImGui::InvisibleButton("##overview", ImVec2(side, side));
        const bool hovered = ImGui::IsItemHovered();
        ImDrawList* dl = ImGui::GetWindowDrawList();
        const ImVec2 p1(p0.x + side, p0.y + side);
        dl->AddRectFilled(p0, p1, IM_COL32(18, 22, 28, 255));
        dl->PushClipRect(p0, p1, true);

        const double half = static_cast<double>(m_ovHalf);
        const double cx = ctx.camPos.x, cz = ctx.camPos.z;
        auto toScr = [&](double x, double z) {
            return ImVec2(p0.x + static_cast<float>((x - cx) / (2.0 * half) * side + side * 0.5),
                          p0.y + static_cast<float>((z - cz) / (2.0 * half) * side + side * 0.5));
        };

        if (m_ovObjects) {
            const size_t n = ctx.map.objects.size();
            const size_t stride = std::max<size_t>(1, n / 4000);
            for (size_t i = 0; i < n; i += stride) {
                const MapObject& o = ctx.map.objects[i];
                const ImVec2 c = toScr(o.position.x, o.position.z);
                if (c.x < p0.x || c.y < p0.y || c.x > p1.x || c.y > p1.y) continue;
                dl->AddRectFilled(c, ImVec2(c.x + 1.5f, c.y + 1.5f), IM_COL32(110, 130, 110, 200));
            }
        }
        for (int ti = 0; ti < static_cast<int>(ctx.rail.tracks.size()); ++ti) {
            const Track& tr = ctx.rail.tracks[ti];
            if (!tr.valid()) continue;
            const std::vector<glm::dvec3>& poly = tr.polyline();
            const size_t step = std::max<size_t>(1, poly.size() / 400);
            const ImU32 col = (ti == trackSel) ? IM_COL32(96, 165, 250, 255) : IM_COL32(200, 200, 200, 220);
            ImVec2 prev = toScr(poly[0].x, poly[0].z);
            for (size_t i = step; ; i += step) {
                const size_t k = std::min(i, poly.size() - 1);
                const ImVec2 c = toScr(poly[k].x, poly[k].z);
                dl->AddLine(prev, c, col, ti == trackSel ? 2.5f : 1.5f);
                prev = c;
                if (k == poly.size() - 1) break;
            }
        }
        dl->AddCircleFilled(ImVec2(p0.x + side * 0.5f, p0.y + side * 0.5f), 4.0f, IM_COL32(250, 224, 80, 255));
        dl->PopClipRect();
        dl->AddRect(p0, p1, IM_COL32(90, 100, 110, 255));

        if (hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
            const ImVec2 m = ImGui::GetIO().MousePos;
            ctx.camPos.x = cx + ((m.x - p0.x) / side - 0.5) * 2.0 * half;
            ctx.camPos.z = cz + ((m.y - p0.y) / side - 0.5) * 2.0 * half;
        }
    }

    // Parallelgleis: seitlich versetzte Kopie(n) des gewaehlten Gleises. Ein Undo-Schritt je Gleis.
    void createParallelTracks(EditorContext& ctx) {
        if (trackSel < 0 || trackSel >= static_cast<int>(ctx.rail.tracks.size())) return;
        const Track src = ctx.rail.tracks[trackSel];   // Kopie: addTrackRec aendert Liste und Auswahl
        const int n = static_cast<int>(src.points.size());
        if (n < 2) { m_mapStatus = "Parallelgleis: das Gleis braucht mindestens 2 Punkte."; return; }
        for (int k = 1; k <= m_parCount; ++k) {
            Track t = src;
            t.name = src.name + " (parallel " + std::to_string(k) + ")";
            const double off = (m_parRight ? 1.0 : -1.0) * static_cast<double>(m_parDist) * k;
            for (int i = 0; i < n; ++i) {
                glm::dvec3 f = src.points[std::min(i + 1, n - 1)] - src.points[std::max(i - 1, 0)];
                f.y = 0.0;
                const double l = glm::length(f);
                if (l < 1e-6) continue;
                f /= l;
                t.points[i] = src.points[i] + glm::dvec3(-f.z, 0.0, f.x) * off;   // rechts in Fahrtrichtung
            }
            addTrackRec(ctx, std::move(t));
        }
        m_mapStatus = std::to_string(m_parCount) + " Parallelgleis(e) erzeugt";
    }

    // ------------------------------------------------------------------ Anfragen (von main.cpp per Taste gesetzt)
    void handleRequests(EditorContext& ctx) {
        const bool wasDirty = m_dirty;
        m_dirty = computeDirty(ctx);
        if (m_dirty && !wasDirty) m_dirtySince = ImGui::GetTime();

        if (!m_pendingOpen.empty()) {
            const std::string n = m_pendingOpen;
            m_pendingOpen.clear();
            openMap(ctx, mapsRoot(ctx) + n, true);
        }
        if (requestSave)   { requestSave = false;   mapSave(ctx); }
        if (requestReload) { requestReload = false; mapReload(ctx); }
        if (requestUndo)   { requestUndo = false;   undo(ctx); }
        if (requestRedo)   { requestRedo = false;   redo(ctx); }
        if (requestCopy)   { requestCopy = false;   copySelection(ctx); }
        if (requestPaste)  { requestPaste = false;  pasteClipboard(ctx); }
        if (requestSelectAll) { requestSelectAll = false; selectAll(ctx.map); }
        if (requestDelete) {
            requestDelete = false;
            if (trackMode) deleteSelectedPoint(ctx); else deleteSelection(ctx);
        }

        // Beenden: ohne Aenderungen sofort, sonst erst nach Rueckfrage
        if (quitRequested && !quitConfirmed && !m_quitDialog) {
            if (!m_dirty) {
                quitConfirmed = true;
            } else {
                visible = true;
                m_quitDialog = true;
                m_openQuitPopup = true;
            }
        }

        // Autospeichern: nur im Ruhezustand (nicht waehrend Ziehen/Tippen)
        const bool busy = ImGui::IsAnyItemActive() || anyGizmoUsing() || mapDragActive || m_painting;
        if (autosave && m_dirty && !ctx.mapReadOnly && !busy && autosaveSeconds >= 10.0f &&
            ImGui::GetTime() - m_dirtySince > static_cast<double>(autosaveSeconds)) {
            if (saveCurrent(ctx)) m_mapStatus = "Autospeichern: " + ctx.mapPath;
            else m_dirtySince = ImGui::GetTime();   // nicht sofort wieder versuchen
        }
    }

    // ------------------------------------------------------------------ LOD_1 zur Kamera drehen
    // Pro Modelldatei: Aus / Hochachse (Baeume bleiben senkrecht) / Voll (auch von oben und unten zur Kamera).
    // Der Schalter gehoert zur Datei (gilt fuer alle Objekte damit), liegt im Renderer und wird in lod_billboards.txt im Map-Ordner
    // gespeichert (pro Map) - nicht in map.json und nicht in Undo/Redo.
    static bool lodModeCombo(Renderer& r, const std::string& model, const char* id, float width) {
        static const char* items[] = { "Aus", "Hochachse", "Voll" };
        int cur = static_cast<int>(r.lodBillboardMode(model));
        ImGui::SetNextItemWidth(width);
        if (!ImGui::Combo(id, &cur, items, 3)) return false;
        r.setLodBillboardMode(model, static_cast<LodBillboardMode>(std::clamp(cur, 0, 2)));
        return true;
    }

    static void lodModeHelp() {
        helpMarker("Aus: LOD_1 bleibt so ausgerichtet wie modelliert.\n"
                   "Hochachse: LOD_1 dreht sich nur um die senkrechte Achse zur Kamera (Baeume, Schilder bleiben aufrecht).\n"
                   "Voll: LOD_1 schaut aus jeder Kameraposition zur Kamera, auch von oben und unten. Gekippt wird um die Unterkante, "
                   "der Fuss bleibt am Boden.\n"
                   "Die Blickrichtung der Flaeche wird aus den Normalen deiner LOD_1-Mesh bestimmt.");
    }

    void drawLodBillboardList(EditorContext& ctx) {
        Renderer& r = ctx.renderer;

        ImGui::Checkbox("LOD_1 erzwingen (Vorschau)", &r.settings.lodPreviewFar);
        helpMarker("Zeigt ueberall die ferne Stufe (Name_LOD_1), egal wie nah die Kamera ist. So pruefst du das Drehen, "
                   "ohne 250 m wegzufliegen. Schwellen (altes LOD) bleiben unveraendert. Wird nicht gespeichert.");

        const size_t active = r.lodBillboardActiveCount();
        char head[96];
        std::snprintf(head, sizeof(head), "LOD_1 zur Kamera drehen  (%zu aktiv)###lodbb", active);
        if (!ImGui::TreeNodeEx(head, ImGuiTreeNodeFlags_DefaultOpen)) return;

        if (!m_glbScanned) scanModels(ctx.baseDir);
        const float fs = ImGui::GetFontSize();
        bool changed = false;

        // 1) Modell des gewaehlten Map-Objekts: schnellster Weg
        if (mapSelected >= 0 && mapSelected < static_cast<int>(ctx.map.objects.size())) {
            const std::string& sel = ctx.map.objects[mapSelected].model;
            ImGui::TextDisabled("Gewaehltes Objekt");
            ImGui::SameLine();
            ImGui::TextUnformatted(sel.c_str());
            ImGui::PushID("selmodel");
            if (lodModeCombo(r, sel, "##mode", fs * 9.0f)) changed = true;
            ImGui::PopID();
            ImGui::SameLine(); lodModeHelp();
            if (r.modelLodPairs(sel) == 0) ImGui::TextColored(rgb(251, 191, 36), "Dieses Modell hat kein Name_LOD_0/Name_LOD_1-Paar: ohne Wirkung.");
            ImGui::Separator();
        } else {
            ImGui::TextDisabled("Objekt in der Szene waehlen oder unten in der Liste einstellen.");
        }

        // 2) Liste mit Filter
        ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x - fs * 7.0f);
        ImGui::InputTextWithHint("##lodfilter", "Filter ...", m_lodFilter, sizeof(m_lodFilter));
        ImGui::SameLine();
        if (ImGui::SmallButton("Neu einlesen")) scanModels(ctx.baseDir);
        ImGui::Checkbox("nur aktive", &m_lodOnlyActive);
        ImGui::SameLine();
        ImGui::Checkbox("nur Modelle mit LOD_1", &m_lodOnlyWithLod);
        helpMarker("Erkannt werden nur schon geladene Modelle (Objekt in der Map oder Gleisteil). Noch nicht geladene Modelle bleiben in der Liste.");

        const std::string filt = lowerAscii(m_lodFilter);
        auto visible = [&](const std::string& f) {
            if (m_lodOnlyActive && !r.lodBillboard(f)) return false;
            if (m_lodOnlyWithLod && r.modelLodPairs(f) <= 0) return false;
            return filt.empty() || lowerAscii(f).find(filt) != std::string::npos;
        };

        ImGui::TextDisabled("Fuer alle sichtbaren:");
        const struct { const char* label; LodBillboardMode mode; } bulk[] = {
            { "Aus", LodBillboardMode::Off }, { "Hochachse", LodBillboardMode::Yaw }, { "Voll", LodBillboardMode::Full } };
        for (const auto& bk : bulk) {
            ImGui::SameLine();
            if (ImGui::SmallButton(bk.label)) {
                for (const std::string& f : m_glbFiles) if (visible(f)) r.setLodBillboardMode(f, bk.mode);
                changed = true;
            }
        }

        if (m_glbFiles.empty()) ImGui::TextDisabled("Keine .glb gefunden.");
        if (ImGui::BeginChild("##lodbblist", ImVec2(0, fs * 12.0f), true)) {
            int shown = 0;
            for (int i = 0; i < static_cast<int>(m_glbFiles.size()); ++i) {
                const std::string& f = m_glbFiles[i];
                if (!visible(f)) continue;
                ++shown;
                ImGui::PushID(i);
                if (lodModeCombo(r, f, "##m", fs * 8.0f)) changed = true;
                ImGui::SameLine();
                const int pairs = r.modelLodPairs(f);
                if (pairs == 0)      ImGui::TextDisabled("%s  (kein LOD_1)", f.c_str());
                else if (pairs > 0)  ImGui::Text("%s  (%d LOD)", f.c_str(), pairs);
                else                 ImGui::TextUnformatted(f.c_str());
                ImGui::PopID();
            }
            if (shown == 0) ImGui::TextDisabled("Nichts gefunden.");
        }
        ImGui::EndChild();

        if (changed) m_lodSaveFailed = !r.saveLodBillboards();
        if (m_lodSaveFailed) ImGui::TextColored(rgb(248, 113, 113), "lod_billboards.txt konnte nicht gespeichert werden.");
        ImGui::TreePop();
    }

    // Sucht alle .glb unterhalb des exe-Ordners (Pfade relativ dazu, wie sie in der Map stehen)
    void scanModels(const std::string& baseDir) {
        namespace fs = std::filesystem;
        m_glbFiles.clear();
        std::error_code ec;
        const fs::path root = baseDir.empty() ? fs::path(".") : fs::path(baseDir);
        for (fs::recursive_directory_iterator it(root, fs::directory_options::skip_permission_denied, ec), end;
             !ec && it != end; it.increment(ec)) {
            std::error_code ec2;
            if (!it->is_regular_file(ec2)) continue;
            if (lowerAscii(it->path().extension().string()) != ".glb") continue;
            m_glbFiles.push_back(fs::relative(it->path(), root, ec2).generic_string());
        }
        std::sort(m_glbFiles.begin(), m_glbFiles.end());
        m_glbScanned = true;
        if (m_newModel >= static_cast<int>(m_glbFiles.size())) m_newModel = 0;
    }

    // Bilder (.png/.jpg/.dds) im Asset-Ordner suchen. Eine .dds neben einer gleichnamigen .png/.jpg wird nicht extra gelistet
    // (der Renderer bevorzugt sie automatisch).
    void scanTextures(const std::string& baseDir) {
        namespace fs = std::filesystem;
        m_texFiles.clear();
        std::error_code ec;
        const fs::path root = baseDir.empty() ? fs::path(".") : fs::path(baseDir);
        std::vector<std::pair<std::string, std::string>> all;   // (relativer Pfad, Endung)
        std::unordered_set<std::string> stems;                  // Pfade ohne Endung von .png/.jpg
        for (fs::recursive_directory_iterator it(root, fs::directory_options::skip_permission_denied, ec), end;
             !ec && it != end; it.increment(ec)) {
            std::error_code ec2;
            if (!it->is_regular_file(ec2)) continue;
            const std::string ext = lowerAscii(it->path().extension().string());
            if (ext != ".png" && ext != ".jpg" && ext != ".jpeg" && ext != ".dds") continue;
            const std::string rel = fs::relative(it->path(), root, ec2).generic_string();
            all.emplace_back(rel, ext);
            if (ext != ".dds") stems.insert(rel.substr(0, rel.size() - ext.size()));
            if (all.size() > 5000) break;
        }
        for (const auto& e : all) {
            if (e.second == ".dds" && stems.count(e.first.substr(0, e.first.size() - e.second.size()))) continue;
            m_texFiles.push_back(e.first);
        }
        std::sort(m_texFiles.begin(), m_texFiles.end());
        m_texScanned = true;
    }

    bool textureCombo(const char* label, std::string& value, const char* emptyLabel) {
        bool changed = false;
        if (ImGui::BeginCombo(label, value.empty() ? emptyLabel : value.c_str())) {
            if (ImGui::Selectable(emptyLabel, value.empty())) { value.clear(); changed = true; }
            for (const std::string& f : m_texFiles)
                if (ImGui::Selectable(f.c_str(), f == value)) { value = f; changed = true; }
            ImGui::EndCombo();
        }
        return changed;
    }

    bool modelCombo(const char* label, std::string& value) {
        bool changed = false;
        const char* preview = value.empty() ? "(kein Modell)" : value.c_str();
        if (ImGui::BeginCombo(label, preview)) {
            if (ImGui::Selectable("(kein Modell)", value.empty())) { value.clear(); changed = true; }
            for (const std::string& f : m_glbFiles)
                if (ImGui::Selectable(f.c_str(), f == value)) { value = f; changed = true; }
            ImGui::EndCombo();
        }
        return changed;
    }

    // ------------------------------------------------------------------ Map-Tab
    void tabMap(EditorContext& ctx) {
        MapData& map = ctx.map;
        const float fs = ImGui::GetFontSize();
        const ImGuiIO& io = ImGui::GetIO();
        if (!m_glbScanned) scanModels(ctx.baseDir);
        refreshMaps(ctx);
        const int selCount = selectedCount(map);

        // Warnungen und Meldungen immer sichtbar, Rueckgaengig/Wiederholen direkt darunter (frueher im Bereich "Datei")
        if (ctx.mapReadOnly) ImGui::TextColored(rgb(248, 113, 113), "Schreibgeschuetzt (Datei beschaedigt)");
        if (m_dirty) ImGui::TextColored(rgb(251, 191, 36), "Ungespeicherte Aenderungen");
        if (!m_mapStatus.empty()) ImGui::TextDisabled("%s", m_mapStatus.c_str());
        {
            const float hb = (ImGui::GetContentRegionAvail().x - ImGui::GetStyle().ItemSpacing.x) * 0.5f;
            if (ImGui::Button("Rueckgaengig", ImVec2(hb, 0)) && !m_undo.empty()) { undo(ctx); return; }
            ImGui::SameLine();
            if (ImGui::Button("Wiederholen", ImVec2(hb, 0)) && !m_redo.empty()) { redo(ctx); return; }
            ImGui::TextDisabled("%zu Schritte zurueck, %zu vor", m_undo.size(), m_redo.size());
        }

        if (section("Objekt hinzufuegen", true)) {
            const char* preview = m_glbFiles.empty() ? "(keine .glb gefunden)" : m_glbFiles[m_newModel].c_str();
            if (ImGui::BeginCombo("Modell", preview)) {
                for (int i = 0; i < static_cast<int>(m_glbFiles.size()); ++i)
                    if (ImGui::Selectable(m_glbFiles[i].c_str(), i == m_newModel)) m_newModel = i;
                ImGui::EndCombo();
            }
            if (ImGui::Button("Neu scannen")) scanModels(ctx.baseDir);
            ImGui::SameLine();
            ImGui::BeginDisabled(m_glbFiles.empty());
            if (ImGui::Button("Hinzufuegen (vor Kamera)", ImVec2(-1.0f, 0.0f))) {
                MapObject o;
                o.model = m_glbFiles[m_newModel];
                o.position = snapPoint(placementPoint(ctx));
                addObjectRec(ctx, o);
            }
            ImGui::EndDisabled();
        }

        if (section("Objekte der Map", true)) {
            ImGui::TextDisabled("%zu Objekte in geladenen Chunks, %zu Modelle, %d ausgewaehlt", map.objects.size(), ctx.mapScene.modelCount(), selCount);
            ImGui::TextDisabled("Strg+Klick: Auswahl erweitern | Shift+Ziehen: Rahmen | Strg+A: alle");
            if (ImGui::BeginChild("##mapobjs", ImVec2(0, fs * 9.0f), true)) {
                ImGuiListClipper clipper;
                clipper.Begin(static_cast<int>(map.objects.size()));
                while (clipper.Step()) {
                    for (int i = clipper.DisplayStart; i < clipper.DisplayEnd; ++i) {
                        char label[320];
                        std::snprintf(label, sizeof(label), "%d  %s", i, map.objects[i].model.c_str());
                        ImGui::PushID(i);
                        if (ImGui::Selectable(label, map.objects[i].selected)) selectClick(map, i, io.KeyCtrl);
                        ImGui::PopID();
                    }
                }
            }
            ImGui::EndChild();
            {
                const float b3 = (ImGui::GetContentRegionAvail().x - ImGui::GetStyle().ItemSpacing.x * 2.0f) / 3.0f;
                if (ImGui::Button("Alle", ImVec2(b3, 0))) selectAll(map);
                ImGui::SameLine();
                if (ImGui::Button("Keine", ImVec2(b3, 0))) { clearSel(map); mapSelected = -1; resnap(map); }
                ImGui::SameLine();
                ImGui::BeginDisabled(m_clip.empty());
                const bool doPaste = ImGui::Button("Einfuegen", ImVec2(b3, 0));
                ImGui::EndDisabled();
                if (doPaste) { pasteClipboard(ctx); return; }
            }
        }

        // Reihenfolge nach Haeufigkeit: Hinzufuegen, Objektliste, Auswahl bearbeiten; Datei, Kamera und Chunks selten
        const bool haveSel = selCount > 0 && mapSelected >= 0 && mapSelected < static_cast<int>(map.objects.size());
        if (haveSel && section("Auswahl", true)) {
            if (selCount > 1) ImGui::TextDisabled("%d Objekte gewaehlt (Verschieben bewegt alle, Drehen/Skalieren nur das Hauptobjekt)", selCount);
            ImGui::TextDisabled("Gizmo-Modus (Tasten 1 / 2 / 3)");
            ImGui::RadioButton("Verschieben", &gizmoOp, 0);
            ImGui::SameLine();
            ImGui::RadioButton("Drehen", &gizmoOp, 1);
            ImGui::SameLine();
            ImGui::RadioButton("Skalieren", &gizmoOp, 2);
            ImGui::Checkbox("Lokal", &gizmoLocal);
            helpMarker("Achsen am Objekt statt an der Welt (Skalieren ist immer lokal).");
            ImGui::SameLine();
            ImGui::Checkbox("Raster", &gizmoSnap);
            helpMarker("Einrasten beim Verschieben/Drehen/Skalieren mit dem Gizmo, beim Platzieren und beim Ziehen mit der Maus (X/Z).");
            ImGui::TextUnformatted("Achsensperre");
            ImGui::SameLine();
            ImGui::RadioButton("Frei", &axisLock, 0);
            ImGui::SameLine();
            ImGui::RadioButton("X", &axisLock, 1);
            ImGui::SameLine();
            ImGui::RadioButton("Y", &axisLock, 2);
            ImGui::SameLine();
            ImGui::RadioButton("Z", &axisLock, 3);
            helpMarker("Gilt fuer das Gizmo (nur der gewaehlte Pfeil/Ring bleibt) und fuers Ziehen des Modells im Bild.\n"
                       "Beim Ziehen im Bild: Taste X, Y oder Z waehrend des Anklickens gedrueckt halten sperrt ebenfalls "
                       "(Y = senkrecht hoch/runter). Ohne Sperre: Bewegung waagerecht auf der Hoehe des Objekts.");

            bool changed = false;
            {
                MapObject& o = map.objects[mapSelected];
                ImGui::PushID(mapSelected);

                if (!ctx.mapScene.modelLoaded(o.model))
                    ImGui::TextColored(rgb(248, 113, 113), "Modell nicht geladen");

                char buf[256];
                std::snprintf(buf, sizeof(buf), "%s", o.model.c_str());
                if (ImGui::InputText("Modell", buf, sizeof(buf), ImGuiInputTextFlags_EnterReturnsTrue)) {
                    o.model = buf;
                    changed = true;
                }
                helpMarker("Mit Enter uebernehmen. Pfad relativ zum exe-Ordner.");

                {   // gilt fuer die Modelldatei (alle Objekte damit), keine Map-Aenderung
                    ImGui::PushID("lodbb");
                    if (lodModeCombo(ctx.renderer, o.model, "##mode", ImGui::GetFontSize() * 9.0f)) m_lodSaveFailed = !ctx.renderer.saveLodBillboards();
                    ImGui::PopID();
                    ImGui::SameLine();
                    ImGui::TextUnformatted("LOD_1 zur Kamera drehen");
                    ImGui::SameLine(); lodModeHelp();
                    if (ctx.renderer.modelLodPairs(o.model) == 0) ImGui::TextColored(rgb(251, 191, 36), "Kein Name_LOD_0/Name_LOD_1-Paar im Modell.");
                }

                double pos[3] = { o.position.x, o.position.y, o.position.z };
                if (ImGui::DragScalarN("Position", ImGuiDataType_Double, pos, 3, 0.1f)) {
                    o.position = glm::dvec3(pos[0], pos[1], pos[2]);
                    changed = true;
                }
                if (ImGui::DragFloat3("Rotation", &o.rotation.x, 0.5f, 0.0f, 0.0f, "%.1f")) changed = true;
                if (ImGui::DragFloat("Skalierung", &o.scale, 0.01f, 0.001f, 1000.0f, "%.3f")) {
                    o.scale = std::max(o.scale, 0.001f);
                    changed = true;
                }
                helpMarker("Gleichmaessig. Der Renderer nimmt gleichmaessige Skalierung pro Instanz an.");

                ImGui::PopID();
            }

            bool doCamera = false, doDuplicate = false, doDelete = false, doCopy = false, doGround = false;
            const float b3 = (ImGui::GetContentRegionAvail().x - ImGui::GetStyle().ItemSpacing.x * 2.0f) / 3.0f;
            if (ImGui::Button("An Kamera", ImVec2(b3, 0))) doCamera = true;
            ImGui::SameLine();
            if (ImGui::Button("Duplizieren", ImVec2(b3, 0))) doDuplicate = true;
            ImGui::SameLine();
            if (ImGui::Button("Loeschen", ImVec2(b3, 0))) doDelete = true;
            if (ImGui::Button("Kopieren", ImVec2(b3, 0))) doCopy = true;
            ImGui::SameLine();
            ImGui::BeginDisabled(ctx.terrain.chunkCount() == 0);
            if (ImGui::Button("Aufs Gelaende", ImVec2(b3 * 2.0f + ImGui::GetStyle().ItemSpacing.x, 0))) doGround = true;
            ImGui::EndDisabled();

            if (doCamera) { map.objects[mapSelected].position = ctx.camPos; changed = true; }
            if (doGround) {   // alle ausgewaehlten Objekte auf die Gelaendehoehe setzen
                for (MapObject& o : map.objects) {
                    double gy;
                    if (o.selected && ctx.terrain.heightAt(o.position.x, o.position.z, gy)) o.position.y = gy;
                }
                changed = true;
            }
            if (doCopy) copySelection(ctx);
            if (doDuplicate) { duplicateSelection(ctx); return; }
            if (doDelete) { deleteSelection(ctx); return; }
            if (changed) mapRebuild(ctx);
        }
        if (haveSel && section("Ausrichten (frei)", true)) {
            ImGui::TextDisabled("Gilt fuer alle gewaehlten Objekte (Drehung um den Mittelpunkt jedes Objekts).");
            const bool world = (m_alignMode == 0);
            bool aligned = false;
            auto forEachSel = [&](auto&& fn) {
                for (size_t i = 0; i < map.objects.size(); ++i)
                    if (map.objects[i].selected || static_cast<int>(i) == mapSelected) fn(map.objects[i]);
            };

            ImGui::RadioButton("Weltachsen", &m_alignMode, 0);
            ImGui::SameLine();
            ImGui::RadioButton("Achsen des Objekts", &m_alignMode, 1);
            helpMarker("Welt: Drehen/Verschieben an den festen Achsen der Welt. Objekt: an den Achsen des Objekts "
                       "(+Z = Blickrichtung), sinnvoll nach einer Drehung.");

            ImGui::DragFloat("Schritt", &m_alignStep, 0.5f, 0.1f, 180.0f, "%.1f Grad");
            struct AxisBtn { const char* label; glm::vec3 axis; float sign; };
            const AxisBtn axisBtns[6] = { { "X -", glm::vec3(1, 0, 0), -1.0f }, { "X +", glm::vec3(1, 0, 0), 1.0f },
                                          { "Y -", glm::vec3(0, 1, 0), -1.0f }, { "Y +", glm::vec3(0, 1, 0), 1.0f },
                                          { "Z -", glm::vec3(0, 0, 1), -1.0f }, { "Z +", glm::vec3(0, 0, 1), 1.0f } };
            const float b6 = (ImGui::GetContentRegionAvail().x - ImGui::GetStyle().ItemSpacing.x * 5.0f) / 6.0f;
            for (int i = 0; i < 6; ++i) {
                if (i > 0) ImGui::SameLine();
                if (ImGui::Button(axisBtns[i].label, ImVec2(b6, 0))) {
                    forEachSel([&](MapObject& o) { o.rotation = rotateEuler(o.rotation, axisBtns[i].axis, axisBtns[i].sign * m_alignStep, world); });
                    aligned = true;
                }
            }

            ImGui::DragFloat3("Eigene Achse", m_alignAxis, 0.01f, -1.0f, 1.0f, "%.2f");
            helpMarker("Beliebige Drehachse (wird normiert), z.B. 1 / 1 / 0 fuer die Diagonale in der Waagerechten.");
            ImGui::DragFloat("Winkel", &m_alignAngle, 0.5f, -360.0f, 360.0f, "%.1f Grad");
            if (ImGui::Button("Um diese Achse drehen", ImVec2(-1.0f, 0.0f))) {
                const glm::vec3 axis(m_alignAxis[0], m_alignAxis[1], m_alignAxis[2]);
                forEachSel([&](MapObject& o) { o.rotation = rotateEuler(o.rotation, axis, m_alignAngle, world); });
                aligned = true;
            }

            const float b3a = (ImGui::GetContentRegionAvail().x - ImGui::GetStyle().ItemSpacing.x * 2.0f) / 3.0f;
            if (ImGui::Button("Waagerecht", ImVec2(b3a, 0))) {
                forEachSel([&](MapObject& o) { o.rotation = levelEuler(o.rotation); });
                aligned = true;
            }
            ImGui::SameLine();
            ImGui::BeginDisabled(ctx.terrain.chunkCount() == 0);
            if (ImGui::Button("An Gelaende", ImVec2(b3a, 0))) {
                forEachSel([&](MapObject& o) {
                    glm::vec3 n;
                    if (terrainNormalAt(ctx, o.position.x, o.position.z, n)) o.rotation = tiltToNormal(levelEuler(o.rotation), n);
                });
                aligned = true;
            }
            ImGui::EndDisabled();
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
                ImGui::SetTooltip("Neigt das Objekt passend zur Gelaendeneigung an seiner Position (Blickrichtung bleibt).");
            ImGui::SameLine();
            if (ImGui::Button("Rotation 0", ImVec2(b3a, 0))) {
                forEachSel([&](MapObject& o) { o.rotation = glm::vec3(0.0f); });
                aligned = true;
            }

            ImGui::DragFloat3("Versatz (m)", m_moveDelta, 0.05f, -10000.0f, 10000.0f, "%.2f");
            helpMarker("Verschiebt um genau diesen Betrag, in Welt- oder Objektachsen (siehe oben).");
            if (ImGui::Button("Um Versatz verschieben", ImVec2(-1.0f, 0.0f))) {
                const glm::vec3 d(m_moveDelta[0], m_moveDelta[1], m_moveDelta[2]);
                forEachSel([&](MapObject& o) {
                    const glm::vec3 w = world ? d : glm::vec3(rotMatrixOf(o.rotation) * glm::vec4(d, 0.0f));
                    o.position += glm::dvec3(w);
                });
                aligned = true;
            }
            if (aligned) mapRebuild(ctx);
        }
        if (haveSel && section("Raster-Schrittweiten")) {
            ImGui::DragFloat("Raster Verschieben", &snapMove, 0.05f, 0.05f, 100.0f, "%.2f m");
            ImGui::DragFloat("Raster Drehen", &snapRotate, 0.5f, 1.0f, 90.0f, "%.0f Grad");
            ImGui::DragFloat("Raster Skalieren", &snapScale, 0.01f, 0.01f, 5.0f, "%.2f");
        }

        if (section("Pruefung (Fehlerliste)")) {
            ImGui::TextDisabled("Grenzen: Mindestradius je Linientyp (Tab Gleis), Steigung %.1f %%", m_maxGradeLimitPct);
            ImGui::DragFloat("Lichtraum-Abstand", &m_checkClear, 0.1f, 0.5f, 20.0f, "%.1f m");
            helpMarker("Objekte, deren Mittelpunkt naeher als dieser Abstand an einer Gleisachse liegt, werden gemeldet.");
            if (ImGui::Button("Map pruefen", ImVec2(-1.0f, 0.0f))) runChecks(ctx);
            if (m_checkRun) {
                if (m_issues.empty()) ImGui::TextColored(rgb(74, 222, 128), "Keine Probleme gefunden");
                else ImGui::TextColored(rgb(251, 191, 36), "%zu Probleme (Klick springt hin)", m_issues.size());
                if (!m_issues.empty() && ImGui::BeginChild("##issues", ImVec2(0, ImGui::GetFontSize() * 12.0f), true)) {
                    for (int i = 0; i < static_cast<int>(m_issues.size()); ++i) {
                        const CheckIssue& is = m_issues[i];
                        ImGui::PushID(i);
                        ImGui::PushStyleColor(ImGuiCol_Text, is.kind <= 2 ? rgb(248, 113, 113) : rgb(251, 191, 36));
                        if (ImGui::Selectable(is.text.c_str())) jumpToIssue(ctx, is);
                        ImGui::PopStyleColor();
                        ImGui::PopID();
                    }
                }
                if (!m_issues.empty()) ImGui::EndChild();
            }
        }

        if (section("Uebersichtskarte")) {
            ImGui::DragFloat("Ausschnitt", &m_ovHalf, 10.0f, 50.0f, 50000.0f, "%.0f m (halbe Breite)");
            ImGui::Checkbox("Objekte zeigen", &m_ovObjects);
            drawOverview(ctx);
            helpMarker("Die Karte ist auf die Kamera zentriert (Norden = oben im Bild, wie die Z-Achse nach unten). Klick in die Karte setzt die Kamera dorthin, die Hoehe bleibt. Gelb = Kamera, Blau = gewaehltes Gleis.");
        }

        if (section("Datei, Speichern")) {
            ImGui::TextDisabled("%s", ctx.mapPath.c_str());

            std::string openName;
            const std::string cur = currentMapName(ctx);
            if (ImGui::BeginCombo("Oeffnen", cur.c_str())) {
                for (const std::string& n : m_maps)
                    if (ImGui::Selectable(n.c_str(), n == cur)) openName = n;
                ImGui::EndCombo();
            }
            const float bw = (ImGui::GetContentRegionAvail().x - ImGui::GetStyle().ItemSpacing.x) * 0.5f;
            if (ImGui::Button("Neue Map ...", ImVec2(bw, 0))) { m_popupMode = 0; m_nameBuf[0] = 0; m_openPopup = true; }
            ImGui::SameLine();
            if (ImGui::Button("Speichern unter ...", ImVec2(bw, 0))) { m_popupMode = 1; m_nameBuf[0] = 0; m_openPopup = true; }
            if (ImGui::Button("Speichern (F5)", ImVec2(bw, 0))) mapSave(ctx);
            ImGui::SameLine();
            if (ImGui::Button("Neu laden (F9)", ImVec2(bw, 0))) mapReload(ctx);

            if (!openName.empty() && openName != cur) {   // erst nach dem Combo: das Oeffnen ersetzt alle Objekte
                openMap(ctx, mapsRoot(ctx) + openName, true);
                return;
            }

            char nameBuf[64];
            std::snprintf(nameBuf, sizeof(nameBuf), "%s", map.name.c_str());
            if (ImGui::InputText("Name", nameBuf, sizeof(nameBuf))) map.name = nameBuf;
            ImGui::TextDisabled("Uhrzeit beim Speichern: %.2f h", ctx.hour);

            ImGui::Checkbox("Autospeichern", &autosave);
            ImGui::SameLine();
            ImGui::SetNextItemWidth(fs * 7.0f);
            ImGui::DragFloat("##autosecs", &autosaveSeconds, 1.0f, 10.0f, 3600.0f, "alle %.0f s");

        }

        if (section("Startkamera, Lesezeichen")) {
            ImGui::TextDisabled("Nebel / Sichtweite: Tab Szene (wird mit der Map gespeichert)");
            if (ImGui::Button("Aktuelle Kamera = Startkamera", ImVec2(-1.0f, 0.0f))) {
                map.hasCamera = true;
                map.camPos = ctx.camPos;
                map.camYaw = ctx.camYaw;
                map.camPitch = ctx.camPitch;
                ++m_serial;   // gilt als Aenderung
            }
            {
                char bn[64];
                std::snprintf(bn, sizeof(bn), "%s", m_newBookmark.c_str());
                ImGui::SetNextItemWidth(-fs * 7.0f);
                if (ImGui::InputText("##bmname", bn, sizeof(bn))) m_newBookmark = bn;
                ImGui::SameLine();
                if (ImGui::Button("Lesezeichen +", ImVec2(-1.0f, 0.0f))) {
                    MapData::Bookmark b;
                    b.name = m_newBookmark.empty() ? "Lesezeichen " + std::to_string(map.bookmarks.size() + 1) : m_newBookmark;
                    b.pos = ctx.camPos;
                    b.yaw = ctx.camYaw;
                    b.pitch = ctx.camPitch;
                    map.bookmarks.push_back(std::move(b));
                    m_newBookmark.clear();
                    ++m_serial;
                }
                int removeBm = -1;
                for (int i = 0; i < static_cast<int>(map.bookmarks.size()); ++i) {
                    const MapData::Bookmark& b = map.bookmarks[i];
                    ImGui::PushID(i);
                    if (ImGui::Button(b.name.c_str(), ImVec2(-fs * 2.5f, 0))) {   // zum Lesezeichen springen
                        ctx.camPos = b.pos;
                        ctx.camYaw = b.yaw;
                        ctx.camPitch = b.pitch;
                    }
                    ImGui::SameLine();
                    if (ImGui::Button("x", ImVec2(-1.0f, 0))) removeBm = i;
                    ImGui::PopID();
                }
                if (removeBm >= 0) { map.bookmarks.erase(map.bookmarks.begin() + removeBm); ++m_serial; }
            }
        }

        if (section("Chunks")) {
            ImGui::TextDisabled("%zu Chunks geladen (je %.0f x %.0f m)%s", map.loadedChunkCount(), map.chunkSize, map.chunkSize,
                                map.streamPending() ? ", laedt ..." : "");
            if (ImGui::SliderFloat("Laderadius", &map.loadRadius, 100.0f, 5000.0f, "%.0f m")) {
                map.unloadRadius = map.loadRadius + map.chunkSize * 2.0f;
                map.requestStream();
            }
        }
    }

    // ------------------------------------------------------------------ Gleis-Tab
    void snapTrackToTerrain(EditorContext& ctx) {
        if (trackSel < 0 || trackSel >= static_cast<int>(ctx.rail.tracks.size())) return;
        Track& tr = ctx.rail.tracks[trackSel];
        for (glm::dvec3& p : tr.points) {
            double y;
            if (ctx.terrain.heightAt(p.x, p.z, y)) p.y = y + static_cast<double>(m_trackHeightOffset);
        }
        ctx.rail.touch(trackSel);
    }

    // Einstellungen aus dem Bogen-Abschnitt als CurveSpec
    CurveSpec curveSpecFromUi() const {
        CurveSpec sp;
        sp.radius         = m_curveRadius;
        sp.angleDeg       = m_curveAngle;
        sp.transition     = m_curveTransAuto ? -1.0 : static_cast<double>(m_curveTransLen);
        sp.right          = m_curveRight;
        sp.grade          = static_cast<double>(m_curveGradePct) / 100.0;
        sp.bankDeg        = m_curveBank;
        sp.designSpeedKmh = m_curveBankAuto ? m_designSpeed : 0.0f;
        return sp;
    }

    // Einstellungen des Kurvenplaners (Uebergangsbogen und Ueberhoehung teilen sich die Felder mit "Bogen und Gerade")
    RoundSpec roundSpecFromUi() const {
        RoundSpec rs;
        rs.radius         = m_roundRadius;
        rs.minRadius      = m_minRadiusLimit;
        rs.transition     = m_curveTransAuto ? -1.0 : static_cast<double>(m_curveTransLen);
        rs.bankDeg        = m_curveBank;
        rs.designSpeedKmh = m_curveBankAuto ? m_designSpeed : 0.0f;
        rs.ignoreBelowDeg = m_roundIgnoreDeg;
        rs.minStraight    = m_roundMinStraight;
        return rs;
    }

    // Nach dem Abrunden: Hoehen aufs Gelaende (Option), Meldung und Auswertung merken. Der Entwurf bleibt gueltig.
    void finishRounding(EditorContext& ctx, int ti, const RoundReport& rep) {
        Track& tr = ctx.rail.tracks[ti];
        if (m_trackToTerrain && tr.points.size() > 2) {
            const double lastY = tr.points.back().y;
            dropNewPointsToTerrain(ctx, tr, 1);
            tr.points.back().y = lastY;
            tr.designHash = Track::hashPoints(tr.points);   // Hoehen geaendert, der Entwurf soll gueltig bleiben
        }
        m_roundReport = rep.corners;
        m_roundReportTrack = ti;
        pointSel = static_cast<int>(tr.points.size()) - 1;
        ctx.rail.touch(ti);
        char buf[220];
        if (rep.impossible > 0)
            std::snprintf(buf, sizeof(buf), "Kurvenplaner: %d Boegen, %d Ecke(n) blieben eckig (zu wenig Platz) - Punkte weiter auseinander setzen.", rep.rounded, rep.impossible);
        else if (rep.tight > 0)
            std::snprintf(buf, sizeof(buf), "Kurvenplaner: %d Boegen, %d zu eng (kleinster Radius %.0f m, Grenze %.0f m).", rep.rounded, rep.tight, rep.minRadius, m_minRadiusLimit);
        else if (rep.rounded > 0)
            std::snprintf(buf, sizeof(buf), "Kurvenplaner: %d Boegen, kleinster Radius %.0f m.", rep.rounded, rep.minRadius);
        else
            std::snprintf(buf, sizeof(buf), "Kurvenplaner: Entwurf gespeichert (noch keine Ecke).");
        m_mapStatus = buf;
    }

    // Neu angehaengte Punkte (ab Index `from`) aufs Gelaende setzen, wenn die Option an ist
    void dropNewPointsToTerrain(EditorContext& ctx, Track& tr, size_t from) {
        if (!m_trackToTerrain) return;
        for (size_t i = from; i < tr.points.size(); ++i) {
            double y;
            if (ctx.terrain.heightAt(tr.points[i].x, tr.points[i].z, y)) tr.points[i].y = y + static_cast<double>(m_trackHeightOffset);
        }
    }

    // ---- Weiche per Klick auf ein Gleis setzen ----
    CurveSpec switchCurveSpec() const {
        CurveSpec sp;
        sp.radius     = m_switchRadius;
        sp.angleDeg   = glm::degrees(static_cast<double>(m_switchBranchLen) / std::max(static_cast<double>(m_switchRadius), 10.0));
        sp.transition = 0.0;                  // das Weichenmodell hat einen reinen Kreisbogen
        sp.right      = m_switchRight;
        sp.spacing    = 10.0;
        return sp;
    }

    // Gleis `ti` bei Strecke s teilen und dort einen Abzweig anlegen. Drei Undo-Schritte (Teilen, hinterer Teil, Abzweig).
    // Danach NICHT mehr auf Referenzen in ctx.rail.tracks zugreifen.
    void placeSwitchOnTrack(EditorContext& ctx, int ti, double s) {
        RailWorld& rail = ctx.rail;
        if (ti < 0 || ti >= static_cast<int>(rail.tracks.size())) return;
        const Track before = rail.tracks[ti];
        Track head = before, tail;
        if (!head.splitAt(s, tail)) {
            m_mapStatus = "Zu nah am Gleisende (mind. 8 m Abstand). Dort 'Am Gleisende' / 'Am Gleisanfang' benutzen.";
            return;
        }
        glm::dvec3 p, f;
        before.sample(s, p, f);
        const glm::dvec3 start = head.points.back();                 // Teilungspunkt (liegt auf der Kurve)
        Track branch = head.branchFrom(start, m_switchForward ? f : -f, switchCurveSpec());
        if (m_trackToTerrain) { dropNewPointsToTerrain(ctx, branch, 1); branch.rebuild(); }

        UndoCmd c;
        c.type = UndoCmd::TrackModify;
        c.trackIndex = ti;
        c.trackBefore = before;
        c.trackAfter = head;
        pushUndo(std::move(c));
        rail.tracks[ti] = head;
        addTrackRec(ctx, std::move(tail));
        addTrackRec(ctx, std::move(branch));
        m_mapStatus = "Weiche gesetzt: Gleis geteilt, Abzweig angelegt.";
    }

    void handleSwitchPlace(EditorContext& ctx) {
        if (!m_switchPlaceMode || !ctx.mouseRay) return;
        const ImGuiIO& io = ImGui::GetIO();
        if (ImGui::IsKeyPressed(ImGuiKey_Escape, false)) { m_switchPlaceMode = false; return; }
        if (io.WantCaptureMouse || ImGui::IsMouseDown(ImGuiMouseButton_Right)) return;
        if (io.DisplaySize.x < 1.0f || io.DisplaySize.y < 1.0f) return;

        RailWorld& rail = ctx.rail;
        const glm::dvec3 dir = ctx.mouseRay(io.MousePos.x, io.MousePos.y);

        // naechster Gleispunkt zum Maus-Strahl
        int bestT = -1;
        double bestS = 0.0, bestScore = 1.0;
        for (int ti = 0; ti < static_cast<int>(rail.tracks.size()); ++ti) {
            const Track& tr = rail.tracks[ti];
            if (!tr.valid()) continue;
            const std::vector<glm::dvec3>& poly = tr.polyline();
            double s = 0.0;
            for (size_t i = 0; i < poly.size(); ++i) {
                if (i > 0) s += glm::length(poly[i] - poly[i - 1]);
                const glm::dvec3 v = poly[i] - ctx.camPos;
                const double along = glm::dot(v, dir);
                if (along < 1.0 || along > 3000.0) continue;
                const double tol = std::max(1.2, along * 0.012);
                const double score = glm::length(v - dir * along) / tol;
                if (score < bestScore) { bestScore = score; bestT = ti; bestS = s; }
            }
        }
        if (bestT < 0) return;

        const Track& tr = rail.tracks[bestT];
        const bool okPos = bestS >= 8.0 && bestS <= tr.length() - 8.0;
        glm::dvec3 p, f;
        tr.sample(bestS, p, f);

        const glm::mat4 vp = projectionFor(ctx) * ctx.viewRotation;
        ImDrawList* dl = ImGui::GetBackgroundDrawList();
        ImVec2 c;
        if (projectPoint(vp, ctx.camPos, p, io.DisplaySize, c)) {
            const ImU32 col = okPos ? IM_COL32(250, 224, 80, 255) : IM_COL32(248, 113, 113, 255);
            dl->AddCircle(c, 9.0f, col, 24, 2.5f);
            if (okPos) {   // Vorschau des Abzweigs
                std::vector<glm::dvec3> pts;
                std::vector<float> bks;
                CurveSpec sp = switchCurveSpec();
                sp.spacing = 3.0;
                Track::buildCurve(p, m_switchForward ? f : -f, sp, pts, bks);
                ImVec2 prev = c;
                for (const glm::dvec3& q : pts) {
                    ImVec2 cq;
                    if (!projectPoint(vp, ctx.camPos, q, io.DisplaySize, cq)) break;
                    dl->AddLine(prev, cq, IM_COL32(250, 224, 80, 220), 2.5f);
                    prev = cq;
                }
            }
            dl->AddText(ImVec2(io.MousePos.x + 16.0f, io.MousePos.y + 10.0f), col,
                        okPos ? "Weiche hier setzen (Klick, Esc = beenden)" : "Zu nah am Gleisende");
        }
        if (okPos && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) placeSwitchOnTrack(ctx, bestT, bestS);
    }

    // Weiche an einem Gleisende des gewaehlten Gleises: gerades Gleis + Abzweig (beide neu, je ein Undo-Schritt).
    // Danach NICHT mehr auf Referenzen in ctx.rail.tracks zugreifen (der Vektor waechst).
    void createSwitchAt(EditorContext& ctx, bool atEnd) {
        RailWorld& rail = ctx.rail;
        if (trackSel < 0 || trackSel >= static_cast<int>(rail.tracks.size())) return;
        if (rail.junctionAt(trackSel, atEnd) >= 0) { m_mapStatus = "An diesem Gleisende liegt schon eine Verbindung."; return; }
        const CurveSpec sp = switchCurveSpec();
        Track straight, branch;
        if (!rail.makeStraight(trackSel, atEnd, static_cast<double>(m_switchStraightLen), straight) ||
            !rail.makeBranch(trackSel, atEnd, sp, branch)) {
            m_mapStatus = "Weiche konnte nicht angelegt werden (Gleis zu kurz oder ungueltig).";
            return;
        }
        if (m_trackToTerrain) {   // beide neuen Gleise aufs Gelaende, der erste Punkt bleibt auf der Verbindung
            dropNewPointsToTerrain(ctx, straight, 1);
            dropNewPointsToTerrain(ctx, branch, 1);
            straight.rebuild();
            branch.rebuild();
        }
        addTrackRec(ctx, std::move(straight));
        addTrackRec(ctx, std::move(branch));
        m_mapStatus = "Weiche angelegt: Gerade + Abzweig. Gleisenden liegen auf dem Verbindungspunkt.";
    }

    // Gelaende an das gewaehlte Gleis (oder alle Gleise) anpassen: Planum + Boeschung (Damm/Einschnitt), ein Undo-Schritt
    void fitTerrainToTracks(EditorContext& ctx, bool all) {
        Terrain& t = ctx.terrain;
        m_stepFitDone = true;
        TrackFit fit;
        fit.flatHalfWidth = m_fitFlat;
        fit.slope         = 1.0f / std::max(m_fitSlopeRatio, 0.5f);
        fit.depth         = m_fitDepth;
        fit.maxReach      = m_fitReach;
        HeightSnapshot stroke;
        size_t changed = 0;
        if (all) t.clearFit(&stroke);   // alle Gleise: erst die alte Planum-Schicht wegnehmen, dann sauber neu anpassen (Pinselarbeit bleibt)
        auto doTrack = [&](const Track& tr) {
            if (!tr.valid()) return;
            changed += t.fitToPath(tr.polyline(), fit, &stroke);
        };
        if (all) { for (const Track& tr : ctx.rail.tracks) doTrack(tr); }
        else if (trackSel >= 0 && trackSel < static_cast<int>(ctx.rail.tracks.size())) doTrack(ctx.rail.tracks[trackSel]);
        if (!stroke.empty()) {
            UndoCmd c;
            c.type = UndoCmd::TerrainStroke;
            c.hBefore = std::move(stroke);
            c.hAfter = t.snapshotOf(c.hBefore);
            pushUndo(std::move(c));
        }
        char buf[128];
        if (changed) std::snprintf(buf, sizeof(buf), "Gelaende angepasst: %zu Punkte geaendert (Strg+Z macht es rueckgaengig).", changed);
        else std::snprintf(buf, sizeof(buf), "Gelaende passt schon: nichts geaendert.");
        m_mapStatus = buf;
    }

    void tabRail(EditorContext& ctx) {
        m_trackModeNext = true;
        RailWorld& rail = ctx.rail;
        const float fs = ImGui::GetFontSize();
        if (!m_glbScanned) scanModels(ctx.baseDir);
        if (trackSel >= static_cast<int>(rail.tracks.size())) { trackSel = -1; pointSel = -1; }

        if (section("Gleisliste", true)) {
            ImGui::Checkbox("Gleise im Bild anzeigen", &showTracks);
            ImGui::TextDisabled("Klick: Punkt waehlen | Strg+Klick: Punkt setzen | Entf: loeschen");
            ImGui::TextDisabled("Shift+Klick auf eine Weiche: umstellen");
            modelCombo("Standard-Schiene", m_defaultRailModel);
            helpMarker("Diese gerade Schiene bekommen neue Gleise. Sie wird entlang des Pfads verbogen. Laenge entlang +Z, "
                       "Schienenkopf-Mitte bei x = 0, Oberkante bei y = 0.");
            modelCombo("Standard-Schwelle", m_defaultSleeperModel);
            helpMarker("Diese Schwelle bekommen neue Gleise. Sie wird in gleichen Abstaenden aufgereiht. Mitte im Ursprung, Laenge quer (X).");

            const float bw = (ImGui::GetContentRegionAvail().x - ImGui::GetStyle().ItemSpacing.x) * 0.5f;
            if (ImGui::Button("Neues Gleis", ImVec2(bw, 0))) newTrack(ctx);
            ImGui::SameLine();
            ImGui::BeginDisabled(trackSel < 0);
            if (ImGui::Button("Gleis loeschen", ImVec2(bw, 0))) deleteTrack(ctx);
            ImGui::EndDisabled();
            if (trackSel >= static_cast<int>(rail.tracks.size())) trackSel = -1;

            if (ImGui::BeginChild("##tracks", ImVec2(0, fs * 6.0f), true)) {
                for (int i = 0; i < static_cast<int>(rail.tracks.size()); ++i) {
                    const Track& t = rail.tracks[i];
                    char label[160];
                    std::snprintf(label, sizeof(label), "%d  %s  (%zu Pkt, %.0f m)", i, t.name.c_str(), t.points.size(), t.length());
                    ImGui::PushID(i);
                    if (ImGui::Selectable(label, trackSel == i)) { trackSel = i; pointSel = -1; }
                    ImGui::PopID();
                }
            }
            ImGui::EndChild();
        }

        if (trackSel < 0) {
            ImGui::TextDisabled("Kein Gleis gewaehlt. 'Neues Gleis' oder Strg+Klick im Bild.");
            return;
        }

        Track& tr = rail.tracks[trackSel];
        bool changed = false;
        if (section("Eigenschaften", true)) {
            char nb[64];
            std::snprintf(nb, sizeof(nb), "%s", tr.name.c_str());
            if (ImGui::InputText("Name", nb, sizeof(nb))) tr.name = nb;
            if (modelCombo("Schiene (gerade)", tr.railModel)) changed = true;
            helpMarker("Eine gerade Schiene (.glb). Sie wird fuer beide Schienen entlang des Gleispfads verbogen "
                       "(Kurven, Steigung, Ueberhoehung).");
            if (modelCombo("Schwelle", tr.sleeperModel)) changed = true;
            helpMarker("Eine einzelne Schwelle (.glb), in gleichen Abstaenden senkrecht zum Gleis aufgereiht.");
            if (ImGui::DragFloat("Schienenabstand", &tr.railGauge, 0.005f, 0.5f, 3.0f, "%.4f m")) {
                tr.railGauge = std::clamp(tr.railGauge, 0.5f, 3.0f);
                changed = true;
            }
            helpMarker("Abstand der Schienenmitten: Spurweite 1,435 m + Schienenkopf 0,072 m = 1,5075 m.");
            if (ImGui::DragFloat("Schwellenabstand", &tr.sleeperSpacing, 0.01f, 0.2f, 3.0f, "%.2f m")) {
                tr.sleeperSpacing = std::clamp(tr.sleeperSpacing, 0.2f, 3.0f);
                changed = true;
            }
            if (ImGui::Checkbox("Schotterbett", &tr.ballast)) changed = true;
            helpMarker("Schotterbett unter dem Gleis, wird aus der Gleisform erzeugt (folgt Kurven, Steigung und Ueberhoehung). "
                       "Kein Modell noetig.");
            if (tr.ballast && ImGui::DragFloat("Schotterbreite", &tr.ballastWidth, 0.05f, 2.0f, 8.0f, "%.2f m")) {
                tr.ballastWidth = std::clamp(tr.ballastWidth, 2.0f, 8.0f);
                changed = true;
            }
            if (tr.railModel.empty() && tr.sleeperModel.empty()) {   // altes System nur zeigen, solange es gebraucht wird
                ImGui::TextDisabled("Altes Gleismodell (starre Stuecke)");
                if (modelCombo("Altes Modell", tr.model)) changed = true;
                if (ImGui::DragFloat("Stuecklaenge", &tr.pieceLength, 0.1f, 0.5f, 100.0f, "%.1f m")) {
                    tr.pieceLength = std::max(tr.pieceLength, 0.5f);
                    changed = true;
                }
                helpMarker("So lang ist das alte Gleismodell. Das Gleis wird gleichmaessig mit Stuecken gefuellt.");
            }

            // Auswertung mit Warnschwellen (zu enge / zu steile Stellen werden im Bild rot)
            const bool radiusBad = tr.minRadius() < static_cast<double>(m_minRadiusLimit);
            const bool gradeBad = tr.maxGrade() * 100.0 > static_cast<double>(m_maxGradeLimitPct);
            ImGui::TextDisabled("Laenge %.1f m", tr.length());
            if (tr.minRadius() > 1.0e8) ImGui::TextColored(rgb(74, 222, 128), "Kleinster Radius: gerade");
            else ImGui::TextColored(radiusBad ? rgb(248, 113, 113) : rgb(74, 222, 128), "Kleinster Radius: %.0f m", tr.minRadius());
            ImGui::TextColored(gradeBad ? rgb(248, 113, 113) : rgb(74, 222, 128), "Groesste Steigung: %.1f %%", tr.maxGrade() * 100.0);
            {   // Linientyp: bestimmt den Mindestradius der Pruefung (wie die Linientypen im TSC-Editor)
                const int lt = std::clamp(tr.lineType, 0, Track::kLineTypes - 1);
                if (ImGui::BeginCombo("Linientyp", Track::lineTypeName(lt))) {
                    for (int i = 0; i < Track::kLineTypes; ++i)
                        if (ImGui::Selectable(Track::lineTypeName(i), i == lt)) { tr.lineType = i; changed = true; }
                    ImGui::EndCombo();
                }
                ImGui::DragFloat("Mindestradius dieses Typs", &m_lineMinRadius[lt], 5.0f, 20.0f, 5000.0f, "%.0f m");
                helpMarker("Kurven unter diesem Radius werden rot (Pruefung, Fehlerliste, Kurvenplaner). Voreinstellung: Haupt 300 m, Neben 200 m, "
                           "Gueter/Werk 100 m, Rangier 75 m. Der Wert gilt fuer alle Gleise dieses Typs.");
            }
            {   // Pruefansicht: Gleis nach Eigenschaft einfaerben (Bild und 2D-Karte)
                const char* views[5] = { "Normal", "Kurvenradius", "Steigung", "Ueberhoehung", "Kurventempo" };
                if (ImGui::BeginCombo("Pruefansicht", views[std::clamp(m_trackView, 0, 4)])) {
                    for (int i = 0; i < 5; ++i) if (ImGui::Selectable(views[i], i == m_trackView)) m_trackView = i;
                    ImGui::EndCombo();
                }
                static const char* legend[5] = { "", "gruen = weit, gelb = knapp, rot = unter dem Mindestradius", "gruen = flach, gelb = halbe Grenze, rot = ueber der Grenze",
                                                 "grau = keine, violett = bis 6 Grad", "gruen = ab 120 km/h, rot = 60 km/h oder weniger" };
                if (m_trackView > 0) ImGui::TextDisabled("%s", legend[std::clamp(m_trackView, 0, 4)]);
            }
            ImGui::DragFloat("Warnung ueber Steigung", &m_maxGradeLimitPct, 0.1f, 0.5f, 15.0f, "%.1f %%");
        }
        if (changed) rail.touch(trackSel);

        if (section("Punkte", true)) {
            if (ImGui::BeginChild("##points", ImVec2(0, fs * 7.0f), true)) {
                ImGuiListClipper clipper;
                clipper.Begin(static_cast<int>(tr.points.size()));
                while (clipper.Step()) {
                    for (int i = clipper.DisplayStart; i < clipper.DisplayEnd; ++i) {
                        const glm::dvec3& p = tr.points[i];
                        char label[128];
                        std::snprintf(label, sizeof(label), "%d   %.1f  %.1f  %.1f   %.1f Grad", i, p.x, p.y, p.z, tr.bank(i));
                        ImGui::PushID(i);
                        if (ImGui::Selectable(label, pointSel == i)) pointSel = i;
                        ImGui::PopID();
                    }
                }
            }
            ImGui::EndChild();

            if (pointSel >= 0 && pointSel < static_cast<int>(tr.points.size())) {
                double pos[3] = { tr.points[pointSel].x, tr.points[pointSel].y, tr.points[pointSel].z };
                if (ImGui::DragScalarN("Position", ImGuiDataType_Double, pos, 3, 0.1f)) {
                    tr.points[pointSel] = glm::dvec3(pos[0], pos[1], pos[2]);
                    rail.touch(trackSel);
                }
                float bank = tr.bank(pointSel);
                if (ImGui::DragFloat("Ueberhoehung##punkt", &bank, 0.1f, -20.0f, 20.0f, "%.1f Grad")) {
                    tr.banks.resize(tr.points.size(), 0.0f);
                    tr.banks[pointSel] = bank;
                    rail.touch(trackSel);
                }
                helpMarker("Positiv = Rechtskurve (linke Schiene hoeher), negativ = Linkskurve.");

                const float b4 = (ImGui::GetContentRegionAvail().x - ImGui::GetStyle().ItemSpacing.x * 3.0f) / 4.0f;
                bool doBefore = false, doAfter = false, doDelete = false, doCam = false;
                if (ImGui::Button("Davor", ImVec2(b4, 0))) doBefore = true;
                ImGui::SameLine();
                if (ImGui::Button("Danach", ImVec2(b4, 0))) doAfter = true;
                ImGui::SameLine();
                if (ImGui::Button("Kamera", ImVec2(b4, 0))) doCam = true;
                ImGui::SameLine();
                if (ImGui::Button("Loeschen", ImVec2(b4, 0))) doDelete = true;
                helpMarker("Davor / Danach: neuen Punkt einfuegen. Kamera: Punkt an die Kameraposition setzen.");

                const bool isEnd = pointSel == 0 || pointSel == static_cast<int>(tr.points.size()) - 1;
                ImGui::BeginDisabled(!isEnd);
                bool doSnap = ImGui::Button("An naechstes Gleisende einrasten", ImVec2(-1.0f, 0.0f));
                ImGui::EndDisabled();
                helpMarker("Nur fuer den ersten/letzten Punkt: verbindet das Gleis mit einem Gleisende in 3 m Naehe. Enden am selben Punkt bilden eine Verbindung bzw. Weiche.");

                if (doBefore) insertPointNear(ctx, false);
                if (doAfter)  insertPointNear(ctx, true);
                if (doCam)    { tr.points[pointSel] = ctx.camPos; rail.touch(trackSel); }
                if (doSnap && !snapEndpoint(ctx, trackSel, pointSel)) m_mapStatus = "Kein Gleisende in 3 m Naehe.";
                if (doDelete) deleteSelectedPoint(ctx);
            }
        }

        if (section("Einrasten (Snapping)")) {
            ImGui::Checkbox("Gleis-Snapping", &m_trackSnap);
            helpMarker("Strg+Klick rastet an Gleisenden (und Kontrollpunkten) anderer Gleise ein, mit Vorschau-Ring am Mauszeiger. "
                       "Beim Loslassen eines gezogenen Endpunkts rastet er an ein nahes fremdes Gleisende ein. Das Raster (X/Z) gilt zusaetzlich.");
            ImGui::BeginDisabled(!m_trackSnap);
            ImGui::DragFloat("Fangradius (Bild)", &m_snapPixels, 0.5f, 4.0f, 60.0f, "%.0f px");
            ImGui::DragFloat("Fangdistanz (Ziehen)", &m_snapDist, 0.1f, 0.2f, 20.0f, "%.1f m");
            ImGui::Checkbox("Auch an Kontrollpunkten", &m_snapPoints);
            ImGui::Checkbox("Gerade fortsetzen (Tangente)", &m_snapTangent);
            helpMarker("Neue Punkte am Gleisende werden auf die Verlaengerung der Gleisrichtung gezogen, wenn sie weniger als die "
                       "Toleranz davon abweichen (kein Knick).");
            if (m_snapTangent) ImGui::DragFloat("Tangenten-Toleranz", &m_snapAngle, 0.1f, 0.5f, 20.0f, "%.1f Grad");
            ImGui::EndDisabled();
            ImGui::Checkbox("Raster (X/Z)", &gizmoSnap);
            if (ImGui::Button("Alle Gleisenden verbinden", ImVec2(-1.0f, 0.0f))) joinTrackEnds(ctx);
            helpMarker("Zieht jedes Gleisende, das naeher als die Fangdistanz an einem fremden Gleisende liegt, exakt darauf. "
                       "Ein Undo-Schritt je geaendertem Gleis.");
        }

        if (section("Kurvenplaner (Ecken abrunden)", true)) {
            ImGui::TextDisabled("Eckpunkte setzen: daraus werden Uebergangsbogen + Kreisbogen. Kein Knick, keine 90-Grad-Ecke.");
            ImGui::DragFloat("Wunschradius", &m_roundRadius, 5.0f, 40.0f, 20000.0f, "%.0f m");
            m_roundRadius = std::clamp(m_roundRadius, 40.0f, 20000.0f);
            helpMarker("Gewuenschter Kurvenradius. Ist zwischen zwei Ecken nicht genug Platz, wird der Radius automatisch kleiner. "
                       "Faustregel: Der Bogen beginnt vor der Ecke und endet dahinter, bei 90 Grad und R = 300 m je ca. 325 m. "
                       "Hauptstrecke 300-1000 m, Nebenbahn ab ca. 150 m, Strassenbahn/Werksbahn ab ca. 40 m.");
            if (m_roundRadius < m_minRadiusLimit)
                ImGui::TextColored(rgb(248, 113, 113), "Wunschradius unter der Warnschwelle (%.0f m)", m_minRadiusLimit);
            ImGui::DragFloat("Knicke ignorieren unter", &m_roundIgnoreDeg, 0.1f, 0.1f, 10.0f, "%.1f Grad");
            helpMarker("Kleinere Richtungsaenderungen bleiben einfache Punkte (keine eigene Kurve).");
            ImGui::DragFloat("Mind. Gerade zwischen Boegen", &m_roundMinStraight, 1.0f, 0.0f, 500.0f, "%.0f m");
            helpMarker("Gerade Strecke, die zwischen zwei Boegen mindestens bleiben soll (S-Kurven fahren sich mit etwas Gerade ruhiger).");
            ImGui::TextDisabled("Uebergangsbogen und Ueberhoehung: Einstellungen aus 'Bogen und Gerade' bzw. 'Ueberhoehung'.");
            ImGui::Checkbox("Beim Setzen automatisch abrunden", &m_autoRound);
            helpMarker("Strg+Klick haengt einen Eckpunkt ans Ende an und rundet die vorige Ecke sofort ab. Gilt fuer Gleise, die in "
                       "diesem Modus begonnen wurden oder einen Entwurf haben. Der Entwurf geht verloren, sobald ein Punkt "
                       "von Hand bewegt wird.");

            const bool hasDesign = tr.designValid();
            if (hasDesign) ImGui::TextColored(rgb(74, 222, 128), "Entwurf aktiv: %zu Eckpunkte (gelbe Quadrate im Bild)", tr.design.size());
            else if (tr.points.size() >= 3) ImGui::TextDisabled("Kein Entwurf: die aktuellen Punkte gelten als Eckpunkte.");
            if (m_autoRound && !hasDesign && tr.points.size() > 2)
                ImGui::TextColored(rgb(250, 204, 21), "Auto-Abrunden greift hier erst nach 'Ecken abrunden'.");

            bool doRound = false, doRestore = false, doForget = false;
            ImGui::BeginDisabled(tr.points.size() < 3);
            if (ImGui::Button(hasDesign ? "Neu abrunden (mit diesen Werten)" : "Ecken abrunden", ImVec2(-1.0f, 0.0f))) doRound = true;
            ImGui::EndDisabled();
            if (hasDesign) {
                const float hb = (ImGui::GetContentRegionAvail().x - ImGui::GetStyle().ItemSpacing.x) * 0.5f;
                if (ImGui::Button("Wieder eckig (bearbeiten)", ImVec2(hb, 0))) doRestore = true;
                ImGui::SameLine();
                if (ImGui::Button("Entwurf vergessen", ImVec2(hb, 0))) doForget = true;
                helpMarker("Wieder eckig: die Punkte sind wieder die Eckpunkte, die man verschieben kann. Danach 'Ecken abrunden'. "
                           "Entwurf vergessen: die Kurven bleiben, aber das Gleis wird nicht mehr neu abgerundet.");
            }

            if (doRound) {
                RoundReport rep;
                if (tr.roundCorners(roundSpecFromUi(), &rep)) finishRounding(ctx, trackSel, rep);
                else m_mapStatus = "Kurvenplaner: keine Ecke gefunden (Knicke unter der Schwelle) - nichts geaendert.";
                return;   // tr kann nach touch() veraltet sein
            }
            if (doRestore) {
                if (tr.restoreDesign()) { m_roundReport.clear(); rail.touch(trackSel); m_mapStatus = "Eckpunkte wiederhergestellt."; }
                return;
            }
            if (doForget) { tr.clearDesign(); m_roundReport.clear(); }

            if (m_roundReportTrack == trackSel && !m_roundReport.empty() && hasDesign) {
                ImGui::TextDisabled("Auswertung der Ecken");
                const int shown = std::min(static_cast<int>(m_roundReport.size()), 14);
                for (int i = 0; i < shown; ++i) {
                    const RoundCorner& rc = m_roundReport[i];
                    if (rc.impossible)
                        ImGui::TextColored(rgb(248, 113, 113), "Ecke %d: Knick %.0f Grad - bleibt eckig (zu wenig Platz)", rc.vertex, rc.deflectionDeg);
                    else
                        ImGui::TextColored(rc.tooTight ? rgb(248, 113, 113) : (rc.reduced ? rgb(250, 204, 21) : rgb(74, 222, 128)),
                                           "Ecke %d: Knick %.0f Grad, R %.0f m%s", rc.vertex, rc.deflectionDeg, rc.radius,
                                           rc.tooTight ? " (zu eng)" : (rc.reduced ? " (verkleinert)" : ""));
                }
                if (static_cast<int>(m_roundReport.size()) > shown) ImGui::TextDisabled("... %zu weitere", m_roundReport.size() - static_cast<size_t>(shown));
            }
        }

        if (section("Bogen und Gerade")) {
            ImGui::TextDisabled("Haengt am LETZTEN Punkt des gewaehlten Gleises an (tangential, ohne Knick).");
            ImGui::DragFloat("Radius", &m_curveRadius, 5.0f, 20.0f, 20000.0f, "%.0f m");
            m_curveRadius = std::clamp(m_curveRadius, 20.0f, 20000.0f);
            if (m_curveRadius < m_minRadiusLimit) {
                ImGui::TextColored(rgb(248, 113, 113), "Radius unter der Warnschwelle (%.0f m)", m_minRadiusLimit);
            }
            ImGui::DragFloat("Winkel", &m_curveAngle, 0.5f, 1.0f, 359.0f, "%.1f Grad");
            m_curveAngle = std::clamp(m_curveAngle, 1.0f, 359.0f);
            if (ImGui::RadioButton("Rechts", m_curveRight)) m_curveRight = true;
            ImGui::SameLine();
            if (ImGui::RadioButton("Links", !m_curveRight)) m_curveRight = false;
            ImGui::Checkbox("Uebergangsbogen automatisch", &m_curveTransAuto);
            helpMarker("Klothoide am Anfang und Ende des Bogens: die Kruemmung und die Ueberhoehung steigen langsam an, "
                       "es gibt keinen Ruck. Automatisch: Radius / 6, mindestens 20 m, hoechstens 120 m.");
            if (!m_curveTransAuto) {
                ImGui::DragFloat("Uebergangslaenge", &m_curveTransLen, 1.0f, 0.0f, 300.0f, "%.0f m");
                helpMarker("Laenge je Uebergangsbogen. 0 = kein Uebergangsbogen (reiner Kreisbogen).");
            }
            ImGui::DragFloat("Steigung", &m_curveGradePct, 0.1f, -15.0f, 15.0f, "%.1f %%");
            ImGui::Checkbox("Ueberhoehung aus Entwurfsgeschw.", &m_curveBankAuto);
            if (m_curveBankAuto) ImGui::TextDisabled("Entwurfsgeschwindigkeit %.0f km/h (Abschnitt 'Ueberhoehung')", m_designSpeed);
            else ImGui::DragFloat("Ueberhoehung im Bogen", &m_curveBank, 0.1f, 0.0f, 12.0f, "%.1f Grad");
            ImGui::TextDisabled("Bogenlaenge ca. %.0f m", static_cast<double>(m_curveRadius) * glm::radians(static_cast<double>(m_curveAngle)));

            if (ImGui::Button("Bogen anhaengen", ImVec2(-1.0f, 0.0f))) {
                const size_t before = tr.points.size();
                if (tr.appendCurve(curveSpecFromUi())) {
                    dropNewPointsToTerrain(ctx, tr, before);
                    pointSel = static_cast<int>(tr.points.size()) - 1;
                    rail.touch(trackSel);
                } else {
                    m_mapStatus = "Bogen: das Gleis hat keinen Punkt.";
                }
            }
            ImGui::Separator();
            ImGui::DragFloat("Laenge##gerade", &m_straightLen, 1.0f, 1.0f, 5000.0f, "%.0f m");
            if (ImGui::Button("Gerade anhaengen", ImVec2(-1.0f, 0.0f))) {
                const size_t before = tr.points.size();
                if (tr.appendStraight(static_cast<double>(m_straightLen), static_cast<double>(m_curveGradePct) / 100.0)) {
                    dropNewPointsToTerrain(ctx, tr, before);
                    pointSel = static_cast<int>(tr.points.size()) - 1;
                    rail.touch(trackSel);
                } else {
                    m_mapStatus = "Gerade: das Gleis hat keinen Punkt.";
                }
            }
            helpMarker("Mit Strg+Z rueckgaengig. Die Steigung gilt auch fuer die Gerade.");
        }

        if (section("Ueberhoehung")) {
            ImGui::DragFloat("Entwurfsgeschw.", &m_designSpeed, 1.0f, 20.0f, 300.0f, "%.0f km/h");
            ImGui::DragFloat("Max. Ueberhoehung", &m_maxBankDeg, 0.1f, 0.5f, 12.0f, "%.1f Grad");
            const float bb = (ImGui::GetContentRegionAvail().x - ImGui::GetStyle().ItemSpacing.x) * 0.5f;
            if (ImGui::Button("Automatisch", ImVec2(bb, 0))) {
                tr.banks = tr.suggestBanks(m_designSpeed, m_maxBankDeg);
                rail.touch(trackSel);
            }
            ImGui::SameLine();
            if (ImGui::Button("Zuruecksetzen", ImVec2(bb, 0))) {
                tr.banks.assign(tr.points.size(), 0.0f);
                rail.touch(trackSel);
            }
            helpMarker("Berechnet je Punkt aus Kurvenradius und Entwurfsgeschwindigkeit (Rechtskurve = positiv).");
        }

        if (section("Gelaende")) {
            ImGui::Checkbox("Neue Punkte aufs Gelaende setzen", &m_trackToTerrain);
            ImGui::DragFloat("Hoehe ueber Gelaende", &m_trackHeightOffset, 0.05f, -5.0f, 20.0f, "%.2f m");
            ImGui::BeginDisabled(ctx.terrain.chunkCount() == 0);
            if (ImGui::Button("Alle Punkte dieses Gleises aufs Gelaende", ImVec2(-1.0f, 0.0f))) snapTrackToTerrain(ctx);
            ImGui::EndDisabled();

            ImGui::Separator();
            ImGui::TextDisabled("Gelaende an das Gleis anpassen (Damm / Einschnitt)");
            ImGui::DragFloat("Planumbreite je Seite", &m_fitFlat, 0.1f, 1.0f, 20.0f, "%.1f m");
            helpMarker("So breit (je Seite der Gleisachse) wird das Gelaende eben auf Planumshoehe gelegt. Das Gelaende hat nur "
                       "alle paar Meter einen Hoehenpunkt (siehe Gelaende-Aufloesung), deshalb nicht zu schmal waehlen.");
            ImGui::DragFloat("Boeschung 1 :", &m_fitSlopeRatio, 0.05f, 0.5f, 10.0f, "%.1f");
            helpMarker("Neigung der Boeschung: 1 : 2 = 1 m Hoehe auf 2 m Breite, 1 : 1,5 ist steiler.");
            ImGui::DragFloat("Planum unter Schiene", &m_fitDepth, 0.01f, 0.2f, 2.0f, "%.2f m");
            helpMarker("So tief liegt das Planum unter der Schienenoberkante (Schwelle + Schotter). Das Schotterbett fuellt "
                       "den Raum darueber.");
            ImGui::DragFloat("Max. Reichweite", &m_fitReach, 1.0f, 5.0f, 200.0f, "%.0f m");
            helpMarker("Seitlich weiter als das wird das Gelaende nicht veraendert (sonst bliebe bei sehr hohem Hang eine Kante).");
            ImGui::BeginDisabled(trackSel < 0);
            const float hw2 = (ImGui::GetContentRegionAvail().x - ImGui::GetStyle().ItemSpacing.x) * 0.5f;
            bool fitOne = false, fitAll = false;
            if (ImGui::Button("An dieses Gleis", ImVec2(hw2, 0))) fitOne = true;
            ImGui::SameLine();
            if (ImGui::Button("An alle Gleise", ImVec2(hw2, 0))) fitAll = true;
            ImGui::EndDisabled();
            if (fitOne || fitAll) {
                fitTerrainToTracks(ctx, fitAll);
                return;
            }
        }

        if (section("Streckenbau-Werkzeuge")) {
            ImGui::Checkbox("Gelaende automatisch anpassen", &m_autoFit);
            helpMarker("Nach jeder Aenderung der Gleispunkte (Ziehen, Setzen, Bogen/Gerade anhaengen) wird das Gelaende mit den "
                       "Einstellungen aus 'Gelaende' an das gewaehlte Gleis angepasst. Ein eigener Undo-Schritt.");
            ImGui::DragInt("Glaettungsdurchgaenge", &m_profPasses, 0.2f, 0, 200);
            ImGui::TextDisabled("Steigungsgrenze: %.1f %% (Wert 'Warnung ueber Steigung')", m_maxGradeLimitPct);
            if (ImGui::Button("Hoehenprofil glaetten / Steigung begrenzen", ImVec2(-1.0f, 0.0f))) smoothTrackProfile(ctx);
            helpMarker("Glaettet die Hoehen der Kontrollpunkte und begrenzt die Steigung. Erster und letzter Punkt bleiben stehen. "
                       "Danach 'An dieses Gleis' (Gelaende anpassen), damit Damm/Einschnitt zum neuen Profil passen.");

            ImGui::Separator();
            ImGui::DragFloat("Freiraum Vegetation", &m_vegTrackClear, 0.1f, 0.5f, 50.0f, "%.1f m");
            helpMarker("Abstand zur Gleisachse. Gilt fuer 'Vegetation raeumen' und fuer die Option 'Abstand zum Gleis' des Vegetations-Brushs.");
            const float hwv = (ImGui::GetContentRegionAvail().x - ImGui::GetStyle().ItemSpacing.x) * 0.5f;
            if (ImGui::Button("Raeumen: dieses Gleis", ImVec2(hwv, 0))) clearVegetationAlongTrack(ctx, false);
            ImGui::SameLine();
            if (ImGui::Button("Raeumen: alle Gleise", ImVec2(hwv, 0))) clearVegetationAlongTrack(ctx, true);
            helpMarker("Entfernt Objekte aus der Modell-Liste des Vegetations-Brushs im Freiraum um das Gleis. Mit Strg+Z rueckgaengig.");

            ImGui::Separator();
            ImGui::DragFloat("Gleisabstand", &m_parDist, 0.05f, 2.5f, 30.0f, "%.2f m");
            ImGui::DragInt("Anzahl Parallelgleise", &m_parCount, 0.1f, 1, 6);
            ImGui::Checkbox("Rechts (in Fahrtrichtung)", &m_parRight);
            if (ImGui::Button("Parallelgleis erzeugen", ImVec2(-1.0f, 0.0f))) createParallelTracks(ctx);
            helpMarker("Kopiert das gewaehlte Gleis seitlich versetzt (gleiche Punktzahl, Modelle und Ueberhoehung). Bei engen Kurven danach den Radius pruefen. Ein Undo-Schritt je Gleis.");
        }

        if (section("Verbindungen und Weichen")) {
            bool any = false;
            for (int ji = 0; ji < static_cast<int>(rail.junctions.size()); ++ji) {
                const Junction& j = rail.junctions[ji];
                bool mine = false;
                for (const TrackEnd& te : j.ends) if (te.track == trackSel) mine = true;
                if (!mine) continue;
                any = true;
                ImGui::PushID(ji);
                if (j.branches.size() >= 2) {
                    ImGui::Text("Weiche (%zu Gleise), Abzweig %d von %zu aktiv", j.ends.size(), j.active + 1, j.branches.size());
                    ImGui::SameLine();
                    if (ImGui::SmallButton("Umstellen")) { rail.toggleSwitch(static_cast<size_t>(ji)); ++m_serial; }
                } else {
                    ImGui::Text("Verbindung (%zu Gleise)", j.ends.size());
                }
                ImGui::PopID();
            }
            if (!any) ImGui::TextDisabled("Keine Verbindung. Gleisenden am selben Punkt verbinden sich automatisch.");

            ImGui::Separator();
            ImGui::TextDisabled("Weiche anlegen (Einstellungen gelten fuer beide Wege)");
            if (ImGui::RadioButton("Abzweig rechts", m_switchRight)) m_switchRight = true;
            ImGui::SameLine();
            if (ImGui::RadioButton("Abzweig links", !m_switchRight)) m_switchRight = false;
            ImGui::DragFloat("Abzweigradius", &m_switchRadius, 5.0f, 50.0f, 2000.0f, "%.0f m");
            helpMarker("Das mitgelieferte Weichenmodell passt zu R = 190 m (Herzstueck 1:9) und 30 m Laenge. "
                       "Bei anderen Radien weicht das Modell vom Gleis ab.");
            ImGui::DragFloat("Abzweiglaenge", &m_switchBranchLen, 1.0f, 10.0f, 500.0f, "%.0f m");
            ImGui::DragFloat("Gerade Laenge", &m_switchStraightLen, 1.0f, 10.0f, 500.0f, "%.0f m");
            const float bw2 = (ImGui::GetContentRegionAvail().x - ImGui::GetStyle().ItemSpacing.x) * 0.5f;
            bool atEndPressed = false, atStartPressed = false;
            if (ImGui::Button("Am Gleisende", ImVec2(bw2, 0))) atEndPressed = true;
            ImGui::SameLine();
            if (ImGui::Button("Am Gleisanfang", ImVec2(bw2, 0))) atStartPressed = true;
            helpMarker("Legt zwei neue Gleise an, die genau am Gleisende beginnen: ein gerades und einen Abzweig. "
                       "Zusammen mit dem gewaehlten Gleis ergibt das eine Weiche (Umstellen: Shift+Klick oder Taste T).");

            ImGui::Separator();
            ImGui::Checkbox("Weiche per Klick auf ein Gleis setzen", &m_switchPlaceMode);
            helpMarker("Klick auf eine beliebige Stelle eines Gleises: das Gleis wird dort geteilt und ein Abzweig angelegt "
                       "(mind. 8 m vom Gleisende). Esc beendet. Mit Strg+Z rueckgaengig.");
            if (m_switchPlaceMode) {
                if (ImGui::RadioButton("Abzweig in Streckenrichtung", m_switchForward)) m_switchForward = true;
                ImGui::SameLine();
                if (ImGui::RadioButton("gegen Streckenrichtung", !m_switchForward)) m_switchForward = false;
                ImGui::TextColored(rgb(250, 224, 80), "Klicke auf ein Gleis in der Welt.");
            }

            ImGui::Separator();
            if (modelCombo("Weichenmodell rechts", rail.switchModelRight)) { rail.touch(); ++m_serial; }
            if (modelCombo("Weichenmodell links", rail.switchModelLeft))  { rail.touch(); ++m_serial; }
            helpMarker("Modelle fuer Weichen (Ursprung = Zungenspitze, +Z in Fahrtrichtung, 30 m lang). 'Rechts' zweigt nach -X ab. "
                       "Leer = keine Weichenmodelle, die Gleise werden dann normal gezeichnet.");

            if (atEndPressed || atStartPressed) {
                createSwitchAt(ctx, atEndPressed);
                return;   // tr ist nach dem Anlegen ungueltig
            }
        }

        if (section("Entlang des Gleises setzen")) {
            modelCombo("Objekt", m_alongModel);
            ImGui::DragFloat("Abstand", &m_alongSpacing, 0.5f, 0.5f, 500.0f, "%.1f m");
            ImGui::DragFloat("Start bei", &m_alongStart, 1.0f, 0.0f, 100000.0f, "%.0f m");
            ImGui::DragFloat("Seitenabstand", &m_alongOffset, 0.05f, -50.0f, 50.0f, "%.2f m");
            ImGui::DragFloat("Hoehe", &m_alongHeight, 0.05f, -20.0f, 50.0f, "%.2f m");
            ImGui::DragFloat("Drehung", &m_alongYaw, 1.0f, -180.0f, 180.0f, "%.0f Grad");
            ImGui::Checkbox("Beide Seiten", &m_alongBoth);
            if (!m_alongBoth) { ImGui::SameLine(); ImGui::Checkbox("Rechts", &m_alongRight); }
            ImGui::Checkbox("Aufs Gelaende setzen", &m_alongToTerrain);
            ImGui::BeginDisabled(m_alongModel.empty());
            if (ImGui::Button("Platzieren", ImVec2(-1.0f, 0.0f))) placeAlongTrack(ctx);
            ImGui::EndDisabled();
            helpMarker("Setzt Objekte (z.B. Fahrleitungsmasten, Zaeune) im gleichen Abstand entlang des gewaehlten Gleises. Mit Strg+Z rueckgaengig.");
        }
    }

    // ------------------------------------------------------------------ Zug-Tab
    void tabTrain(EditorContext& ctx) {
        RailWorld& rail = ctx.rail;
        TrainConfig& tc = rail.train;
        Train& tr = ctx.train;
        const float fs = ImGui::GetFontSize();
        if (!m_glbScanned) scanModels(ctx.baseDir);
        char buf[64];

        sectionHeader("Status");
        if (!tr.valid()) {
            ImGui::TextColored(rgb(251, 191, 36), tc.cars.empty() ? "Keine Wagen definiert" : "Zug steht auf keinem Gleis");
        } else {
            ImGui::TextColored(rgb(74, 222, 128), "Gleis %d, %.0f m", tr.trackIndex(), tr.position());
            ImGui::TextDisabled("Laenge %.0f m, Masse %.0f t", tr.length(), tr.mass() / 1000.0);
        }
        const float kmh = static_cast<float>(tr.speed()) * 3.6f;
        std::snprintf(buf, sizeof(buf), "%.1f km/h", kmh);
        ImGui::ProgressBar(std::min(std::abs(kmh) / std::max(tc.maxSpeed * 3.6f, 1.0f), 1.0f), ImVec2(-1.0f, fs * 1.8f), buf);

        if (section("Platzieren", !tr.valid())) {
            ImGui::DragScalar("Start (m)", ImGuiDataType_Double, &rail.trainS, 1.0f);
            rail.trainS = std::max(rail.trainS, 0.0);
            ImGui::BeginDisabled(trackSel < 0 || tc.cars.empty());
            if (ImGui::Button("Zug auf gewaehltes Gleis setzen", ImVec2(-1.0f, 0.0f))) {
                rail.trainTrack = trackSel;
                tr.reset(rail);
            }
            ImGui::EndDisabled();
            ImGui::TextDisabled("Gleis im Tab 'Gleis' waehlen, dann hier setzen. Start = Position der Zugspitze.");
        }

        if (section("Steuerung", true)) {
            std::snprintf(buf, sizeof(buf), "Gas %.0f%%", std::abs(ctx.throttle) * 100.0f);
            ImGui::ProgressBar(std::abs(ctx.throttle), ImVec2(-1.0f, 0.0f), ctx.throttle < 0.0f ? "Rueckwaerts" : buf);
            std::snprintf(buf, sizeof(buf), "Bremse %.0f%%", ctx.brake * 100.0f);
            ImGui::ProgressBar(ctx.brake, ImVec2(-1.0f, 0.0f), buf);
            ImGui::Checkbox("Fuehrerstand-Kamera (C)", &ctx.cabCamera);
            ImGui::TextDisabled("Pfeil hoch/runter = Gas/Rueckwaerts, Leertaste = Bremse, T = naechste Weiche umstellen");
        }

        if (section("Antrieb")) {
            float v = tc.maxTractiveForce / 1000.0f;
            if (ImGui::DragFloat("Anfahrzugkraft", &v, 1.0f, 10.0f, 3000.0f, "%.0f kN")) tc.maxTractiveForce = v * 1000.0f;
            v = tc.maxPower / 1000.0f;
            if (ImGui::DragFloat("Leistung", &v, 10.0f, 100.0f, 30000.0f, "%.0f kW")) tc.maxPower = v * 1000.0f;
            v = tc.maxBrakeForce / 1000.0f;
            if (ImGui::DragFloat("Bremskraft", &v, 1.0f, 10.0f, 3000.0f, "%.0f kN")) tc.maxBrakeForce = v * 1000.0f;
            v = tc.maxSpeed * 3.6f;
            if (ImGui::DragFloat("Hoechstgeschw.", &v, 1.0f, 10.0f, 400.0f, "%.0f km/h")) tc.maxSpeed = v / 3.6f;
            ImGui::DragFloat("Haftreibung", &tc.adhesion, 0.01f, 0.05f, 1.0f, "%.2f");
            helpMarker("Begrenzt Zug- und Bremskraft (Trocken ~0.3, nass ~0.15).");
            ImGui::DragFloat("Kupplungsabstand", &tc.couplingGap, 0.05f, 0.0f, 5.0f, "%.2f m");

            // Abgeleitete Werte (grobe Naeherung: Kraft / Gesamtmasse, begrenzt durch die Haftung der angetriebenen Wagen)
            float totalMass = 0.0f, poweredMass = 0.0f;
            for (const CarConfig& c : tc.cars) { totalMass += c.mass; if (c.powered) poweredMass += c.mass; }
            if (totalMass > 1.0f) {
                constexpr float g = 9.81f;
                const float usableF = std::min(tc.maxTractiveForce, tc.adhesion * poweredMass * g);
                float a = tc.maxTractiveForce / totalMass;
                ImGui::Separator();
                if (ImGui::DragFloat("Anfahrbeschleunigung", &a, 0.01f, 0.05f, 3.0f, "%.2f m/s2"))
                    tc.maxTractiveForce = std::clamp(a * totalMass, 10000.0f, 3000000.0f);
                helpMarker("Anfahrzugkraft / Gesamtmasse. Aendern setzt die Anfahrzugkraft passend zur Masse aller Wagen.");
                ImGui::TextDisabled("Nutzbar (Haftgrenze): %.2f m/s2, Bremsen: %.2f m/s2", usableF / totalMass,
                                    std::min(tc.maxBrakeForce, tc.adhesion * totalMass * g) / totalMass);
                ImGui::TextDisabled("Gesamtmasse %.0f t, angetrieben %.0f t", totalMass / 1000.0f, poweredMass / 1000.0f);
            }
        }

        if (section("Wagen", true)) {
            int removeIdx = -1;
            for (int i = 0; i < static_cast<int>(tc.cars.size()); ++i) {
                CarConfig& c = tc.cars[i];
                ImGui::PushID(i);
                // Kurzinfo im Titel; "###car" haelt die ID stabil, auch wenn sich die Werte aendern
                std::snprintf(buf, sizeof(buf), "Wagen %d   %.0f m  %.0f t%s###car", i + 1, c.length, c.mass / 1000.0f,
                              c.powered ? "  (Antrieb)" : "");
                if (ImGui::TreeNodeEx(buf, tc.cars.size() <= 2 ? ImGuiTreeNodeFlags_DefaultOpen : ImGuiTreeNodeFlags_None)) {
                    modelCombo("Modell", c.model);
                    ImGui::DragFloat("Laenge", &c.length, 0.1f, 1.0f, 60.0f, "%.1f m");
                    c.bogieSpacing = std::min(c.bogieSpacing, c.length);
                    ImGui::DragFloat("Drehgestell-Abstand", &c.bogieSpacing, 0.1f, 0.0f, c.length, "%.1f m");
                    float t = c.mass / 1000.0f;
                    if (ImGui::DragFloat("Masse", &t, 0.5f, 0.1f, 500.0f, "%.1f t")) c.mass = t * 1000.0f;
                    ImGui::Checkbox("Angetrieben", &c.powered);
                    if (ImGui::Button("Wagen entfernen")) removeIdx = i;
                    ImGui::TreePop();
                }
                ImGui::PopID();
            }
            if (removeIdx >= 0) tc.cars.erase(tc.cars.begin() + removeIdx);
            if (ImGui::Button("Wagen hinzufuegen", ImVec2(-1.0f, 0.0f))) tc.cars.push_back(tc.cars.empty() ? CarConfig() : tc.cars.back());
            ImGui::TextDisabled("Wagenmodell: Ursprung = Wagenmitte, Front = +Z. Der erste Wagen ist vorne.");
        }

        if (section("Zug-Bibliothek (Ordner train/)", true)) {
            if (!m_trainScanned) { m_trainDefs = trainlib::scan(ctx.baseDir); m_trainScanned = true; }
            ImGui::TextDisabled("Pro Zug: <Name>.glb (Modell) + <Name>.json (Gewicht, Antrieb, Bremse, ...) im Ordner train/ neben der .exe.");

            if (m_trainDefs.empty()) {
                ImGui::TextDisabled("Noch keine Zuege vorhanden.");
            } else if (ImGui::BeginListBox("##trainlist", ImVec2(-1.0f, fs * 6.0f))) {
                for (int i = 0; i < static_cast<int>(m_trainDefs.size()); ++i) {
                    const trainlib::Entry& e = m_trainDefs[i];
                    std::string label = e.name + (e.name != e.stem ? "  (" + e.stem + ".json)" : std::string()) + (e.ok ? "" : "  (defekt)") + "##t" + std::to_string(i);
                    if (ImGui::Selectable(label.c_str(), i == m_trainSel)) m_trainSel = i;
                }
                ImGui::EndListBox();
            }
            if (m_trainSel >= static_cast<int>(m_trainDefs.size())) m_trainSel = -1;

            ImGui::BeginDisabled(m_trainSel < 0 || !m_trainDefs[m_trainSel].ok);
            if (ImGui::Button("In Map laden", ImVec2(ImGui::GetContentRegionAvail().x * 0.6f, 0.0f))) {
                TrainConfig loaded;
                std::string nm, err;
                if (trainlib::load(m_trainDefs[m_trainSel].path, loaded, &nm, &err)) {
                    tc = loaded;
                    if (rail.trainTrack >= 0) tr.reset(rail);
                    m_trainStatus = "Zug geladen: " + nm + " (" + std::to_string(tc.cars.size()) + " Wagen)";
                    m_trainStatusError = false;
                } else {
                    m_trainStatus = "Konnte nicht geladen werden: " + err;
                    m_trainStatusError = true;
                }
            }
            ImGui::EndDisabled();
            ImGui::SameLine();
            if (ImGui::Button("Neu einlesen", ImVec2(-1.0f, 0.0f))) { m_trainDefs = trainlib::scan(ctx.baseDir); scanModels(ctx.baseDir); m_trainSel = -1; }
            helpMarker("Liest den Ordner train/ und die Modell-Liste neu ein (nach dem Kopieren neuer Dateien).");

            sectionHeader("Speichern / Neu anlegen");
            ImGui::InputText("Dateiname", m_trainName, sizeof(m_trainName));
            const std::string stem = trainlib::sanitizeName(m_trainName);
            if (!stem.empty()) {
                std::error_code ec;
                if (std::filesystem::exists(trainlib::folderPath(ctx.baseDir) + "/" + stem + ".json", ec))
                    ImGui::TextColored(rgb(251, 191, 36), "%s.json existiert und wird ueberschrieben", stem.c_str());
            }
            ImGui::BeginDisabled(stem.empty() || tc.cars.empty());
            if (ImGui::Button("Aktuellen Zug speichern", ImVec2(-1.0f, 0.0f))) {
                if (trainlib::save(ctx.baseDir, stem, m_trainName, tc)) {
                    m_trainStatus = "Gespeichert: train/" + stem + ".json";
                    m_trainStatusError = false;
                    m_trainDefs = trainlib::scan(ctx.baseDir);
                    for (int i = 0; i < static_cast<int>(m_trainDefs.size()); ++i) if (m_trainDefs[i].stem == stem) m_trainSel = i;
                } else {
                    m_trainStatus = "Speichern fehlgeschlagen (Ordner train/ beschreibbar?)";
                    m_trainStatusError = true;
                }
            }
            ImGui::EndDisabled();

            modelCombo("Modell", m_trainNewModel);
            ImGui::BeginDisabled(m_trainNewModel.empty() || stem.empty());
            if (ImGui::Button("Neuen Zug aus Modell anlegen", ImVec2(-1.0f, 0.0f))) {
                if (trainlib::save(ctx.baseDir, stem, m_trainName, trainlib::makeFromModel(m_trainNewModel))) {
                    m_trainStatus = "Angelegt: train/" + stem + ".json (Standardwerte, jetzt laden und anpassen)";
                    m_trainStatusError = false;
                    m_trainDefs = trainlib::scan(ctx.baseDir);
                    for (int i = 0; i < static_cast<int>(m_trainDefs.size()); ++i) if (m_trainDefs[i].stem == stem) m_trainSel = i;
                } else {
                    m_trainStatus = "Anlegen fehlgeschlagen (Ordner train/ beschreibbar?)";
                    m_trainStatusError = true;
                }
            }
            ImGui::EndDisabled();
            helpMarker("Legt <Dateiname>.json mit Standardwerten fuer ein Modell an. Danach laden, in den Bereichen Antrieb und Wagen anpassen und wieder speichern.");
            if (!m_trainNewModel.empty() && m_trainNewModel.rfind(std::string(trainlib::kFolder) + "/", 0) != 0)
                ImGui::TextDisabled("Tipp: Modelle von Spielerzuegen am besten in den Ordner train/ legen.");
            if (!m_trainStatus.empty()) ImGui::TextColored(m_trainStatusError ? rgb(248, 113, 113) : rgb(74, 222, 128), "%s", m_trainStatus.c_str());
        }
    }

    // ------------------------------------------------------------------ Physik-Tab
    void tabPhysics(EditorContext& ctx) {
        PhysicsWorld& pw = ctx.physics;
        PhysicsDebugDraw& dd = ctx.physDraw;
        Train& tr = ctx.train;
        const TrainConfig& tc = ctx.rail.train;

        sectionHeader("Status");
        if (pw.ready()) ImGui::TextColored(rgb(74, 222, 128), "Jolt-Welt laeuft");
        else            ImGui::TextColored(rgb(248, 113, 113), "Jolt-Welt nicht gestartet");
        ImGui::TextDisabled("Gleis-Collider: %d, Wagen-Collider: %d", pw.trackBodyCount(), pw.carBodyCount());
        if (!dd.available()) ImGui::TextColored(rgb(251, 191, 36), "Anzeige nicht verfuegbar: Jolt ohne JPH_DEBUG_RENDERER gebaut");
        ImGui::BeginDisabled(!dd.available() || !pw.ready());
        ImGui::Checkbox("Collider anzeigen (F3)", &dd.settings.enabled);
        ImGui::EndDisabled();
        helpMarker("Solange die Anzeige aus ist, werden keine Collider gebaut und die Physik kostet nichts. Der Zug faehrt mit der Schienenphysik, die Collider sind nur ein Spiegelbild.");

        if (section("Anzeige", true)) {
            ImGui::BeginDisabled(!dd.settings.enabled);
            ImGui::Checkbox("Gleis-Collider##show", &physTracks);   // "##show": sonst gleiche ID wie die Ueberschrift unten
            ImGui::Checkbox("Wagen-Collider##show", &physCars);
            ImGui::Checkbox("Kollisionsformen (Drahtgitter)", &dd.settings.bodies);
            ImGui::Checkbox("Constraints", &dd.settings.constraints);
            ImGui::Checkbox("Bounding-Boxen", &dd.settings.boundingBox);
            ImGui::Checkbox("Schwerpunkt-Achsen", &dd.settings.comAxes);
            ImGui::Checkbox("Geschwindigkeiten", &dd.settings.velocity);
            ImGui::Checkbox("Tiefentest", &dd.settings.depthTest);
            helpMarker("Aus: Linien sind immer sichtbar, auch durch Gelaende und Modelle.");

            ImGui::Checkbox("Eigene Linienfarbe", &dd.settings.customColor);
            helpMarker("Aus: Jolt faerbt nach Bewegungsart (Gleise grau, Wagen gruen). Auf dunklem Untergrund schlecht zu sehen.");
            ImGui::BeginDisabled(!dd.settings.customColor);
            ImGui::ColorEdit3("Farbe##phys", dd.settings.color, ImGuiColorEditFlags_NoInputs | ImGuiColorEditFlags_PickerHueWheel);
            struct Preset { const char* name; float r, g, b; };
            static const Preset presets[] = { {"Gelb", 1.0f, 0.85f, 0.1f}, {"Cyan", 0.1f, 0.9f, 1.0f}, {"Weiss", 1.0f, 1.0f, 1.0f},
                                              {"Magenta", 1.0f, 0.2f, 0.9f}, {"Orange", 1.0f, 0.5f, 0.05f} };
            for (size_t i = 0; i < sizeof(presets) / sizeof(presets[0]); ++i) {
                if (i > 0) ImGui::SameLine();
                if (ImGui::SmallButton(presets[i].name)) { dd.settings.color[0] = presets[i].r; dd.settings.color[1] = presets[i].g; dd.settings.color[2] = presets[i].b; }
            }
            ImGui::EndDisabled();
            ImGui::EndDisabled();
        }

        if (section("Gleis-Collider (Spline)")) {
            if (!ImGui::IsAnyItemActive()) { m_uiTrackRadius = pw.trackRadius; m_uiSegLen = pw.segmentLength; m_uiGauge = pw.gauge; }
            ImGui::DragFloat("Radius um die Kamera", &m_uiTrackRadius, 5.0f, 50.0f, 1000.0f, "%.0f m");
            if (ImGui::IsItemDeactivatedAfterEdit()) pw.trackRadius = m_uiTrackRadius;
            helpMarker("Nur Gleisabschnitte in diesem Umkreis bekommen Collider (max. 6000 Bodies). Groesser = mehr Aufwand beim Neuaufbau.");
            ImGui::DragFloat("Abschnittslaenge", &m_uiSegLen, 1.0f, 8.0f, 128.0f, "%.0f m");
            if (ImGui::IsItemDeactivatedAfterEdit()) { pw.segmentLength = m_uiSegLen; pw.invalidateTracks(); }
            helpMarker("Der Spline-Collider folgt dem Gleis als durchgehendes Netz (alle 2 m ein Querschnitt). Pro Abschnitt gibt es einen Body: kuerzer = mehr Bodies, aber schneller neu gebaut.");
            ImGui::DragFloat("Spurweite", &m_uiGauge, 0.005f, 0.6f, 2.0f, "%.3f m");
            if (ImGui::IsItemDeactivatedAfterEdit()) { pw.gauge = m_uiGauge; pw.invalidateTracks(); }
            if (ImGui::Button("Gleis-Collider neu bauen", ImVec2(-1.0f, 0.0f))) pw.invalidateTracks();
        }

        if (section("Zugphysik", true)) {
            if (tr.valid()) {
                ImGui::TextDisabled("Geschwindigkeit %.1f km/h, Masse %.0f t, Laenge %.0f m", tr.speed() * 3.6, tr.mass() / 1000.0, tr.length());
            } else {
                ImGui::TextDisabled("Zug steht auf keinem Gleis.");
            }
            ImGui::TextDisabled("Antrieb, Bremse, Masse und Haftung stellst du im Tab 'Zug' ein oder ueber die Zug-Bibliothek (Ordner train/).");
        }

        if (section("Physik-Teile der Wagenmodelle", true)) {
            std::vector<std::string> seen;
            for (const CarConfig& c : tc.cars) {
                if (c.model.empty() || std::find(seen.begin(), seen.end(), c.model) != seen.end()) continue;
                seen.push_back(c.model);
                ImGui::TextUnformatted(c.model.c_str());
                const ModelPhysics* mp = tr.modelPhysics(c.model);
                if (!mp || mp->empty()) {
                    ImGui::TextDisabled("  keine Kuerzel-Teile: Standardformen (ein Kasten + zwei Kugeln)");
                } else {
                    ImGui::TextDisabled("  COL %zu, HULL %zu, BOGIE %zu, WHEEL %zu, PANTO %zu, NOCOL %zu",
                                        mp->count(PartKind::Box), mp->count(PartKind::Hull), mp->count(PartKind::Bogie),
                                        mp->count(PartKind::Wheel), mp->count(PartKind::Panto), mp->count(PartKind::NoCol));
                    if (mp->hasBogies) ImGui::TextDisabled("  Drehgestellabstand aus dem Modell: %.2f m", mp->bogieSpacing);
                }
            }
            if (seen.empty()) ImGui::TextDisabled("Keine Wagenmodelle gesetzt.");
            ImGui::Spacing();
            ImGui::TextDisabled("Kuerzel am Anfang des Objektnamens in Blender (danach _ - . oder Leerzeichen):");
            ImGui::TextDisabled("COL_ Kollisionsbox, HULL_ Huelle (beide unsichtbar), BOGIE_ Drehgestell, WHEEL_ Rad, PANTO_ Stromabnehmer, NOCOL_ nur Anzeige.");
        }
    }

    // ------------------------------------------------------------------ Gelaende-Tab
    // ---- Externe Skripte (Knopf im Editor) ----
    std::string findTool(const EditorContext& ctx, const char* name) const {
        namespace fs = std::filesystem;
        std::error_code ec;
        const fs::path base(ctx.baseDir);
        const fs::path cands[] = { base / "tools" / name, base / name, base.parent_path() / "tools" / name, fs::current_path(ec) / "tools" / name };
        for (const fs::path& c : cands) if (fs::is_regular_file(c, ec)) return c.string();
        return std::string();
    }

    void scanImages(const std::string& baseDir) {
        m_imgFiles.clear();
        namespace fs = std::filesystem;
        std::error_code ec;
        const fs::path dir = fs::path(baseDir) / "heightmaps";
        if (fs::is_directory(dir, ec))
            for (const auto& en : fs::directory_iterator(dir, ec)) {
                if (!en.is_regular_file()) continue;
                const std::string ext = terrainimport::lower(en.path().extension().string());
                if (ext == ".tif" || ext == ".tiff" || ext == ".png" || ext == ".jpg" || ext == ".jpeg") m_imgFiles.push_back(en.path().filename().string());
            }
        std::sort(m_imgFiles.begin(), m_imgFiles.end());
        m_imgScanned = true;
    }

    void startTextureTiles(EditorContext& ctx) {
        const std::string script = findTool(ctx, "terrain_textur_kacheln.py");
        if (script.empty()) { m_mapStatus = "terrain_textur_kacheln.py nicht gefunden - in den Ordner tools/ neben die Assets legen."; return; }
        const std::filesystem::path p(m_imgPath);
        const std::string img = p.is_absolute() ? std::string(m_imgPath) : (std::filesystem::path(ctx.baseDir) / "heightmaps" / p).string();
        if (!std::filesystem::is_regular_file(img)) { m_mapStatus = "Bild nicht gefunden: " + img; return; }
        const std::vector<std::string> args = { img, ctx.mapPath, "--texels", std::to_string(m_texTexels), "--chunk", std::to_string(ctx.terrain.chunkSize()) };
        if (m_tool.start(ToolRunner::pythonCommand(script, args))) { m_toolKind = 2; m_mapStatus = "Kachel-Texturen werden erzeugt ..."; }
    }

    // Jeden Frame: Ist ein Skript fertig geworden, Ergebnis verwenden
    void pollTool(EditorContext& ctx) {
        if (!m_tool.takeFinished()) return;
        const int code = m_tool.exitCode();
        const char* hint = code == 127 ? " (Python 3 nicht gefunden?)" : "";
        if (m_toolKind == 2) {
            if (code == 0) { ctx.terrain.reloadChunkTextures(); m_mapStatus = "Kachel-Texturen erzeugt und neu eingelesen."; }
            else m_mapStatus = std::string("Kachel-Texturen fehlgeschlagen") + hint + " (Pillow installiert? Protokoll im Gelaende-Tab).";
        }
    }

    // Laufanzeige und letzte Zeilen der Skript-Ausgabe
    void drawToolLog() {
        if (m_tool.running()) ImGui::TextColored(rgb(250, 204, 21), "Skript laeuft ... (kann einige Minuten dauern)");
        const std::string out = m_tool.output();
        if (out.empty()) return;
        std::vector<std::string> lines;
        size_t b = 0;
        while (b < out.size()) {
            size_t e2 = out.find('\n', b);
            if (e2 == std::string::npos) e2 = out.size();
            if (e2 > b) lines.push_back(out.substr(b, e2 - b));
            b = e2 + 1;
        }
        const size_t from = lines.size() > 8 ? lines.size() - 8 : 0;
        for (size_t i = from; i < lines.size(); ++i) ImGui::TextDisabled("%s", lines[i].c_str());
        if (!m_tool.running() && m_tool.exitCode() != 0) ImGui::TextColored(rgb(248, 113, 113), "Beendet mit Fehlercode %d", m_tool.exitCode());
    }

    void ensureGeoRef(EditorContext& ctx) {
        if (m_geoRefMap == ctx.mapPath) return;
        m_geoRefMap = ctx.mapPath;
        m_geoRef = geo::GeoRef();
        geo::loadGeoRef(ctx.mapPath + "/terrain/georef.json", m_geoRef);
    }

    // ---- 2D-Karte (Taste 9), Linientypen, Pruefansicht ----
    float minRadiusOf(const Track& tr) const { return m_lineMinRadius[std::clamp(tr.lineType, 0, Track::kLineTypes - 1)]; }
    // Die Warngrenze "m_minRadiusLimit" folgt dem Linientyp des gewaehlten Gleises
    void syncMinRadius(EditorContext& ctx) {
        if (trackSel >= 0 && trackSel < static_cast<int>(ctx.rail.tracks.size())) m_minRadiusLimit = minRadiusOf(ctx.rail.tracks[trackSel]);
    }

    void rebuildOverview(EditorContext& ctx, bool keepView = false) {
        TerrainOverview o;
        if (ctx.terrain.buildOverview(static_cast<double>(m_ovCell), o)) m_ov = std::move(o);
        else m_ov = TerrainOverview();
        m_ovDirty = false;
        if (!keepView) m_mapFit = true;
    }

    // Kamera zu einer Stelle der Karte (von oben, Gelaende dort wird sofort geladen)
    void jumpCameraTo(EditorContext& ctx, double x, double z) {
        ctx.terrain.stream(glm::dvec3(x, 0.0, z), ctx.map.loadRadius, ctx.map.unloadRadius, true);
        double y = ctx.camPos.y - 300.0;
        ctx.terrain.heightAt(x, z, y);
        ctx.camPos = glm::dvec3(x, y + 300.0, z + 200.0);
        m_mapStatus = "Kamera von der 2D-Karte aus versetzt.";
    }

    static ImU32 lerpCol(float t, int r0, int g0, int b0, int r1, int g1, int b1) {
        t = std::clamp(t, 0.0f, 1.0f);
        return IM_COL32(static_cast<int>(r0 + (r1 - r0) * t), static_cast<int>(g0 + (g1 - g0) * t), static_cast<int>(b0 + (b1 - b0) * t), 255);
    }
    // 0 = gut (gruen), 0,5 = grenzwertig (gelb), 1 = schlecht (rot)
    static ImU32 goodBad(float t) {
        t = std::clamp(t, 0.0f, 1.0f);
        return t < 0.5f ? lerpCol(t * 2.0f, 74, 222, 128, 250, 204, 21) : lerpCol((t - 0.5f) * 2.0f, 250, 204, 21, 239, 68, 68);
    }

    // Farbe eines Gleisstuecks in der Pruefansicht (0 = normale Farbe)
    ImU32 trackViewColor(const Track& tr, size_t i, ImU32 normal) const {
        switch (m_trackView) {
            case 1: {   // Kurvenradius
                const float R = tr.radiusAt(i), mn = minRadiusOf(tr);
                if (R > 1.0e8f) return IM_COL32(74, 222, 128, 255);
                return goodBad(1.0f - (R - mn) / (mn * 1.5f));
            }
            case 2: {   // Steigung
                const float g = std::abs(tr.gradeAt(i > 0 ? i - 1 : 0)) * 100.0f;
                return goodBad(g / std::max(m_maxGradeLimitPct, 0.1f));
            }
            case 3: {   // Ueberhoehung
                const float b = std::abs(tr.bankAt(i));
                return b < 0.05f ? IM_COL32(140, 150, 165, 255) : lerpCol(b / 6.0f, 147, 197, 253, 192, 38, 211);
            }
            case 4: {   // empfohlene Kurvengeschwindigkeit
                const double v = tr.curveSpeedLimit(tr.stationAt(i)) * 3.6;
                if (v > 1000.0) return IM_COL32(74, 222, 128, 255);
                return goodBad(static_cast<float>(1.0 - (v - 60.0) / 60.0));
            }
            default: return normal;
        }
    }

    void drawMap2D(EditorContext& ctx) {
        if (toggleMap2D) {
            toggleMap2D = false;
            m_map2d = !m_map2d;
            if (m_map2d && (m_ovDirty || !m_ov.valid)) rebuildOverview(ctx);
        }
        if (!m_map2d) return;
        if (m_ovDirty && m_ov.valid) rebuildOverview(ctx, true);   // Gelaende wurde veraendert (Malen, Anpassen, Import): Karte nachziehen, Ansicht bleibt
        ImGuiIO& io = ImGui::GetIO();
        ImGui::SetNextWindowSize(ImVec2(940.0f, 660.0f), ImGuiCond_FirstUseEver);
        bool open = true;
        if (ImGui::Begin("2D-Karte", &open, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse)) {
            ImGui::TextDisabled("Ziehen: verschieben | Mausrad: zoomen | Strg+Klick: Kamera dorthin | Taste 9: ein/aus");
            ImGui::SameLine();
            if (ImGui::SmallButton("Neu berechnen")) rebuildOverview(ctx);
            ImGui::SameLine();
            if (ImGui::SmallButton("Alles zeigen")) m_mapFit = true;
            const ImVec2 p0 = ImGui::GetCursorScreenPos();
            ImVec2 size = ImGui::GetContentRegionAvail();
            size.x = std::max(size.x, 120.0f);
            size.y = std::max(size.y, 120.0f);
            const ImVec2 p1(p0.x + size.x, p0.y + size.y);
            ImGui::InvisibleButton("##map2dcanvas", size, ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonMiddle);
            const bool hovered = ImGui::IsItemHovered();
            ImDrawList* dl = ImGui::GetWindowDrawList();
            dl->PushClipRect(p0, p1, true);
            dl->AddRectFilled(p0, p1, IM_COL32(18, 22, 30, 255));

            if (!m_ov.valid) {
                dl->AddText(ImVec2(p0.x + 16.0f, p0.y + 16.0f), IM_COL32(200, 205, 215, 255), "Noch kein Gelaende. Hoehenkarte importieren (Tab Gelaende), dann 'Neu berechnen'.");
            } else {
                if (m_mapFit) {
                    const double W = m_ov.w * m_ov.cell, H = m_ov.h * m_ov.cell;
                    m_mapScale = std::max(std::min(size.x / W, size.y / H) * 0.95, 1.0e-4);
                    m_mapCx = m_ov.x0 + W * 0.5;
                    m_mapCz = m_ov.z0 + H * 0.5;
                    m_mapFit = false;
                }
                const ImVec2 mid(p0.x + size.x * 0.5f, p0.y + size.y * 0.5f);
                auto toScreen = [&](double x, double z) { return ImVec2(mid.x + static_cast<float>((x - m_mapCx) * m_mapScale), mid.y + static_cast<float>((z - m_mapCz) * m_mapScale)); };
                auto toWorldX = [&](float sx) { return m_mapCx + (sx - mid.x) / m_mapScale; };
                auto toWorldZ = [&](float sy) { return m_mapCz + (sy - mid.y) / m_mapScale; };

                // Zoomen um die Mausposition, Verschieben mit linker oder mittlerer Taste
                if (hovered && io.MouseWheel != 0.0f) {
                    const double wx = toWorldX(io.MousePos.x), wz = toWorldZ(io.MousePos.y);
                    m_mapScale = std::clamp(m_mapScale * std::pow(1.2, static_cast<double>(io.MouseWheel)), 1.0e-4, 2.0);
                    m_mapCx = wx - (io.MousePos.x - mid.x) / m_mapScale;
                    m_mapCz = wz - (io.MousePos.y - mid.y) / m_mapScale;
                }
                if (ImGui::IsItemActive() && !io.KeyCtrl && (ImGui::IsMouseDragging(ImGuiMouseButton_Left) || ImGui::IsMouseDragging(ImGuiMouseButton_Middle))) {
                    m_mapCx -= io.MouseDelta.x / m_mapScale;
                    m_mapCz -= io.MouseDelta.y / m_mapScale;
                }

                // Gelaende: Hoehenfarbe mit Schummerung (Licht von Nordwest)
                const double cs = m_ov.cell;
                const int ix0 = std::max(0, static_cast<int>(std::floor((toWorldX(p0.x) - m_ov.x0) / cs)) - 1);
                const int ix1 = std::min(m_ov.w - 1, static_cast<int>(std::ceil((toWorldX(p1.x) - m_ov.x0) / cs)) + 1);
                const int iz0 = std::max(0, static_cast<int>(std::floor((toWorldZ(p0.y) - m_ov.z0) / cs)) - 1);
                const int iz1 = std::min(m_ov.h - 1, static_cast<int>(std::ceil((toWorldZ(p1.y) - m_ov.z0) / cs)) + 1);
                int stride = std::max(1, static_cast<int>(std::ceil(4.0 / std::max(cs * m_mapScale, 1.0e-6))));
                while (static_cast<long long>(std::max(ix1 - ix0, 0) / stride + 1) * (std::max(iz1 - iz0, 0) / stride + 1) > 24000) ++stride;
                const float range = std::max(m_ov.maxH - m_ov.minH, 1.0f);
                auto H = [&](int x, int z) {
                    x = std::clamp(x, 0, m_ov.w - 1);
                    z = std::clamp(z, 0, m_ov.h - 1);
                    return m_ov.z[static_cast<size_t>(z) * m_ov.w + x];
                };
                for (int z = iz0; z <= iz1; z += stride)
                    for (int x = ix0; x <= ix1; x += stride) {
                        const float v = H(x, z);
                        if (!std::isfinite(v)) continue;
                        const float hE = H(x + stride, z), hW = H(x - stride, z), hS = H(x, z + stride), hN = H(x, z - stride);
                        const float ex = std::isfinite(hE) ? hE : v, wx2 = std::isfinite(hW) ? hW : v, sz = std::isfinite(hS) ? hS : v, nz = std::isfinite(hN) ? hN : v;
                        const double step = 2.0 * stride * cs;
                        const double dx = (ex - wx2) / step, dz = (sz - nz) / step;
                        const double nl = std::sqrt(dx * dx + 1.0 + dz * dz);
                        const double shade = std::clamp(((-dx) * (-0.6) + 1.0 * 0.8 + (-dz) * (-0.6)) / nl, 0.0, 1.0);   // Licht aus Nordwest, schraeg von oben
                        const float t = (v - m_ov.minH) / range;
                        const float r = 0.36f + 0.50f * t, g = 0.55f + 0.20f * t - 0.25f * t * t, b = 0.30f + 0.45f * t;   // tief gruen -> hoch grau/weiss
                        const float k = 0.35f + 0.9f * static_cast<float>(shade);
                        const ImVec2 a = toScreen(m_ov.x0 + x * cs, m_ov.z0 + z * cs);
                        const float px = static_cast<float>(cs * stride * m_mapScale) + 1.0f;
                        dl->AddRectFilled(a, ImVec2(a.x + px, a.y + px),
                                          IM_COL32(static_cast<int>(std::clamp(r * k, 0.0f, 1.0f) * 255.0f), static_cast<int>(std::clamp(g * k, 0.0f, 1.0f) * 255.0f),
                                                   static_cast<int>(std::clamp(b * k, 0.0f, 1.0f) * 255.0f), 255));
                    }

                // Gleise (Pruefansicht gilt auch hier), ausgeduennt auf etwa 3 Pixel Abstand
                for (int ti = 0; ti < static_cast<int>(ctx.rail.tracks.size()); ++ti) {
                    const Track& tr = ctx.rail.tracks[ti];
                    const bool sel = ti == trackSel;
                    const ImU32 normal = sel ? IM_COL32(251, 146, 60, 255) : IM_COL32(96, 165, 250, 255);
                    const std::vector<glm::dvec3>& poly = tr.polyline();
                    ImVec2 last(0, 0);
                    bool haveLast = false;
                    for (size_t i = 0; i < poly.size(); ++i) {
                        const ImVec2 c = toScreen(poly[i].x, poly[i].z);
                        if (haveLast) {
                            const float dx = c.x - last.x, dy = c.y - last.y;
                            if (dx * dx + dy * dy < 9.0f && i + 1 < poly.size()) continue;
                            dl->AddLine(last, c, trackViewColor(tr, i, normal), sel ? 3.0f : 2.0f);
                        }
                        last = c;
                        haveLast = true;
                    }
                }

                // Kamera und Zug
                const ImVec2 cam = toScreen(ctx.camPos.x, ctx.camPos.z);
                dl->AddCircleFilled(cam, 5.0f, IM_COL32(250, 224, 80, 255));
                dl->AddCircle(cam, 8.0f, IM_COL32(0, 0, 0, 220), 0, 2.0f);
                glm::dvec3 tp, tf;
                if (ctx.train.frontPose(tp, tf)) {
                    const ImVec2 t = toScreen(tp.x, tp.z);
                    dl->AddCircleFilled(t, 5.0f, IM_COL32(239, 68, 68, 255));
                    dl->AddCircle(t, 8.0f, IM_COL32(255, 255, 255, 230), 0, 2.0f);
                }

                // Massstab und Norden (Norden = -Z = oben)
                {
                    const double nice[] = { 50, 100, 200, 500, 1000, 2000, 5000, 10000, 20000 };
                    double len = nice[0];
                    for (double n : nice) { len = n; if (n * m_mapScale >= 70.0) break; }
                    const float lp = static_cast<float>(len * m_mapScale);
                    const ImVec2 b0(p0.x + 16.0f, p1.y - 22.0f);
                    dl->AddLine(b0, ImVec2(b0.x + lp, b0.y), IM_COL32(255, 255, 255, 255), 3.0f);
                    char buf[32];
                    std::snprintf(buf, sizeof(buf), len >= 1000.0 ? "%.0f km" : "%.0f m", len >= 1000.0 ? len / 1000.0 : len);
                    dl->AddText(ImVec2(b0.x, b0.y - 18.0f), IM_COL32(255, 255, 255, 255), buf);
                    dl->AddText(ImVec2(p1.x - 28.0f, p0.y + 8.0f), IM_COL32(255, 255, 255, 255), "N");
                    dl->AddTriangleFilled(ImVec2(p1.x - 22.0f, p0.y + 28.0f), ImVec2(p1.x - 28.0f, p0.y + 42.0f), ImVec2(p1.x - 16.0f, p0.y + 42.0f), IM_COL32(255, 255, 255, 255));
                }

                // Maus: Hoehe anzeigen, Strg+Klick versetzt die Kamera
                if (hovered) {
                    const double mx = toWorldX(io.MousePos.x), mz = toWorldZ(io.MousePos.y);
                    const int gx = static_cast<int>(std::floor((mx - m_ov.x0) / cs)), gz = static_cast<int>(std::floor((mz - m_ov.z0) / cs));
                    float hv = std::numeric_limits<float>::quiet_NaN();
                    if (gx >= 0 && gz >= 0 && gx < m_ov.w && gz < m_ov.h) hv = m_ov.z[static_cast<size_t>(gz) * m_ov.w + gx];
                    ImGui::SetTooltip("x %.0f  z %.0f%s%.0f m%s", mx, mz, std::isfinite(hv) ? "  Hoehe " : "", std::isfinite(hv) ? static_cast<double>(hv) : 0.0,
                                      io.KeyCtrl ? "\nKlick: Kamera hierher" : "");
                    if (io.KeyCtrl && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) jumpCameraTo(ctx, mx, mz);
                }
            }
            dl->PopClipRect();
        }
        ImGui::End();
        if (!open) m_map2d = false;
    }

    // Nach dem Import: Kamera ueber die Mitte der Karte, 2D-Karte oeffnen (wie die Uebersicht im TSC-Editor)
    void showImportedMap(EditorContext& ctx, double cx, double cz) {
        double y = 0.0;
        ctx.terrain.heightAt(cx, cz, y);
        ctx.camPos = glm::dvec3(cx, y + 1200.0, cz + 600.0);
        m_ovDirty = true;
        m_map2d = true;
        rebuildOverview(ctx);
    }

    // ---- Hoehenkarte importieren ----
    void scanHeightmaps(const std::string& baseDir) {
        m_hmFiles.clear();
        namespace fs = std::filesystem;
        std::error_code ec;
        const fs::path dir = fs::path(baseDir) / "heightmaps";
        if (fs::is_directory(dir, ec)) {
            for (const auto& e : fs::directory_iterator(dir, ec)) {
                if (!e.is_regular_file()) continue;
                const std::string ext = terrainimport::lower(e.path().extension().string());
                if (ext == ".asc" || ext == ".txt" || ext == ".pgm" || ext == ".r16" || ext == ".raw") m_hmFiles.push_back(e.path().filename().string());
            }
            std::sort(m_hmFiles.begin(), m_hmFiles.end());
        }
        m_hmScanned = true;
    }

    std::string hmFullPath(const EditorContext& ctx) const {
        const std::string name = m_hmPath;
        if (name.empty()) return name;
        const std::filesystem::path p(name);
        if (p.is_absolute()) return name;
        return (std::filesystem::path(ctx.baseDir) / "heightmaps" / p).string();
    }

    HeightImport hmImportSettings(const EditorContext& ctx) const {
        HeightImport imp;
        imp.centerX       = m_hmAtCamera ? ctx.camPos.x : m_hmCenterX;
        imp.centerZ       = m_hmAtCamera ? ctx.camPos.z : m_hmCenterZ;
        imp.hScale        = m_hmHScale;
        imp.vScale        = m_hmVScale;
        imp.baseHeight    = m_hmBase;
        imp.normalize     = m_hmNormalize;
        imp.northIsMinusZ = true;
        imp.edgeBlend     = m_hmEdge;
        if (hmFollow()) {   // Folge-Import: Lage und Hoehenbezug kommen von der ersten Karte
            const double cE = m_hmGrid.xll + m_hmGrid.w * m_hmGrid.cell * 0.5;
            const double cN = m_hmGrid.yll + m_hmGrid.h * m_hmGrid.cell * 0.5;
            const glm::dvec2 w = m_geoRef.toWorld(cE, cN);
            imp.centerX      = w.x;
            imp.centerZ      = w.y;
            imp.hScale       = m_geoRef.hScale;
            imp.vScale       = m_geoRef.vScale;
            imp.baseHeight   = m_geoRef.baseHeight;
            imp.normalize    = false;
            imp.useRefHeight = true;
            imp.refHeight    = m_geoRef.refHeight;
        }
        return imp;
    }

    // Folge-Import moeglich und gewuenscht? (es gibt schon eine Karte mit Lage und Hoehenbezug, die neue hat Lage in der Datei)
    bool hmFollow() const {
        return m_hmFollow && m_geoRef.valid && m_geoRef.hasHeightRef && m_hmGrid.valid() && m_hmGrid.geo &&
               m_geoRef.zone == m_hmZone && m_geoRef.south == m_hmSouth;
    }

    void importHeightmap(EditorContext& ctx) {
        Terrain& t = ctx.terrain;
        if (!m_hmGrid.valid()) { m_mapStatus = "Hoehenkarte: erst eine Datei laden."; return; }
        const bool follow = hmFollow();
        const HeightImport imp = hmImportSettings(ctx);
        const size_t est = t.importChunkEstimate(m_hmGrid, imp);
        const bool undoable = est <= 400;
        HeightSnapshot stroke;
        std::string info;
        const size_t n = t.importGrid(m_hmGrid, imp, undoable ? &stroke : nullptr, &info);
        if (n == 0) { m_mapStatus = "Hoehenkarte: " + info; return; }
        if (m_hmGrid.geo && !follow) {   // erste Karte: Lage und Hoehenbezug merken (Orientierungsanzeige, Folge-Importe)
            geo::GeoRef g;
            g.valid   = true;
            g.zone    = m_hmZone;
            g.south   = m_hmSouth;
            g.centerE = m_hmGrid.xll + m_hmGrid.w * m_hmGrid.cell * 0.5;
            g.centerN = m_hmGrid.yll + m_hmGrid.h * m_hmGrid.cell * 0.5;
            g.centerX = imp.centerX;
            g.centerZ = imp.centerZ;
            g.hScale  = imp.hScale;
            g.hasHeightRef = true;
            g.refHeight    = imp.normalize ? static_cast<double>(m_hmLo) : 0.0;
            g.baseHeight   = imp.baseHeight;
            g.vScale       = imp.vScale;
            m_geoRef = g;
            m_geoRefMap = ctx.mapPath;
            std::error_code ec;
            std::filesystem::create_directories(ctx.mapPath + "/terrain", ec);
            geo::saveGeoRef(ctx.mapPath + "/terrain/georef.json", g);
            m_geoLastX = imp.centerX;
            m_geoLastZ = imp.centerZ;
        }
        if (undoable) {
            if (!stroke.empty()) {
                UndoCmd c;
                c.type = UndoCmd::TerrainStroke;
                c.hBefore = std::move(stroke);
                c.hAfter = t.snapshotOf(c.hBefore);
                pushUndo(std::move(c));
            }
            m_mapStatus = "Hoehenkarte importiert (Strg+Z macht es rueckgaengig). " + info;
        } else {
            // sehr grosse Karte: kein Undo (Speicher). Sofort speichern und weit entfernte Chunks wieder entladen.
            const bool saved = t.save(ctx.mapPath + "/terrain");
            t.stream(ctx.camPos, ctx.map.loadRadius, ctx.map.unloadRadius, true);
            m_mapStatus = std::string("Hoehenkarte importiert, NICHT rueckgaengig machbar") + (saved ? " (Gelaende gespeichert). " : " (Speichern fehlgeschlagen!). ") + info;
        }
        ctx.renderer.markSceneDirty();
        showImportedMap(ctx, imp.centerX, imp.centerZ);
    }

    void tabTerrain(EditorContext& ctx) {
        m_terrainModeNext = true;
        Terrain& t = ctx.terrain;

        sectionHeader("Werkzeug");
        ImGui::RadioButton("Gelaende malen", &m_terrainTool, 0);
        ImGui::SameLine();
        ImGui::RadioButton("Vegetation", &m_terrainTool, 1);
        ImGui::SameLine();
        ImGui::RadioButton("Messen", &m_terrainTool, 2);
        ImGui::SameLine();
        ImGui::RadioButton("Pfad", &m_terrainTool, 3);
        if (m_terrainTool == 1) { tabVegetation(ctx); return; }
        if (m_terrainTool == 2) { tabMeasure(ctx); return; }
        if (m_terrainTool == 3) { tabPath(ctx); return; }

        sectionHeader("Gelaende");
        ImGui::TextDisabled("%zu Chunks geladen (Chunk %.0f m, Zelle %.1f m)", t.chunkCount(), t.chunkSize(), t.cellSize());
        ImGui::TextDisabled("Linksklick im Bild malt. Strg = Gegenteil (Anheben <-> Absenken).");

        if (section("Texturen")) {
            if (!m_texScanned) scanTextures(ctx.baseDir);
            t.setAssetDir(ctx.baseDir);
            if (!ImGui::IsAnyItemActive()) { m_uiGroundTile = t.tileMeters(); m_uiBallastTile = ctx.rail.ballastTile; }

            std::string gtex = t.groundTexture();
            if (textureCombo("Boden", gtex, "(Gras, erzeugt)")) t.setGroundTexture(gtex, t.tileMeters());
            ImGui::DragFloat("Boden-Kachel", &m_uiGroundTile, 0.1f, 0.5f, 256.0f, "%.1f m");
            if (ImGui::IsItemDeactivatedAfterEdit()) t.setGroundTexture(t.groundTexture(), m_uiGroundTile);
            helpMarker("Kantenlaenge einer Textur-Wiederholung im Gelaende. Die Textur muss nahtlos kachelbar sein.");
            if (t.textureFailed()) ImGui::TextColored(rgb(248, 113, 113), "Boden-Textur nicht ladbar - Ersatz aktiv");

            std::string btex = ctx.rail.ballastTexture;
            if (textureCombo("Schotter", btex, "(Schotter, erzeugt)")) { ctx.rail.ballastTexture = btex; ctx.rail.touch(); }
            ImGui::DragFloat("Schotter-Kachel", &m_uiBallastTile, 0.05f, 0.25f, 32.0f, "%.2f m");
            if (ImGui::IsItemDeactivatedAfterEdit()) { ctx.rail.ballastTile = m_uiBallastTile; ctx.rail.touch(); }
            helpMarker("Gilt fuer alle Gleise der Map (wird in rail.json gespeichert). Eine Kachel = so viele Meter in Laengs- und Querrichtung.");
            if (ctx.railScene.ballastTextureFailed()) ImGui::TextColored(rgb(248, 113, 113), "Schotter-Textur nicht ladbar - Ersatz aktiv");

            // Kachel-Texturen (Luftbild/Karte): <Map>/terrain/tex/<cx>_<cz>.png, erzeugt mit terrain_textur_kacheln.py
            ImGui::Separator();
            bool photoOn = t.chunkTexturesEnabled();
            if (ImGui::Checkbox("Kachel-Texturen verwenden (Luftbild/Karte)", &photoOn)) t.setChunkTextures(photoOn);
            ImGui::TextDisabled("%zu Kachel-Texturen bisher geladen", t.chunkTextureCount());
            if (ImGui::Button("Kachel-Texturen neu einlesen", ImVec2(-1.0f, 0.0f))) { t.reloadChunkTextures(); m_mapStatus = "Kachel-Texturen werden neu gesucht."; }
            if (!m_imgScanned) scanImages(ctx.baseDir);
            if (ImGui::BeginCombo("Bild##img", m_imgPath[0] ? m_imgPath : "(Luftbild/Karte waehlen)")) {
                for (const std::string& f : m_imgFiles)
                    if (ImGui::Selectable(f.c_str(), f == m_imgPath)) std::snprintf(m_imgPath, sizeof(m_imgPath), "%s", f.c_str());
                ImGui::EndCombo();
            }
            if (ImGui::Button("Bilderordner neu einlesen##img", ImVec2(-1.0f, 0.0f))) scanImages(ctx.baseDir);
            {
                const int texOpts[3] = { 64, 128, 256 };
                int sel = m_texTexels <= 64 ? 0 : (m_texTexels <= 128 ? 1 : 2);
                const char* labels[3] = { "64 (grob)", "128 (Standard)", "256 (fein, 4x Speicher)" };
                if (ImGui::BeginCombo("Aufloesung je Chunk", labels[sel])) {
                    for (int i = 0; i < 3; ++i) if (ImGui::Selectable(labels[i], i == sel)) m_texTexels = texOpts[i];
                    ImGui::EndCombo();
                }
            }
            ImGui::BeginDisabled(m_tool.running() || m_imgPath[0] == '\0');
            if (ImGui::Button("Kachel-Texturen aus Bild erzeugen", ImVec2(-1.0f, 0.0f))) startTextureTiles(ctx);
            ImGui::EndDisabled();
            helpMarker("Startet terrain_textur_kacheln.py im Hintergrund (Python 3 und Pillow noetig). Das Bild liegt im Ordner heightmaps/ (.tif, .png, .jpg), "
                       "braucht dasselbe Koordinatensystem wie die Hoehenkarte (UTM, nach Norden) und eine Georeferenz (GeoTIFF oder Weltdatei). "
                       "Die Hoehenkarte muss vorher importiert sein. Danach werden die Kacheln automatisch neu eingelesen.");
            if (m_toolKind == 2) drawToolLog();
            helpMarker("Je Gelaende-Chunk ein Bild, das auf den Chunk gelegt wird (Kante an Kante); Chunks ohne Bild behalten die Bodentextur oben. "
                       "Erzeugen: python3 terrain_textur_kacheln.py bild.tif <Mapordner>. Das Bild muss im selben Koordinatensystem wie die "
                       "Hoehenkarte vorliegen (UTM, nach Norden ausgerichtet). Hinweis: Der Renderer gibt Texturen nicht frei, jeder besuchte Chunk "
                       "behaelt sein Bild im Grafikspeicher (bei 128 px etwa 85 KB, bei 256 px etwa 340 KB).");

            if (ImGui::Button("Texturliste neu einlesen", ImVec2(-1.0f, 0.0f))) scanTextures(ctx.baseDir);
            helpMarker("Bilder liegen im Asset-Ordner (z.B. textures/). Format: .dds (BC1/BC7, mit Mips) oder .png/.jpg, nahtlos kachelbar, "
                       "quadratisch, 1024x1024. Liegt neben einer .png eine gleichnamige .dds, wird die .dds genutzt.");
        }

        sectionHeader("Pinsel");
        int mode = static_cast<int>(m_brushMode);
        ImGui::RadioButton("Anheben", &mode, 0);
        ImGui::SameLine();
        ImGui::RadioButton("Absenken", &mode, 1);
        ImGui::RadioButton("Glaetten", &mode, 2);
        ImGui::SameLine();
        ImGui::RadioButton("Einebnen", &mode, 3);
        m_brushMode = static_cast<BrushMode>(mode);
        ImGui::DragFloat("Radius", &m_brushRadius, 0.5f, 2.0f, 300.0f, "%.0f m");
        ImGui::DragFloat("Staerke", &m_brushStrength, 0.1f, 0.1f, 60.0f, "%.1f");
        helpMarker("Anheben/Absenken: Meter pro Sekunde. Glaetten/Einebnen: Anteil pro Sekunde.");
        if (m_brushMode == BrushMode::Flatten) {
            ImGui::Checkbox("Feste Zielhoehe", &m_fixedTarget);
            if (m_fixedTarget) ImGui::DragFloat("Zielhoehe", &m_fixedTargetH, 0.1f, -500.0f, 5000.0f, "%.1f m");
            else ImGui::TextDisabled("Ohne feste Hoehe gilt die Hoehe am Strichanfang.");
        }

        if (section("Gelaende anlegen", true)) {
            ImGui::DragFloat("Radius##create", &m_createRadius, 4.0f, 16.0f, 1000.0f, "%.0f m");
            if (ImGui::Button("Flaches Gelaende um die Kamera", ImVec2(-1.0f, 0.0f))) {
                HeightSnapshot stroke;
                t.createAround(ctx.camPos, m_createRadius, &stroke);
                if (!stroke.empty()) {
                    UndoCmd c;
                    c.type = UndoCmd::TerrainStroke;
                    c.hBefore = std::move(stroke);
                    c.hAfter = t.snapshotOf(c.hBefore);
                    pushUndo(std::move(c));
                }
            }
            helpMarker("Chunks entstehen auch beim Malen von selbst. Hoehe 0 = flach.");
        }

        if (section("Hoehenkarte importieren (Berge)")) {
            if (!m_hmScanned) scanHeightmaps(ctx.baseDir);
            ImGui::TextDisabled("Dateien in den Ordner heightmaps/ neben der .exe legen: .asc (empfohlen), .pgm, .r16/.raw.");
            if (ImGui::BeginCombo("Datei##hm", m_hmPath[0] ? m_hmPath : "(waehlen oder Pfad eintippen)")) {
                for (const std::string& f : m_hmFiles)
                    if (ImGui::Selectable(f.c_str(), f == m_hmPath)) std::snprintf(m_hmPath, sizeof(m_hmPath), "%s", f.c_str());
                ImGui::EndCombo();
            }
            ImGui::InputText("Pfad##hm", m_hmPath, sizeof(m_hmPath));
            if (ImGui::Button("Ordner neu einlesen", ImVec2(-1.0f, 0.0f))) scanHeightmaps(ctx.baseDir);
            helpMarker("GeoTIFF vorher in .asc umwandeln, z. B. mit QGIS (Exportieren > Ras als ... ESRI ASCII Grid) oder GDAL: "
                       "gdal_translate -of AAIGrid dgm.tif dgm.asc. Offene Gelaendemodelle: z. B. data.gv.at (Oesterreich), Copernicus DEM. "
                       "Lizenz der Daten beachten.");

            ImGui::DragFloat("Punktabstand (PGM/RAW)", &m_hmCell, 0.5f, 0.5f, 500.0f, "%.1f m");
            ImGui::DragFloat("Tiefste Hoehe (PGM/RAW)", &m_hmMinM, 1.0f, -500.0f, 9000.0f, "%.0f m");
            ImGui::DragFloat("Hoechste Hoehe (PGM/RAW)", &m_hmMaxM, 1.0f, -500.0f, 9000.0f, "%.0f m");
            ImGui::DragInt("Breite (nur RAW, 0 = quadratisch)", &m_hmRawW, 1.0f, 0, 20000);
            helpMarker("Fuer .asc stehen Punktabstand und Luecken in der Datei; diese vier Felder gelten nur fuer PGM und RAW "
                       "(Grauwert 0 = tiefste, Hoechstwert = hoechste Hoehe).");

            if (ImGui::Button("Datei laden", ImVec2(-1.0f, 0.0f))) {
                terrainimport::RawOptions ro;
                ro.cellM = m_hmCell; ro.minM = m_hmMinM; ro.maxM = m_hmMaxM; ro.width = m_hmRawW;
                HeightGrid g;
                std::string err;
                if (terrainimport::loadHeightFile(hmFullPath(ctx), ro, g, err)) {
                    m_hmGrid = std::move(g);
                    float lo = 1e30f, hi = -1e30f;
                    for (float v : m_hmGrid.z) if (std::isfinite(v)) { lo = std::min(lo, v); hi = std::max(hi, v); }
                    m_hmLo = lo;
                    m_hmZoneFromPrj = m_hmGrid.utmZone > 0;
                    if (m_hmZoneFromPrj) { m_hmZone = m_hmGrid.utmZone; m_hmSouth = m_hmGrid.utmSouth; }
                    char buf[200];
                    std::snprintf(buf, sizeof(buf), "Geladen: %d x %d Punkte, Abstand %.1f m, %.1f x %.1f km, Hoehe %.0f bis %.0f m",
                                  m_hmGrid.w, m_hmGrid.h, m_hmGrid.cell, (m_hmGrid.w - 1) * m_hmGrid.cell / 1000.0,
                                  (m_hmGrid.h - 1) * m_hmGrid.cell / 1000.0, static_cast<double>(lo), static_cast<double>(hi));
                    m_hmInfo = buf;
                } else {
                    m_hmInfo = "Fehler: " + err;
                }
            }
            if (!m_hmInfo.empty()) ImGui::TextWrapped("%s", m_hmInfo.c_str());

            if (m_hmGrid.valid() && m_hmGrid.geo) {
                if (m_hmZoneFromPrj) ImGui::TextColored(rgb(74, 222, 128), "Koordinatensystem aus .prj: UTM Zone %d%s", m_hmZone, m_hmSouth ? " Sued" : " Nord");
                else ImGui::TextColored(rgb(250, 204, 21), "Keine UTM-.prj neben der Datei gefunden: Zone selbst eintragen (Oesterreich 33).");
                ImGui::DragInt("UTM-Zone der Datei", &m_hmZone, 0.1f, 1, 60);
                ImGui::Checkbox("Suedhalbkugel", &m_hmSouth);
                helpMarker("Die Hoehenkarte muss in UTM (WGS84/ETRS89) vorliegen, z. B. EPSG:32633 = Zone 33 Nord. Zone = (Laenge + 180) / 6, aufgerundet: "
                           "Oesterreich 12-18 Grad Ost = Zone 33. Das Koordinatensystem einer .asc steht nicht in der Datei, nur in der .prj daneben.");
            }

            if (m_hmGrid.valid()) {
                ImGui::Separator();
                if (m_geoRef.valid && m_geoRef.hasHeightRef && m_hmGrid.geo) {
                    ImGui::Checkbox("Folge-Import (Lage und Hoehenbezug der ersten Karte)", &m_hmFollow);
                    helpMarker("Fuer weitere Abschnitte derselben Strecke: Die Karte wird anhand ihrer Koordinaten automatisch richtig neben die schon "
                               "importierten gesetzt, mit demselben Hoehenbezug, sodass die Naehte passen. Zum Beginn einer ganz neuen Karte ausschalten.");
                }
                const bool follow = hmFollow();
                if (follow) {
                    const HeightImport fi = hmImportSettings(ctx);
                    ImGui::TextColored(rgb(74, 222, 128), "Folge-Import: Mitte im Spiel X %.0f / Z %.0f, Hoehen wie erste Karte.", fi.centerX, fi.centerZ);
                }
                if (!follow) ImGui::Checkbox("Mitte der Karte = Kameraposition", &m_hmAtCamera);
                if (!follow && !m_hmAtCamera) {
                    ImGui::DragScalar("Mitte X", ImGuiDataType_Double, &m_hmCenterX, 10.0f);
                    ImGui::DragScalar("Mitte Z", ImGuiDataType_Double, &m_hmCenterZ, 10.0f);
                }
                if (!follow) {
                ImGui::DragScalar("Massstab waagerecht", ImGuiDataType_Double, &m_hmHScale, 0.01f);
                m_hmHScale = std::clamp(m_hmHScale, 0.05, 20.0);
                helpMarker("1 = echte Groesse. 0,5 = Karte nur halb so gross (Berge entsprechend naeher, Haenge aber steiler, wenn die "
                           "Hoehen nicht mitskaliert werden).");
                ImGui::DragScalar("Hoehen-Ueberhoehung", ImGuiDataType_Double, &m_hmVScale, 0.01f);
                m_hmVScale = std::clamp(m_hmVScale, 0.05, 10.0);
                ImGui::Checkbox("Tiefsten Punkt auf feste Hoehe legen", &m_hmNormalize);
                helpMarker("An: der tiefste Punkt der Karte liegt auf der Hoehe unten (sonst waeren Alpentaeler bei 600 m und alles "
                           "ist weit ueber dem Nullpunkt). Aus: absolute Hoehen der Datei plus Versatz.");
                ImGui::DragScalar(m_hmNormalize ? "Hoehe des tiefsten Punktes" : "Hoehenversatz", ImGuiDataType_Double, &m_hmBase, 1.0f);
                }   // !follow
                ImGui::DragScalar("Randverlauf", ImGuiDataType_Double, &m_hmEdge, 5.0f);
                m_hmEdge = std::clamp(m_hmEdge, 0.0, 5000.0);
                helpMarker("Am Kartenrand geht das Gelaende auf dieser Breite in das vorhandene Gelaende ueber (0 = harter Rand mit Kante).");

                const HeightImport imp = hmImportSettings(ctx);
                const size_t est = ctx.terrain.importChunkEstimate(m_hmGrid, imp);
                ImGui::TextDisabled("Betrifft ca. %zu Chunks (ca. %.0f MB Gelaende).", est,
                                    static_cast<double>(est) * (ctx.terrain.chunkSize() / ctx.terrain.cellSize() + 1.0) *
                                    (ctx.terrain.chunkSize() / ctx.terrain.cellSize() + 1.0) * 4.0 / 1.0e6);
                if (est > 400) ImGui::TextColored(rgb(250, 204, 21), "Ueber 400 Chunks: nicht rueckgaengig machbar, wird sofort gespeichert.");
                ImGui::TextColored(rgb(250, 204, 21), "Ueberschreibt die Hoehen im Bereich der Karte.");
                if (ImGui::Button("In Gelaende schreiben", ImVec2(-1.0f, 0.0f))) { importHeightmap(ctx); return; }
                if (ImGui::Button("Karte aus dem Speicher entfernen", ImVec2(-1.0f, 0.0f))) { m_hmGrid = HeightGrid(); m_hmInfo.clear(); }
            }
        }

        if (section("Streckenbau: Schritte und 2D-Karte", true)) {
            ensureGeoRef(ctx);
            auto tick = [&](bool ok, const char* text) { ImGui::TextColored(ok ? rgb(74, 222, 128) : rgb(160, 168, 180), "%s %s", ok ? "[x]" : "[ ]", text); };
            bool curvesOk = !ctx.rail.tracks.empty();
            for (const Track& tr : ctx.rail.tracks)
                if (tr.valid() && (tr.minRadius() < static_cast<double>(minRadiusOf(tr)) || tr.maxGrade() * 100.0 > static_cast<double>(m_maxGradeLimitPct))) curvesOk = false;
            ImGui::TextDisabled("Reihenfolge wie im TSC-Editor:");
            tick(t.chunkCount() > 0, "1. Gelaende: Hoehenkarte importieren oder malen (dieser Tab)");
            tick(!ctx.rail.tracks.empty(), "2. Gleise legen (Tab Gleis, Kurvenplaner)");
            tick(curvesOk, "3. Kurven und Steigungen pruefen (Pruefansicht im Tab Gleis)");
            tick(m_stepFitDone, "4. Gelaende an die Gleise anpassen (Abschnitt Anpassen)");
            tick(ctx.train.valid(), "5. Zug aufstellen und fahren (Tab Zug)");
            ImGui::TextDisabled("Danach: Bahnhoefe, Signale, Objekte nah, mittel, fern.");
            ImGui::Separator();
            if (ImGui::Button(m_map2d ? "2D-Karte schliessen (Taste 9)" : "2D-Karte oeffnen (Taste 9)", ImVec2(-1.0f, 0.0f))) toggleMap2D = true;
            helpMarker("Zeigt das ganze Gelaende von oben mit Schummerung und Hoehenfarbe, dazu Gleise, Kamera und Zug. Mit Strg+Klick springt die Kamera "
                       "an die Stelle (wie die 2D-Karte im TSC-Editor). So findest du dich auch ohne Luftbild zurecht: Taeler, Haenge und Grate sind gut zu erkennen.");
            {
                const int cellOpts[4] = { 16, 32, 64, 128 };
                int sel = m_ovCell <= 16 ? 0 : (m_ovCell <= 32 ? 1 : (m_ovCell <= 64 ? 2 : 3));
                const char* labels[4] = { "16 m (fein, mehr Speicher)", "32 m (Standard)", "64 m", "128 m (grob, sehr grosse Karten)" };
                if (ImGui::BeginCombo("Genauigkeit der Karte", labels[sel])) {
                    for (int i = 0; i < 4; ++i) if (ImGui::Selectable(labels[i], i == sel)) { m_ovCell = cellOpts[i]; m_ovDirty = true; }
                    ImGui::EndCombo();
                }
            }
            if (m_ov.valid) ImGui::TextDisabled("Karte: %d x %d Zellen, Hoehe %.0f bis %.0f m", m_ov.w, m_ov.h, static_cast<double>(m_ov.minH), static_cast<double>(m_ov.maxH));
            ImGui::Text("Kamera: x %.0f  z %.0f  Hoehe %.0f m", ctx.camPos.x, ctx.camPos.z, ctx.camPos.y);
            ImGui::TextDisabled("Norden ist -Z (oben auf der 2D-Karte).");
            if (m_geoRef.valid) ImGui::TextDisabled("Lage der Hoehenkarte bekannt (fuer Folge-Importe und Luftbild-Kacheln).");
        }

        if (section("Anpassen")) {
            ImGui::BeginDisabled(t.chunkCount() == 0);
            if (ImGui::Button("Ausgewaehlte Objekte aufs Gelaende", ImVec2(-1.0f, 0.0f))) {
                for (MapObject& o : ctx.map.objects) {
                    double gy;
                    if (o.selected && t.heightAt(o.position.x, o.position.z, gy)) o.position.y = gy;
                }
                mapRebuild(ctx);
            }
            if (ImGui::Button("Gewaehltes Gleis aufs Gelaende", ImVec2(-1.0f, 0.0f))) snapTrackToTerrain(ctx);
            ImGui::EndDisabled();
            ImGui::DragFloat("Gleis-Hoehe ueber Gelaende", &m_trackHeightOffset, 0.05f, -5.0f, 20.0f, "%.2f m");
        }
    }

    // ------------------------------------------------------------------ Profiler
    void drawProfiler(EditorContext& ctx) {
        const FrameTimings& tm = ctx.renderer.timings();
        const RenderStats&  st = ctx.renderer.stats();
        ImGuiIO& io = ImGui::GetIO();

        float maxFrame = 16.7f, maxGpu = 8.0f;
        for (int i = 0; i < kHistory; ++i) { maxFrame = std::max(maxFrame, m_frameMs[i]); maxGpu = std::max(maxGpu, m_gpuMs[i]); }

        if (!ImGui::BeginTable("##prof", 2, ImGuiTableFlags_SizingStretchProp)) return;
        ImGui::TableSetupColumn("Verlauf", ImGuiTableColumnFlags_WidthStretch, 2.2f);
        ImGui::TableSetupColumn("Statistik", ImGuiTableColumnFlags_WidthStretch, 1.4f);
        ImGui::TableNextRow();

        // --- Verlauf ---
        ImGui::TableSetColumnIndex(0);
        const float plotH = std::max((ImGui::GetContentRegionAvail().y - ImGui::GetStyle().ItemSpacing.y) * 0.5f, 24.0f);
        char overlay[64];
        std::snprintf(overlay, sizeof(overlay), "Frame  %.2f ms  (%.0f FPS)", ctx.dt * 1000.0f, io.Framerate);
        ImGui::PlotLines("##frame", m_frameMs, kHistory, m_histPos, overlay, 0.0f, maxFrame * 1.15f, ImVec2(-1.0f, plotH));
        std::snprintf(overlay, sizeof(overlay), "GPU  %.2f ms", tm.gpuTotalMs());
        ImGui::PlotLines("##gpu", m_gpuMs, kHistory, m_histPos, overlay, 0.0f, maxGpu * 1.15f, ImVec2(-1.0f, plotH));

        // --- Statistik ---
        ImGui::TableSetColumnIndex(1);
        const float budget = 1000.0f / 60.0f;   // Referenz: 60 FPS
        auto bar = [&](const char* name, float ms) {
            char b[64];
            std::snprintf(b, sizeof(b), "%s  %.2f ms", name, ms);
            ImGui::ProgressBar(std::min(ms / budget, 1.0f), ImVec2(-1.0f, 0.0f), b);
        };
        bar("CPU Submit", tm.cpuSubmitMs);
        bar("GPU Szene",  tm.gpuSceneMs);
        bar("GPU Himmel", tm.gpuSkyMs);
        bar("GPU Present", tm.gpuPresentMs);

        ImGui::TextDisabled("Draw-Calls");  ImGui::SameLine(ImGui::GetFontSize() * 7.5f); ImGui::Text("%u", st.drawCalls);
        ImGui::TextDisabled("Dreiecke");    ImGui::SameLine(ImGui::GetFontSize() * 7.5f); ImGui::Text("%s", humanCount(st.triangles).c_str());
        ImGui::TextDisabled("Gecullt");     ImGui::SameLine(ImGui::GetFontSize() * 7.5f); ImGui::Text("%u", st.culledNodes);
        ImGui::TextDisabled("  Kamera");    ImGui::SameLine(ImGui::GetFontSize() * 7.5f); ImGui::Text("%u", st.culledFrustum);
        ImGui::TextDisabled("  Sichtweite"); ImGui::SameLine(ImGui::GetFontSize() * 7.5f); ImGui::Text("%u", st.culledDistance);
        ImGui::TextDisabled("  Zu klein");  ImGui::SameLine(ImGui::GetFontSize() * 7.5f); ImGui::Text("%u", st.culledSize);
        ImGui::TextDisabled("  LOD");       ImGui::SameLine(ImGui::GetFontSize() * 7.5f); ImGui::Text("%u", st.culledLod);
        ImGui::TextDisabled("  Verdeckt");  ImGui::SameLine(ImGui::GetFontSize() * 7.5f); ImGui::Text("%u", st.culledOcclusion);
        ImGui::TextDisabled("  Ausgeduennt"); ImGui::SameLine(ImGui::GetFontSize() * 7.5f); ImGui::Text("%u", st.culledThinned);
        ImGui::TextDisabled("Meshes / Tex."); ImGui::SameLine(ImGui::GetFontSize() * 7.5f);
        ImGui::Text("%zu / %zu", ctx.renderer.meshCount(), ctx.renderer.textureCount());

        ImGui::EndTable();
    }

    // ------------------------------------------------------------------ Gizmo (ImGuizmo)
    // Verschieben / Drehen / Skalieren des gewaehlten Map-Objekts (bzw. Verschieben eines Gleispunkts) direkt im 3D-Bild.
    // Gerechnet wird kamera-relativ (Kamera im Ursprung), damit die float-Matrizen von ImGuizmo auch weit
    // weg vom Weltursprung genau bleiben. Die Welt-Position bleibt als double in den Daten.
    glm::mat4 projectionFor(const EditorContext& ctx) const {
        const ImGuiIO& io = ImGui::GetIO();
        // Normale OpenGL-Projektion nur fuer Gizmo/Overlays (der Renderer nutzt Reverse-Z, das versteht ImGuizmo nicht)
        return glm::perspective(glm::radians(ctx.fovDeg), io.DisplaySize.x / std::max(io.DisplaySize.y, 1.0f), 0.1f, 10000.0f);
    }

    bool gizmoSetup(const EditorContext& ctx, glm::mat4& proj) const {
        const ImGuiIO& io = ImGui::GetIO();
        if (io.DisplaySize.x < 1.0f || io.DisplaySize.y < 1.0f) return false;
        ImGuizmo::SetOrthographic(false);
        ImGuizmo::SetDrawlist();
        ImGuizmo::SetRect(0.0f, 0.0f, io.DisplaySize.x, io.DisplaySize.y);
        proj = projectionFor(ctx);
        return true;
    }

    const float* snapValues(int op, float (&buf)[3]) const {
        const float v = (op == 1) ? snapRotate : (op == 2) ? snapScale : snapMove;
        buf[0] = buf[1] = buf[2] = v;
        return gizmoSnap ? buf : nullptr;
    }

    // ---- Freie Ausrichtung ueber ImGui (das Gizmo kennt nur die X/Y/Z-Achsen) ----
    // Alle Rotationen sind Euler-Grad im selben Format wie das Gizmo (ImGuizmo): Zahlenfelder und Gizmo passen zusammen.
    static glm::mat4 rotMatrixOf(const glm::vec3& rotDeg) {
        const float t[3] = { 0.0f, 0.0f, 0.0f }, sc[3] = { 1.0f, 1.0f, 1.0f };
        float m[16];
        ImGuizmo::RecomposeMatrixFromComponents(t, &rotDeg.x, sc, m);
        return glm::make_mat4(m);
    }
    static glm::vec3 eulerOf(const glm::mat4& rot) {
        float nt[3], nr[3], ns[3];
        ImGuizmo::DecomposeMatrixToComponents(glm::value_ptr(rot), nt, nr, ns);
        return glm::vec3(nr[0], nr[1], nr[2]);
    }
    // Drehung um eine beliebige Achse; world = Weltachse, sonst Achse im Objekt (lokal)
    static glm::vec3 rotateEuler(const glm::vec3& rotDeg, const glm::vec3& axis, float angleDeg, bool world) {
        if (glm::length(axis) < 1e-6f) return rotDeg;
        const glm::mat4 cur = rotMatrixOf(rotDeg);
        const glm::mat4 R = glm::rotate(glm::mat4(1.0f), glm::radians(angleDeg), glm::normalize(axis));
        return eulerOf(world ? R * cur : cur * R);
    }
    // Neigung entfernen, Blickrichtung (Heading um Y) behalten
    static glm::vec3 levelEuler(const glm::vec3& rotDeg) {
        const glm::mat4 cur = rotMatrixOf(rotDeg);
        glm::vec3 f(cur[2]);
        f.y = 0.0f;
        if (glm::length(f) < 1e-4f) return glm::vec3(0.0f, rotDeg.y, 0.0f);
        return glm::vec3(0.0f, glm::degrees(std::atan2(f.x, f.z)), 0.0f);
    }
    // Objekt-Oben auf die Richtung n (normiert) legen, Blickrichtung moeglichst erhalten
    static glm::vec3 tiltToNormal(const glm::vec3& rotDeg, const glm::vec3& n) {
        const glm::mat4 cur = rotMatrixOf(rotDeg);
        const glm::vec3 up = glm::normalize(glm::vec3(cur[1]));
        const glm::vec3 ax = glm::cross(up, n);
        const float s = glm::length(ax), c = glm::dot(up, n);
        if (s < 1e-6f) return c > 0.0f ? rotDeg : rotateEuler(rotDeg, glm::vec3(1.0f, 0.0f, 0.0f), 180.0f, true);
        return eulerOf(glm::rotate(glm::mat4(1.0f), std::atan2(s, c), ax / s) * cur);
    }
    // Gelaende-Normale aus vier Nachbarhoehen (1 m). false = ausserhalb des geladenen Gelaendes
    static bool terrainNormalAt(EditorContext& ctx, double x, double z, glm::vec3& n) {
        double hx0, hx1, hz0, hz1;
        if (!ctx.terrain.heightAt(x - 1.0, z, hx0) || !ctx.terrain.heightAt(x + 1.0, z, hx1) ||
            !ctx.terrain.heightAt(x, z - 1.0, hz0) || !ctx.terrain.heightAt(x, z + 1.0, hz1)) return false;
        n = glm::normalize(glm::vec3(static_cast<float>(hx0 - hx1), 2.0f, static_cast<float>(hz0 - hz1)));
        return true;
    }

    void drawGizmo(EditorContext& ctx) {
        m_axisHover = false;
        m_axisHoverIdx = -1;
        if (!ImGui::IsMouseDown(ImGuiMouseButton_Left)) m_axisActive = -1;
        if (terrainMode) { m_axisActive = -1; return; }
        if (trackMode) drawTrackGizmo(ctx);
        else           drawMapGizmo(ctx);
    }

    void drawMapGizmo(EditorContext& ctx) {
        MapData& map = ctx.map;
        if (mapSelected < 0 || mapSelected >= static_cast<int>(map.objects.size())) return;
        MapObject& o = map.objects[mapSelected];

        if (gizmoOp == 0) {   // Verschieben: eigenes Achsen-Gizmo, jeder Pfeil bewegt nur seine eigene Achse
            glm::dvec3 axes[3] = { glm::dvec3(1, 0, 0), glm::dvec3(0, 1, 0), glm::dvec3(0, 0, 1) };
            if (gizmoLocal) {
                const glm::mat4 rm = rotMatrixOf(o.rotation);
                for (int i = 0; i < 3; ++i) {
                    const glm::dvec3 a(glm::vec3(rm[i]));
                    if (glm::length(a) > 1e-9) axes[i] = glm::normalize(a);
                }
            }
            glm::dvec3 np = o.position;
            if (axisMoveGizmo(ctx, np, axes, axisLock > 0 ? axisLock - 1 : -1)) {
                const glm::dvec3 delta = np - o.position;
                o.position = np;
                for (MapObject& other : map.objects)   // Mehrfachauswahl: alle ausgewaehlten Objekte mitbewegen
                    if (other.selected && &other != &o) other.position += delta;
                mapRebuild(ctx);
            }
            return;
        }
        m_axisActive = -1;

        glm::mat4 proj;
        if (!gizmoSetup(ctx, proj)) return;

        const glm::dvec3 rel = o.position - ctx.camPos;
        const float t[3] = { static_cast<float>(rel.x), static_cast<float>(rel.y), static_cast<float>(rel.z) };
        const float r[3] = { o.rotation.x, o.rotation.y, o.rotation.z };
        const float sc[3] = { o.scale, o.scale, o.scale };
        float m[16];
        ImGuizmo::RecomposeMatrixFromComponents(t, r, sc, m);

        ImGuizmo::OPERATION op = ImGuizmo::TRANSLATE;
        if (gizmoOp == 1) op = ImGuizmo::ROTATE;
        else if (gizmoOp == 2) op = ImGuizmo::SCALE;
        if (axisLock > 0 && gizmoOp != 2) {   // Achsensperre: nur der gewaehlte Pfeil / Ring wird gezeichnet und benutzt
            static const ImGuizmo::OPERATION kMove[3] = { ImGuizmo::TRANSLATE_X, ImGuizmo::TRANSLATE_Y, ImGuizmo::TRANSLATE_Z };
            static const ImGuizmo::OPERATION kTurn[3] = { ImGuizmo::ROTATE_X, ImGuizmo::ROTATE_Y, ImGuizmo::ROTATE_Z };
            op = (gizmoOp == 0 ? kMove : kTurn)[axisLock - 1];
        }
        const ImGuizmo::MODE mode = (gizmoOp == 2 || gizmoLocal) ? ImGuizmo::LOCAL : ImGuizmo::WORLD;

        float snapBuf[3];
        ImGuizmo::Manipulate(glm::value_ptr(ctx.viewRotation), glm::value_ptr(proj), op, mode, m, nullptr,
                             snapValues(gizmoOp, snapBuf));

        if (!ImGuizmo::IsUsing()) return;
        float nt[3], nr[3], ns[3];
        ImGuizmo::DecomposeMatrixToComponents(m, nt, nr, ns);

        if (gizmoOp == 0) {
            glm::dvec3 np = ctx.camPos + glm::dvec3(nt[0], nt[1], nt[2]);
            glm::dvec3 delta = np - o.position;
            if (axisLock > 0) {   // Sicherheitsnetz: nur der Anteil entlang der gesperrten Achse zaehlt
                glm::dvec3 ax(0.0);
                ax[axisLock - 1] = 1.0;
                if (gizmoLocal) ax = glm::dvec3(glm::vec3(rotMatrixOf(o.rotation)[axisLock - 1]));
                delta = ax * glm::dot(delta, ax);
                np = o.position + delta;
            }
            o.position = np;
            if (delta != glm::dvec3(0.0)) {   // Mehrfachauswahl: alle ausgewaehlten Objekte mitbewegen
                for (MapObject& other : map.objects)
                    if (other.selected && &other != &o) other.position += delta;
            }
        } else if (gizmoOp == 1) {
            o.rotation = glm::vec3(nr[0], nr[1], nr[2]);
        } else {
            // gleichmaessige Skalierung: die Achse uebernehmen, die sich am staerksten geaendert hat
            float f = 1.0f;
            for (int i = 0; i < 3; ++i) {
                const float ratio = ns[i] / o.scale;
                if (std::abs(ratio - 1.0f) > std::abs(f - 1.0f)) f = ratio;
            }
            o.scale = std::max(o.scale * f, 0.001f);
        }
        mapRebuild(ctx);
    }

    void drawTrackGizmo(EditorContext& ctx) {
        RailWorld& rail = ctx.rail;
        if (trackSel < 0 || trackSel >= static_cast<int>(rail.tracks.size())) return;
        Track& tr = rail.tracks[trackSel];
        if (pointSel < 0 || pointSel >= static_cast<int>(tr.points.size())) return;
        glm::dvec3& p = tr.points[pointSel];
        const glm::dvec3 axes[3] = { glm::dvec3(1, 0, 0), glm::dvec3(0, 1, 0), glm::dvec3(0, 0, 1) };
        glm::dvec3 np = p;
        const bool moved = axisMoveGizmo(ctx, np, axes, axisLock > 0 ? axisLock - 1 : -1);

        const bool usingNow = m_axisActive >= 0;
        if (m_trackGizmoWasUsing && !usingNow && m_trackSnap)   // beim Loslassen: Gleisende einrasten
            snapEndpoint(ctx, trackSel, pointSel, static_cast<double>(m_snapDist));
        m_trackGizmoWasUsing = usingNow;
        if (!moved) return;
        p = np;
        rail.touch(trackSel);
    }

    // ---- Eigenes Verschiebe-Gizmo ----
    // Drei Pfeile (X rot, Y gruen, Z blau). Wer einen Pfeil anklickt und zieht, bewegt NUR entlang dieser einen Achse:
    // die Bewegung ist der Punkt der Achse, der dem Maus-Strahl am naechsten liegt (kein Anteil in andere Richtungen).
    // axes = Richtungen (Einheitsvektoren, Welt- oder Objektachsen), only = nur diese Achse (0..2) zeigen, -1 = alle.
    // pos wird bei Aenderung veraendert, Rueckgabe true. Aktiv-Zustand in m_axisActive / m_axisHover.
    static bool axisParam(const glm::dvec3& ro, const glm::dvec3& rd, const glm::dvec3& ao, const glm::dvec3& ad, double& t) {
        const glm::dvec3 w0 = ro - ao;
        const double a = glm::dot(rd, rd), b = glm::dot(rd, ad), c = glm::dot(ad, ad);
        const double d = glm::dot(rd, w0), e = glm::dot(ad, w0);
        const double den = a * c - b * b;
        if (den < 1e-3 * a * c) return false;   // Achse (fast) parallel zum Blick: dort nicht ziehbar
        t = (a * e - b * d) / den;
        return true;
    }

    static float distToSegment(const ImVec2& p, const ImVec2& a, const ImVec2& b) {
        const float vx = b.x - a.x, vy = b.y - a.y;
        const float l2 = vx * vx + vy * vy;
        float t = l2 > 1e-6f ? ((p.x - a.x) * vx + (p.y - a.y) * vy) / l2 : 0.0f;
        t = std::clamp(t, 0.0f, 1.0f);
        const float dx = p.x - (a.x + vx * t), dy = p.y - (a.y + vy * t);
        return std::sqrt(dx * dx + dy * dy);
    }

    bool axisMoveGizmo(EditorContext& ctx, glm::dvec3& pos, const glm::dvec3 (&axes)[3], int only) {
        const ImGuiIO& io = ImGui::GetIO();
        if (io.DisplaySize.x < 1.0f || io.DisplaySize.y < 1.0f || !ctx.mouseRay) return false;
        const glm::mat4 vp = projectionFor(ctx) * ctx.viewRotation;
        ImVec2 o;
        if (!projectPoint(vp, ctx.camPos, pos, io.DisplaySize, o)) { m_axisActive = -1; return false; }

        const double dist = glm::length(pos - ctx.camPos);
        const double len = std::max(dist * 0.16, 0.05);     // Pfeillaenge: immer etwa gleich gross auf dem Bildschirm
        ImVec2 tip[3];
        bool tipOk[3] = { false, false, false };
        for (int i = 0; i < 3; ++i) {
            if (only >= 0 && only != i) continue;
            tipOk[i] = projectPoint(vp, ctx.camPos, pos + axes[i] * len, io.DisplaySize, tip[i]);
        }

        // Mit der Maus ueber einem Pfeil? (nur wenn nicht schon gezogen wird, keine ImGui-Fenster, keine Maus-Kamera)
        int hover = -1;
        if (m_axisActive < 0 && !io.WantCaptureMouse && !ImGui::IsMouseDown(ImGuiMouseButton_Right)) {
            float best = 10.0f;
            for (int i = 0; i < 3; ++i) {
                if (!tipOk[i]) continue;
                const float d = distToSegment(io.MousePos, o, tip[i]);
                if (d < best) { best = d; hover = i; }
            }
        }
        m_axisHoverIdx = hover;
        m_axisHover = hover >= 0;

        const glm::dvec3 camPos = ctx.camPos;
        bool moved = false;
        if (m_axisActive < 0 && hover >= 0 && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
            double t0;
            if (axisParam(camPos, ctx.mouseRay(io.MousePos.x, io.MousePos.y), pos, axes[hover], t0)) {
                m_axisActive = hover;
                m_axisStart = pos;
                m_axisDir = axes[hover];
                m_axisT0 = t0;
            }
        }
        if (m_axisActive >= 0 && ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
            double t;
            if (axisParam(camPos, ctx.mouseRay(io.MousePos.x, io.MousePos.y), m_axisStart, m_axisDir, t)) {
                double move = t - m_axisT0;
                if (gizmoSnap && snapMove > 0.0f) move = std::round(move / snapMove) * snapMove;
                const glm::dvec3 np = m_axisStart + m_axisDir * move;
                if (np != pos) { pos = np; moved = true; }
            }
        }

        // Zeichnen (nach dem Verschieben, damit der Pfeil nicht hinterherhinkt)
        ImVec2 o2 = o;
        if (moved) projectPoint(vp, camPos, pos, io.DisplaySize, o2);
        ImDrawList* dl = ImGui::GetBackgroundDrawList();
        static const ImU32 kCol[3] = { IM_COL32(239, 68, 68, 255), IM_COL32(74, 222, 128, 255), IM_COL32(96, 165, 250, 255) };
        if (m_axisActive >= 0) {   // lange Hilfslinie entlang der Achse beim Ziehen
            ImVec2 a, b;
            if (projectPoint(vp, camPos, m_axisStart - m_axisDir * len * 60.0, io.DisplaySize, a) &&
                projectPoint(vp, camPos, m_axisStart + m_axisDir * len * 60.0, io.DisplaySize, b))
                dl->AddLine(a, b, (kCol[m_axisActive] & 0x00FFFFFFu) | 0x80000000u, 1.5f);
        }
        for (int i = 0; i < 3; ++i) {
            if (!tipOk[i]) continue;
            ImVec2 t2 = tip[i];
            if (moved) projectPoint(vp, camPos, pos + axes[i] * len, io.DisplaySize, t2);
            const bool hot = (i == hover) || (i == m_axisActive);
            const ImU32 col = hot ? IM_COL32(255, 240, 120, 255) : kCol[i];
            dl->AddLine(o2, t2, IM_COL32(0, 0, 0, 160), hot ? 6.0f : 5.0f);
            dl->AddLine(o2, t2, col, hot ? 4.0f : 3.0f);
            ImVec2 dir(t2.x - o2.x, t2.y - o2.y);
            const float dl2 = std::sqrt(dir.x * dir.x + dir.y * dir.y);
            if (dl2 > 1.0f) {
                dir.x /= dl2; dir.y /= dl2;
                const ImVec2 n(-dir.y, dir.x);
                const float h = 16.0f, w = 7.0f;
                dl->AddTriangleFilled(ImVec2(t2.x + dir.x * 6.0f, t2.y + dir.y * 6.0f),
                                      ImVec2(t2.x - dir.x * h + n.x * w, t2.y - dir.y * h + n.y * w),
                                      ImVec2(t2.x - dir.x * h - n.x * w, t2.y - dir.y * h - n.y * w), col);
            }
        }
        dl->AddCircleFilled(o2, 4.0f, IM_COL32(255, 255, 255, 230));
        return moved;
    }

    // Weltpunkt -> Bildschirmpixel (mit derselben Projektion wie das Gizmo, daher ohne Verzoegerung)
    static bool projectPoint(const glm::mat4& vp, const glm::dvec3& camPos, const glm::dvec3& w, const ImVec2& size, ImVec2& out) {
        const glm::dvec3 rel = w - camPos;
        const glm::vec4 c = vp * glm::vec4(static_cast<float>(rel.x), static_cast<float>(rel.y), static_cast<float>(rel.z), 1.0f);
        if (c.w <= 0.05f) return false;
        out.x = (c.x / c.w * 0.5f + 0.5f) * size.x;
        out.y = (1.0f - (c.y / c.w * 0.5f + 0.5f)) * size.y;
        return std::abs(out.x) < 1.0e5f && std::abs(out.y) < 1.0e5f;
    }

    // Gleise (Linien, Warnstellen, Kontrollpunkte, Weichen) und die Wagen des Zuges als Overlay ueber dem 3D-Bild
    void drawRailOverlay(EditorContext& ctx) {
        if (!showTracks) return;
        const ImGuiIO& io = ImGui::GetIO();
        if (io.DisplaySize.x < 1.0f || io.DisplaySize.y < 1.0f) return;

        const glm::mat4 vp = projectionFor(ctx) * ctx.viewRotation;
        ImDrawList* dl = ImGui::GetBackgroundDrawList();
        const double kMaxDist = 3000.0;
        const ImU32 kWarn = IM_COL32(239, 68, 68, 255);

        for (int ti = 0; ti < static_cast<int>(ctx.rail.tracks.size()); ++ti) {
            const Track& tr = ctx.rail.tracks[ti];
            const bool sel = (ti == trackSel);
            const ImU32 col = sel ? IM_COL32(251, 146, 60, 255) : IM_COL32(96, 165, 250, 220);

            ImVec2 prev(0, 0);
            bool prevOk = false;
            const std::vector<glm::dvec3>& poly = tr.polyline();
            for (size_t i = 0; i < poly.size(); ++i) {
                ImVec2 cur;
                const bool ok = glm::length(poly[i] - ctx.camPos) < kMaxDist && projectPoint(vp, ctx.camPos, poly[i], io.DisplaySize, cur);
                if (ok && prevOk) {
                    // zu enge / zu steile Stellen rot (im Gleis-Modus)
                    const bool bad = trackMode && m_trackView == 0 && (tr.radiusAt(i) < minRadiusOf(tr) ||
                                                    std::abs(tr.gradeAt(i - 1)) * 100.0f > m_maxGradeLimitPct);
                    dl->AddLine(prev, cur, bad ? kWarn : (m_trackView ? trackViewColor(tr, i, col) : col), sel ? 3.0f : 2.0f);
                }
                prev = cur;
                prevOk = ok;
            }

            if (sel && tr.designValid()) {   // Eckpunkte des Kurvenplaners: duenne Linie + gelbe Quadrate
                const ImU32 dcol = IM_COL32(250, 224, 80, 170);
                ImVec2 pp(0, 0);
                bool ppOk = false;
                for (const glm::dvec3& d : tr.design) {
                    ImVec2 cc;
                    const bool ok = glm::length(d - ctx.camPos) < kMaxDist && projectPoint(vp, ctx.camPos, d, io.DisplaySize, cc);
                    if (ok && ppOk) dl->AddLine(pp, cc, dcol, 1.5f);
                    if (ok) dl->AddRect(ImVec2(cc.x - 6.0f, cc.y - 6.0f), ImVec2(cc.x + 6.0f, cc.y + 6.0f), dcol, 0.0f, 0, 2.0f);
                    pp = cc;
                    ppOk = ok;
                }
            }

            if (trackMode || sel) {
                for (int i = 0; i < static_cast<int>(tr.points.size()); ++i) {
                    ImVec2 c;
                    if (!projectPoint(vp, ctx.camPos, tr.points[i], io.DisplaySize, c)) continue;
                    const bool ps = sel && i == pointSel;
                    dl->AddCircleFilled(c, ps ? 7.0f : 4.5f, ps ? IM_COL32(250, 224, 80, 255) : col);
                    dl->AddCircle(c, ps ? 7.0f : 4.5f, IM_COL32(0, 0, 0, 200));
                }
            }
        }

        // Verbindungen und Weichen: Weichen mit Pfeil in Richtung des aktiven Abzweigs
        for (const Junction& j : ctx.rail.junctions) {
            ImVec2 c;
            if (glm::length(j.pos - ctx.camPos) > kMaxDist || !projectPoint(vp, ctx.camPos, j.pos, io.DisplaySize, c)) continue;
            if (j.branches.size() < 2) {
                dl->AddCircle(c, 6.0f, IM_COL32(180, 180, 180, 220), 0, 1.5f);
                continue;
            }
            dl->AddCircle(c, 11.0f, IM_COL32(250, 204, 21, 255), 0, 2.5f);
            const TrackEnd& te = j.ends[j.branches[std::clamp(j.active, 0, static_cast<int>(j.branches.size()) - 1)]];
            const Track& bt = ctx.rail.tracks[te.track];
            glm::dvec3 q, f;
            bt.sample(te.atEnd ? std::max(bt.length() - 12.0, 0.0) : std::min(12.0, bt.length()), q, f);
            ImVec2 d;
            if (projectPoint(vp, ctx.camPos, q, io.DisplaySize, d)) dl->AddLine(c, d, IM_COL32(74, 222, 128, 255), 4.0f);
        }

        // Wagen (auch ohne Modell sichtbar): Linie zwischen den Drehgestellen
        for (const Train::CarPose& cp : ctx.train.cars()) {
            ImVec2 a, b;
            if (projectPoint(vp, ctx.camPos, cp.a, io.DisplaySize, a) && projectPoint(vp, ctx.camPos, cp.b, io.DisplaySize, b))
                dl->AddLine(a, b, IM_COL32(74, 222, 128, 230), 5.0f);
        }
    }

    // Ausgewaehlte Map-Objekte: Rahmen um die Modell-Bounds (Hauptobjekt orange, Rest tuerkis)
    void drawSelectionOverlay(EditorContext& ctx) {
        const MapData& map = ctx.map;
        if (map.objects.empty() || terrainMode) return;
        const ImGuiIO& io = ImGui::GetIO();
        if (io.DisplaySize.x < 1.0f || io.DisplaySize.y < 1.0f) return;
        const glm::mat4 vp = projectionFor(ctx) * ctx.viewRotation;
        ImDrawList* dl = ImGui::GetBackgroundDrawList();

        static const int kEdges[12][2] = { {0,1},{2,3},{4,5},{6,7},{0,2},{1,3},{4,6},{5,7},{0,4},{1,5},{2,6},{3,7} };
        int drawn = 0;
        for (size_t i = 0; i < map.objects.size() && drawn < 400; ++i) {
            const MapObject& o = map.objects[i];
            if (!o.selected) continue;
            ++drawn;
            const bool primary = static_cast<int>(i) == mapSelected;
            const ImU32 col = primary ? IM_COL32(251, 146, 60, 255) : IM_COL32(34, 211, 238, 230);
            const float th = primary ? 2.5f : 1.5f;

            ModelBounds b;
            if (ctx.mapScene.boundsOf(o.model, b)) {
                const glm::dmat4 m = o.matrix();
                ImVec2 c[8];
                bool ok[8];
                for (int k = 0; k < 8; ++k) {
                    const glm::dvec3 local((k & 1) ? b.max.x : b.min.x, (k & 2) ? b.max.y : b.min.y, (k & 4) ? b.max.z : b.min.z);
                    const glm::dvec3 w = glm::dvec3(m * glm::dvec4(local, 1.0));
                    ok[k] = projectPoint(vp, ctx.camPos, w, io.DisplaySize, c[k]);
                }
                for (const auto& e : kEdges)
                    if (ok[e[0]] && ok[e[1]]) dl->AddLine(c[e[0]], c[e[1]], col, th);
            } else {
                ImVec2 c;
                if (projectPoint(vp, ctx.camPos, o.position, io.DisplaySize, c)) dl->AddCircle(c, 9.0f, col, 0, th);
            }
        }
    }

    // Pinsel-Ring auf dem Gelaende
    void drawBrushOverlay(EditorContext& ctx) {
        if (!terrainMode || !m_brushHit || m_terrainTool >= 2) return;
        const ImGuiIO& io = ImGui::GetIO();
        if (io.DisplaySize.x < 1.0f || io.DisplaySize.y < 1.0f) return;
        const glm::mat4 vp = projectionFor(ctx) * ctx.viewRotation;
        ImDrawList* dl = ImGui::GetBackgroundDrawList();

        const bool veg = (m_terrainTool == 1);
        const double radius = veg ? static_cast<double>(m_vegRadius) : static_cast<double>(m_brushRadius);
        const bool erase = veg && ((m_vegMode == 1) != io.KeyCtrl);
        const ImU32 col = !veg ? IM_COL32(250, 224, 80, 255) : (erase ? IM_COL32(248, 113, 113, 255) : IM_COL32(74, 222, 128, 255));

        ImVec2 prev(0, 0);
        bool prevOk = false;
        const int n = 48;
        for (int i = 0; i <= n; ++i) {
            const double a = 6.283185307179586 * (i % n) / n;
            glm::dvec3 p = m_brushPos + glm::dvec3(std::cos(a), 0.0, std::sin(a)) * radius;
            double gy;
            p.y = ctx.terrain.heightAt(p.x, p.z, gy) ? gy + 0.1 : m_brushPos.y;
            ImVec2 c;
            const bool ok = projectPoint(vp, ctx.camPos, p, io.DisplaySize, c);
            if (ok && prevOk) dl->AddLine(prev, c, col, 2.0f);
            prev = c;
            prevOk = ok;
        }
        ImVec2 centre;
        if (projectPoint(vp, ctx.camPos, m_brushPos, io.DisplaySize, centre)) dl->AddCircleFilled(centre, 3.0f, col);
    }

    // Gleis-Modus: Klick waehlt den naechsten Kontrollpunkt, Strg+Klick setzt einen neuen Punkt,
    // Shift+Klick auf eine Weiche stellt sie um
    void handleTrackClick(EditorContext& ctx) {
        const ImGuiIO& io = ImGui::GetIO();
        if (io.WantCaptureMouse || !ImGui::IsMouseClicked(ImGuiMouseButton_Left) || ImGui::IsMouseDown(ImGuiMouseButton_Right)) return;
        if (m_switchPlaceMode || axisGizmoBusy()) return;
        if (io.DisplaySize.x < 1.0f || io.DisplaySize.y < 1.0f) return;

        if (io.KeyCtrl) { addTrackPointAt(ctx, io.MousePos); return; }

        const glm::mat4 vp = projectionFor(ctx) * ctx.viewRotation;

        if (io.KeyShift) {
            float bestJ = 18.0f * 18.0f;
            int bj = -1;
            for (int ji = 0; ji < static_cast<int>(ctx.rail.junctions.size()); ++ji) {
                const Junction& j = ctx.rail.junctions[ji];
                if (j.branches.size() < 2) continue;
                ImVec2 c;
                if (!projectPoint(vp, ctx.camPos, j.pos, io.DisplaySize, c)) continue;
                const float dx = c.x - io.MousePos.x, dy = c.y - io.MousePos.y;
                if (dx * dx + dy * dy < bestJ) { bestJ = dx * dx + dy * dy; bj = ji; }
            }
            if (bj >= 0) { ctx.rail.toggleSwitch(static_cast<size_t>(bj)); ++m_serial; }
            return;
        }

        float best = 16.0f * 16.0f;
        int bt = -1, bp = -1;
        for (int ti = 0; ti < static_cast<int>(ctx.rail.tracks.size()); ++ti) {
            const Track& tr = ctx.rail.tracks[ti];
            for (int i = 0; i < static_cast<int>(tr.points.size()); ++i) {
                ImVec2 c;
                if (!projectPoint(vp, ctx.camPos, tr.points[i], io.DisplaySize, c)) continue;
                const float dx = c.x - io.MousePos.x, dy = c.y - io.MousePos.y;
                const float d2 = dx * dx + dy * dy;
                if (d2 < best) { best = d2; bt = ti; bp = i; }
            }
        }
        if (bt >= 0) { trackSel = bt; pointSel = bp; }
    }

    void addTrackPointAt(EditorContext& ctx, const ImVec2& mouse) {
        glm::dvec3 hit(0.0);
        int kind = -1;
        if (!trackPointCandidate(ctx, mouse, hit, kind)) return;

        const bool haveTrack = trackSel >= 0 && trackSel < static_cast<int>(ctx.rail.tracks.size());
        if (!haveTrack) {   // noch kein Gleis gewaehlt: neues Gleis mit diesem ersten Punkt
            Track t;
            t.name = "Gleis " + std::to_string(ctx.rail.tracks.size() + 1);
            t.model = m_defaultTrackModel;
            t.railModel = m_defaultRailModel;
            t.sleeperModel = m_defaultSleeperModel;
            t.points.push_back(hit);
            addTrackRec(ctx, std::move(t));
            pointSel = 0;
            snapEndpoint(ctx, trackSel, 0);
            return;
        }

        Track& tr = ctx.rail.tracks[trackSel];
        int at = static_cast<int>(tr.points.size());                                  // Standard: ans Ende
        if (pointSel >= 0 && pointSel < static_cast<int>(tr.points.size())) at = pointSel + 1;   // sonst hinter den gewaehlten

        // Auto-Abrunden: neuer Eckpunkt am Ende, die vorige Ecke wird sofort zum Bogen (Entwurf = die gesetzten Eckpunkte)
        if (m_autoRound && at == static_cast<int>(tr.points.size())) {
            std::vector<glm::dvec3> poly;
            if (tr.designValid()) poly = tr.design;
            else if (tr.points.size() <= 2) poly = tr.points;
            // kurzes Startstueck eines neuen Gleises ("Neues Gleis" legt 20 m an) wuerde die erste Ecke erzwingen: ersetzen
            if (poly.size() == 2 && !tr.designValid() && std::hypot(poly[1].x - poly[0].x, poly[1].z - poly[0].z) < 30.0) poly.pop_back();
            if (!poly.empty()) {
                poly.push_back(hit);
                const RoundSpec spec = roundSpecFromUi();
                RoundReport rep;
                if (tr.setDesign(poly, spec, &rep)) {
                    ctx.rail.touch(trackSel);
                    if (snapEndpoint(ctx, trackSel, static_cast<int>(tr.points.size()) - 1)) {   // rastet am Gleisende ein: Eckpunkt mitziehen
                        poly.back() = tr.points.back();
                        tr.setDesign(poly, spec, &rep);
                    }
                    finishRounding(ctx, trackSel, rep);
                    return;
                }
            } else {
                m_mapStatus = "Auto-Abrunden: dieses Gleis hat keinen Entwurf - erst 'Ecken abrunden' (Tab Gleis, Kurvenplaner). Punkt normal gesetzt.";
            }
        }
        tr.insertPoint(at, hit, at > 0 ? tr.bank(at - 1) : 0.0f);   // undoWatch legt den Undo-Eintrag an
        pointSel = at;
        ctx.rail.touch(trackSel);
        snapEndpoint(ctx, trackSel, at);   // neues Ende rastet an ein nahes Gleisende ein
    }

    // Shift + Ziehen: Rahmenauswahl (Strg dazu = zur Auswahl hinzufuegen)
    void handleBoxSelect(EditorContext& ctx) {
        const ImGuiIO& io = ImGui::GetIO();
        if (!m_boxActive) {
            if (io.KeyShift && ImGui::IsMouseClicked(ImGuiMouseButton_Left) && !io.WantCaptureMouse &&
                !gizmoHot()) {
                m_boxActive = true;
                m_boxStart = io.MousePos;
            }
            return;
        }

        const ImVec2 a = m_boxStart, b = io.MousePos;
        const ImVec2 mn(std::min(a.x, b.x), std::min(a.y, b.y)), mx(std::max(a.x, b.x), std::max(a.y, b.y));
        if (ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
            ImDrawList* dl = ImGui::GetForegroundDrawList();
            dl->AddRectFilled(mn, mx, IM_COL32(96, 165, 250, 40));
            dl->AddRect(mn, mx, IM_COL32(96, 165, 250, 220));
            return;
        }

        m_boxActive = false;
        if (mx.x - mn.x < 4.0f && mx.y - mn.y < 4.0f) return;   // nur ein Klick, kein Rahmen

        MapData& map = ctx.map;
        if (!io.KeyCtrl) clearSel(map);
        const glm::mat4 vp = projectionFor(ctx) * ctx.viewRotation;
        for (size_t i = 0; i < map.objects.size(); ++i) {
            MapObject& o = map.objects[i];
            ImVec2 c;
            if (!projectPoint(vp, ctx.camPos, o.position, io.DisplaySize, c)) continue;
            if (c.x >= mn.x && c.x <= mx.x && c.y >= mn.y && c.y <= mx.y) {
                o.selected = true;
                mapSelected = static_cast<int>(i);
            }
        }
        if (mapSelected >= 0 && !map.objects[mapSelected].selected) mapSelected = firstSelected(map);
        resnap(map);
    }

    // Gelaende-Modus: Linksklick halten malt, beim Loslassen entsteht EIN Undo-Schritt
    void handleTerrainBrush(EditorContext& ctx) {
        const ImGuiIO& io = ImGui::GetIO();
        const bool over = io.WantCaptureMouse || ImGui::IsMouseDown(ImGuiMouseButton_Right);

        m_brushHit = false;
        if (!over && ctx.mouseRay) {
            const glm::dvec3 dir = ctx.mouseRay(io.MousePos.x, io.MousePos.y);
            glm::dvec3 hit;
            if (ctx.terrain.chunkCount() > 0 && ctx.terrain.raycast(ctx.camPos, dir, 5000.0, hit)) {
                m_brushPos = hit;
                m_brushHit = true;
            } else if (std::abs(dir.y) > 1e-6) {   // noch kein Gelaende: Ebene auf Hoehe 0
                const double t = -ctx.camPos.y / dir.y;
                if (t > 0.0 && t < 5000.0) { m_brushPos = ctx.camPos + dir * t; m_brushHit = true; }
            }
        }

        const bool down = ImGui::IsMouseDown(ImGuiMouseButton_Left) && !over;
        if (down && m_brushHit) {
            if (!m_painting) {
                m_painting = true;
                m_stroke.clear();
                double y = 0.0;
                m_strokeTarget = ctx.terrain.heightAt(m_brushPos.x, m_brushPos.z, y) ? y : 0.0;   // Einebnen: Hoehe am Strichanfang
            }
            BrushMode mode = m_brushMode;
            if (io.KeyCtrl) {
                if (mode == BrushMode::Raise) mode = BrushMode::Lower;
                else if (mode == BrushMode::Lower) mode = BrushMode::Raise;
            }
            const double target = m_fixedTarget ? static_cast<double>(m_fixedTargetH) : m_strokeTarget;
            ctx.terrain.paint(m_brushPos, static_cast<double>(m_brushRadius), static_cast<double>(m_brushStrength), mode,
                              target, static_cast<double>(ctx.dt), &m_stroke);
        } else if (m_painting) {
            m_painting = false;
            commitStroke(ctx);
        }
    }

    // Punkt, an dem neue Objekte erscheinen: dort, wo die Bildmitte den Boden (y = 0) trifft, sonst 20 m voraus
    static glm::dvec3 placementPoint(const EditorContext& ctx) {
        if (!ctx.mouseRay) return ctx.camPos;
        const ImGuiIO& io = ImGui::GetIO();
        const glm::dvec3 d = ctx.mouseRay(io.DisplaySize.x * 0.5f, io.DisplaySize.y * 0.5f);
        glm::dvec3 th;
        if (ctx.terrain.chunkCount() > 0 && ctx.terrain.raycast(ctx.camPos, d, 2000.0, th)) return th;   // auf dem Gelaende
        if (d.y < -1e-4 && ctx.camPos.y > 0.0) {
            const double t = -ctx.camPos.y / d.y;
            if (t > 0.0 && t < 1000.0) return ctx.camPos + d * t;
        }
        return ctx.camPos + d * 20.0;
    }

    // ------------------------------------------------------------------ Unterer Bereich (Profiler / Assets)
    void drawBottom(EditorContext& ctx) {
        if (!ImGui::BeginTabBar("##bottomtabs")) return;
        if (showProfiler && ImGui::BeginTabItem("Profiler")) { drawProfiler(ctx); ImGui::EndTabItem(); }
        if (showAssets   && ImGui::BeginTabItem("Assets"))   { drawAssets(ctx);   ImGui::EndTabItem(); }
        ImGui::EndTabBar();
    }

    // ------------------------------------------------------------------ Asset-Browser
    // Zeigt <exe-Ordner>/assets. Doppelklick auf einen Ordner oeffnet ihn, Doppelklick auf eine .glb
    // legt sie in der Map ab (Pfad in der Map: "assets/<unterordner>/<datei>.glb").
    static std::string extOf(const std::string& n) {
        const size_t p = n.find_last_of('.');
        return p == std::string::npos ? std::string() : lowerAscii(n.substr(p));
    }

    static std::string humanBytes(uint64_t b) {
        char buf[32];
        if (b >= 1024ull * 1024ull)  std::snprintf(buf, sizeof(buf), "%.2f MB", static_cast<double>(b) / (1024.0 * 1024.0));
        else if (b >= 1024ull)       std::snprintf(buf, sizeof(buf), "%.1f KB", static_cast<double>(b) / 1024.0);
        else                         std::snprintf(buf, sizeof(buf), "%llu B", static_cast<unsigned long long>(b));
        return buf;
    }

    void scanAssets(const std::string& baseDir) {
        namespace sfs = std::filesystem;
        m_assetEntries.clear();
        std::error_code ec;
        const sfs::path dir = sfs::path(baseDir) / "assets" / m_assetDir;
        for (sfs::directory_iterator it(dir, sfs::directory_options::skip_permission_denied, ec), end;
             !ec && it != end && m_assetEntries.size() < 5000; it.increment(ec)) {
            std::error_code ec2;
            AssetEntry e;
            e.name = it->path().filename().string();
            e.dir  = it->is_directory(ec2);
            e.size = 0;
            if (!e.dir && it->is_regular_file(ec2)) e.size = static_cast<uint64_t>(it->file_size(ec2));
            m_assetEntries.push_back(std::move(e));
        }
        std::sort(m_assetEntries.begin(), m_assetEntries.end(), [](const AssetEntry& a, const AssetEntry& b) {
            if (a.dir != b.dir) return a.dir;
            return lowerAscii(a.name) < lowerAscii(b.name);
        });
        m_assetScanTime = ImGui::GetTime();
        m_assetScanDir  = m_assetDir;
        if (m_assetSel >= static_cast<int>(m_assetEntries.size())) m_assetSel = -1;
    }

    void addAsset(EditorContext& ctx, const std::string& fileName) {
        MapObject o;
        o.model    = "assets/" + (m_assetDir.empty() ? std::string() : m_assetDir + "/") + fileName;
        o.position = snapPoint(placementPoint(ctx));
        addObjectRec(ctx, o);
        m_mapStatus = "Hinzugefuegt: " + o.model;
    }

    void drawAssets(EditorContext& ctx) {
        const float fs = ImGui::GetFontSize();
        if (m_assetScanDir != m_assetDir || ImGui::GetTime() - m_assetScanTime > 2.0) scanAssets(ctx.baseDir);

        const bool selValid = m_assetSel >= 0 && m_assetSel < static_cast<int>(m_assetEntries.size());
        const bool selGlb   = selValid && !m_assetEntries[m_assetSel].dir && extOf(m_assetEntries[m_assetSel].name) == ".glb";

        // --- Kopfzeile ---
        ImGui::BeginDisabled(m_assetDir.empty());
        if (ImGui::Button("..")) {
            const size_t p = m_assetDir.find_last_of('/');
            m_assetDir = (p == std::string::npos) ? std::string() : m_assetDir.substr(0, p);
            m_assetSel = -1;
            scanAssets(ctx.baseDir);
        }
        ImGui::EndDisabled();
        ImGui::SameLine();
        ImGui::Text("assets/%s", m_assetDir.c_str());
        ImGui::SameLine();
        ImGui::SetNextItemWidth(fs * 12.0f);
        ImGui::InputTextWithHint("##assetfilter", "Suchen ...", m_assetFilter, sizeof(m_assetFilter));
        ImGui::SameLine();
        if (ImGui::Button("Aktualisieren")) scanAssets(ctx.baseDir);
        ImGui::SameLine();
        ImGui::BeginDisabled(!selGlb);
        if (ImGui::Button("Zur Map hinzufuegen") && selGlb) addAsset(ctx, m_assetEntries[m_assetSel].name);
        ImGui::EndDisabled();

        if (m_assetEntries.empty()) {
            ImGui::TextDisabled("Leer. Lege .glb-Dateien im Ordner 'assets' neben der .exe ab.");
            return;
        }

        // --- Liste ---
        const std::string filter = lowerAscii(m_assetFilter);
        std::string enterDir, addName;
        if (ImGui::BeginTable("##assetlist", 3, ImGuiTableFlags_ScrollY | ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingStretchProp)) {
            ImGui::TableSetupScrollFreeze(0, 1);
            ImGui::TableSetupColumn("Name", ImGuiTableColumnFlags_WidthStretch, 3.0f);
            ImGui::TableSetupColumn("Typ", ImGuiTableColumnFlags_WidthFixed, fs * 6.0f);
            ImGui::TableSetupColumn("Groesse", ImGuiTableColumnFlags_WidthFixed, fs * 6.0f);
            ImGui::TableHeadersRow();

            for (int i = 0; i < static_cast<int>(m_assetEntries.size()); ++i) {
                const AssetEntry& e = m_assetEntries[i];
                if (!filter.empty() && lowerAscii(e.name).find(filter) == std::string::npos) continue;
                const bool isGlb = !e.dir && extOf(e.name) == ".glb";

                ImGui::TableNextRow();
                ImGui::TableSetColumnIndex(0);
                ImGui::PushID(i);
                if (e.dir)        ImGui::PushStyleColor(ImGuiCol_Text, accent());
                else if (!isGlb)  ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyle().Colors[ImGuiCol_TextDisabled]);
                const std::string label = e.dir ? e.name + "/" : e.name;
                if (ImGui::Selectable(label.c_str(), m_assetSel == i,
                                      ImGuiSelectableFlags_SpanAllColumns | ImGuiSelectableFlags_AllowDoubleClick))
                    m_assetSel = i;
                if (ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(0)) {
                    if (e.dir) enterDir = e.name;
                    else if (isGlb) addName = e.name;
                }
                if (e.dir || !isGlb) ImGui::PopStyleColor();

                ImGui::TableSetColumnIndex(1);
                ImGui::TextDisabled("%s", e.dir ? "Ordner" : isGlb ? "3D-Modell" : "Datei");
                ImGui::TableSetColumnIndex(2);
                if (!e.dir) ImGui::TextDisabled("%s", humanBytes(e.size).c_str());
                ImGui::PopID();
            }
            ImGui::EndTable();
        }

        // Aktionen erst nach der Schleife (sie aendern die Eintragsliste)
        if (!enterDir.empty()) {
            m_assetDir = m_assetDir.empty() ? enterDir : m_assetDir + "/" + enterDir;
            m_assetSel = -1;
            scanAssets(ctx.baseDir);
        }
        if (!addName.empty()) addAsset(ctx, addName);
    }

    // ------------------------------------------------------------------ Zustand
    static constexpr int kHistory = 240;
    float m_frameMs[kHistory] = {};
    float m_gpuMs[kHistory]   = {};
    int   m_histPos = 0;


    // Asset-Browser
    struct AssetEntry { std::string name; bool dir = false; uint64_t size = 0; };
    std::vector<AssetEntry> m_assetEntries;
    std::string m_assetDir;                 // relativ zu <exe>/assets, mit '/' getrennt ("" = Wurzel)
    std::string m_assetScanDir = "?";
    double      m_assetScanTime = -100.0;
    int         m_assetSel = -1;
    char        m_assetFilter[64] = "";

    // Map-Tab
    int   m_newModel = 0;
    bool  m_glbScanned = false;
    char  m_lodFilter[96] = "";   // Filter der LOD_1-Billboard-Liste
    bool  m_lodOnlyActive = false;     // Liste: nur Modelle mit aktivem Billboard
    bool  m_lodOnlyWithLod = false;    // Liste: nur Modelle mit LOD_0/LOD_1-Paar
    bool  m_lodSaveFailed = false;
    std::vector<std::string> m_glbFiles;
    std::vector<std::string> m_texFiles;           // Bilder fuer Boden-/Schotter-Textur
    bool  m_texScanned = false;
    float m_uiGroundTile = 8.0f, m_uiBallastTile = 2.0f;
    std::string m_mapStatus;

    // Zug-Bibliothek (Ordner train/) und Physik-Tab
    std::vector<trainlib::Entry> m_trainDefs;
    bool        m_trainScanned = false;
    int         m_trainSel = -1;
    char        m_trainName[64] = "";
    std::string m_trainNewModel;
    std::string m_trainStatus;
    bool        m_trainStatusError = false;
    float       m_uiTrackRadius = 250.0f, m_uiSegLen = 8.0f, m_uiGauge = 1.435f;

    // Map-Verwaltung
    std::vector<std::string> m_maps;
    bool        m_mapsScanned = false;
    double      m_mapsScanTime = -100.0;
    std::string m_pendingOpen;         // aus dem Menue gewaehlte Map (wird in handleRequests geoeffnet)
    bool        m_openPopup = false;
    int         m_popupMode = 0;       // 0 = neue Map, 1 = speichern unter
    char        m_nameBuf[64] = "";

    // Gleise
    bool        m_trackModeNext = false;
    std::string m_defaultTrackModel;     // ALT: starres Gleisstueck
    std::string m_defaultRailModel;      // NEU: gerade Schiene (wird verbogen)
    std::string m_defaultSleeperModel;   // NEU: einzelne Schwelle

    // Undo / Redo
    std::vector<UndoCmd> m_undo, m_redo;
    std::vector<MapObject> m_watch;    // Zustand der ausgewaehlten Objekte beim letzten ruhigen Frame
    Track       m_watchTrack;
    int         m_watchTrackIdx = -1;
    TrainConfig m_watchTrain;
    int         m_watchTT = -1;
    double      m_watchTS = 0.0;
    std::string m_watchName;
    float       m_watchFogS = 0.0f, m_watchFogE = 0.0f;

    // Ungespeichert-Anzeige / Autospeichern / Beenden
    uint64_t    m_serial = 0, m_savedSerial = 0;
    bool        m_dirty = false;
    double      m_dirtySince = 0.0, m_lastSaveTime = 0.0;
    TrainConfig m_savedTrain;
    int         m_savedTrainTrack = -1;
    double      m_savedTrainS = 0.0;
    std::string m_savedName;
    float       m_savedFogS = 0.0f, m_savedFogE = 0.0f;
    bool        m_quitDialog = false, m_openQuitPopup = false;

    // Zwischenablage (Positionen relativ zum Hauptobjekt)
    std::vector<MapObject> m_clip;

    // Gelaende-Pinsel
    bool        m_terrainModeNext = false;
    BrushMode   m_brushMode = BrushMode::Raise;
    float       m_brushRadius = 20.0f, m_brushStrength = 4.0f;
    bool        m_fixedTarget = false;
    float       m_fixedTargetH = 0.0f;
    double      m_strokeTarget = 0.0;
    bool        m_painting = false;
    HeightSnapshot m_stroke;
    glm::dvec3  m_brushPos = glm::dvec3(0.0);
    bool        m_brushHit = false;
    float       m_createRadius = 128.0f;

    // Gleis-Werkzeuge
    float       m_minRadiusLimit = 150.0f, m_maxGradeLimitPct = 4.0f;
    float       m_designSpeed = 100.0f, m_maxBankDeg = 6.0f;
    // Externe Skripte
    ToolRunner  m_tool;
    int         m_toolKind = 0;          // 2 = Kachel-Texturen
    int         m_texTexels = 128;
    char        m_imgPath[512] = "";
    std::vector<std::string> m_imgFiles;
    bool        m_imgScanned = false;
    // Lage der Hoehenkarte (fuer Folge-Importe und Kachel-Texturen)
    geo::GeoRef  m_geoRef;
    std::string  m_geoRefMap;
    double       m_geoLastX = 0.0, m_geoLastZ = 0.0;
    // 2D-Karte, Linientypen, Pruefansicht, Schritte
    bool         m_map2d = false, m_mapFit = true, m_ovDirty = true, m_stepFitDone = false;
    TerrainOverview m_ov;
    int          m_ovCell = 32;
    double       m_mapCx = 0.0, m_mapCz = 0.0, m_mapScale = 0.05;
    int          m_trackView = 0;
    float        m_lineMinRadius[4] = { 300.0f, 200.0f, 100.0f, 75.0f };
    // Hoehenkarte importieren
    HeightGrid  m_hmGrid;
    float       m_hmLo = 0.0f;
    bool        m_hmFollow = true;
    int         m_hmZone = 33;          // UTM-Zone der Hoehenkarte (aus der .prj, sonst von Hand)
    bool        m_hmSouth = false;
    bool        m_hmZoneFromPrj = false;
    std::string m_hmInfo;
    std::vector<std::string> m_hmFiles;
    bool        m_hmScanned = false, m_hmAtCamera = true, m_hmNormalize = true;
    char        m_hmPath[512] = "";
    float       m_hmCell = 10.0f, m_hmMinM = 0.0f, m_hmMaxM = 1000.0f;
    int         m_hmRawW = 0;
    double      m_hmCenterX = 0.0, m_hmCenterZ = 0.0, m_hmHScale = 1.0, m_hmVScale = 1.0, m_hmBase = 0.0, m_hmEdge = 150.0;
    // Kurvenplaner (Ecken abrunden)
    bool        m_autoRound = true;
    float       m_roundRadius = 300.0f, m_roundIgnoreDeg = 1.0f, m_roundMinStraight = 0.0f;
    std::vector<RoundCorner> m_roundReport;
    int         m_roundReportTrack = -1;
    // Bogen / Gerade / Weiche anlegen
    float       m_curveRadius = 300.0f, m_curveAngle = 45.0f, m_curveTransLen = 50.0f, m_curveGradePct = 0.0f, m_curveBank = 0.0f;
    bool        m_curveRight = true, m_curveTransAuto = true, m_curveBankAuto = true;
    float       m_straightLen = 50.0f;
    float       m_switchRadius = 190.0f, m_switchBranchLen = 40.0f, m_switchStraightLen = 50.0f;
    bool        m_switchRight = true;
    bool        m_trackToTerrain = true;
    float       m_trackHeightOffset = 0.0f;
    std::string m_alongModel;
    float       m_alongSpacing = 25.0f, m_alongStart = 0.0f, m_alongOffset = 3.0f, m_alongHeight = 0.0f, m_alongYaw = 0.0f;
    // Freie Ausrichtung (Bereich "Ausrichten")
    int   m_alignMode = 0;                        // 0 = Weltachsen, 1 = Achsen des Objekts
    float m_alignStep = 15.0f, m_alignAngle = 30.0f;
    float m_alignAxis[3] = { 0.0f, 1.0f, 0.0f };
    float m_moveDelta[3] = { 0.0f, 0.0f, 0.0f };
    bool        m_alongBoth = false, m_alongRight = true, m_alongToTerrain = true;
    std::string m_newBookmark;
    bool        m_trackGizmoWasUsing = false;
    // Eigenes Achsen-Gizmo
    int         m_axisActive = -1, m_axisHoverIdx = -1;     // gezogene bzw. ueberfahrene Achse (0..2), -1 = keine
    bool        m_axisHover = false;
    glm::dvec3  m_axisStart = glm::dvec3(0.0), m_axisDir = glm::dvec3(0.0, 1.0, 0.0);
    double      m_axisT0 = 0.0;
    // Weiche per Klick setzen
    bool        m_switchPlaceMode = false, m_switchForward = true;
    // Gelaende an Gleis anpassen
    float       m_fitFlat = 3.0f, m_fitSlopeRatio = 2.0f, m_fitDepth = 0.70f, m_fitReach = 40.0f;

    // Gleis-Snapping / Streckenbau-Werkzeuge
    bool        m_trackSnap = true, m_snapPoints = true, m_snapTangent = true;
    float       m_snapPixels = 16.0f, m_snapDist = 3.0f, m_snapAngle = 6.0f;
    bool        m_autoFit = false, m_autoFitPending = false;
    int         m_autoFitTrack = -1;
    int         m_profPasses = 20;

    // Vegetations-Brush (Werkzeug im Gelaende-Tab)
    int                   m_terrainTool = 0;          // 0 = Gelaende malen, 1 = Vegetation
    bool                  m_selectTerrainTab = false; // F6: Tab "Gelaende" im naechsten Frame waehlen
    int                   m_vegMode = 0;              // 0 = Streuen, 1 = Radieren
    std::vector<VegEntry> m_vegList;
    std::string           m_vegPick;
    float       m_vegRadius = 25.0f, m_vegDensity = 6.0f, m_vegMinDist = 2.5f;
    float       m_vegTiltMax = 3.0f, m_vegMaxSlope = 40.0f, m_vegTrackClear = 6.0f;
    bool        m_vegRandYaw = true, m_vegAlignTerrain = false, m_vegAvoidTrack = true;
    bool        m_vegPainting = false;
    double      m_vegTimer = 0.0;
    glm::dvec3  m_vegLastPos = glm::dvec3(0.0);
    std::vector<MapObject> m_vegAdded, m_vegRemoved;  // Inhalt des laufenden Strichs (ein Undo-Schritt beim Loslassen)
    std::mt19937 m_rng{ 20261124u };

    // Messen / Pfad-Objekte / Pruefung / Uebersichtskarte / Parallelgleis
    glm::dvec3  m_measA = glm::dvec3(0.0), m_measB = glm::dvec3(0.0), m_measHover = glm::dvec3(0.0);
    int         m_measCount = 0;
    bool        m_measHoverOk = false;
    std::vector<glm::dvec3> m_pathPts;
    glm::dvec3  m_pathHover = glm::dvec3(0.0);
    bool        m_pathHoverOk = false;
    std::string m_pathModel;
    float       m_pathSpacing = 3.0f, m_pathOffset = 0.0f, m_pathYaw = 0.0f, m_pathScale = 1.0f, m_pathJitter = 0.0f;
    bool        m_pathClosed = false, m_pathSmooth = true, m_pathToTerrain = true, m_pathBoth = false;
    std::vector<CheckIssue> m_issues;
    bool        m_checkRun = false;
    float       m_checkClear = 2.0f;
    float       m_ovHalf = 1000.0f;
    bool        m_ovObjects = true;
    float       m_parDist = 4.5f;
    int         m_parCount = 1;
    bool        m_parRight = true;

    // Rahmenauswahl
    bool        m_boxActive = false;
    ImVec2      m_boxStart = ImVec2(0.0f, 0.0f);
};