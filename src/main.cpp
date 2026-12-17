#include <iostream>
#include <fstream>
#include <vector>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>
#include <filesystem>

// SDL3
#include <SDL3/SDL.h>

// Glad & OpenGL
#include <glad/glad.h>

// GLM
#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>

// ImGui
#include <imgui.h>
#include <backends/imgui_impl_sdl3.h>
#include <backends/imgui_impl_opengl3.h>

// Engine
#include "renderer/renderer.h"
#include "rail/track.h"
#include "rail/train.h"
#include "terrain/terrain.h"
#include "renderer/texture_streamer.h"   // Kachel-Texturen im Hintergrund laden, Speicher begrenzen
#include "rail/operations.h"            // Signale, Tempolimits, Bahnhoefe, Fahrplan, Wertung
#include "rail/operations_ui.h"         // Anzeige, Markierungen, Editor-Fenster, Hauptmenue
#include "rail/signal_models.h"        // 3D-Signale, Tempotafeln, Bahnhofsschilder
#include "rail/ops_runtime.h"          // Betriebsregeln (Lua-Huelle)
#include "script/lua_vm.h"             // LuaJIT
#include "script/lua_api.h"            // Welt-Zugriff fuer Skripte
#include "rail/map_assistant.h"        // Checkliste, Fehlerliste, Tunnel, Wasser, Bewuchs-Regeln
#include "terrain/vegetation.h"         // Bewuchs als Regel (vegetation.json)
#include "ui/editor_ui.h"
#include "map/map.h"
#include "engine_config.h"
#include "input_map.h"   // Aktionen, Tastenbelegung, Gamepad
#include "audio/audio.h"       // synthetisierter Zugklang
#include "physics/physics_world.h"
#include "physics/physics_debug_draw.h"

// Freie Kamera (double-Praezision)
struct FlyCamera {
    glm::dvec3 position = glm::dvec3(0.0, 15.0, 40.0);
    float yaw = -1.5708f;
    float pitch = 0.0f;
    float speed = 15.0f;

    glm::vec3 forward() const {
        return glm::normalize(glm::vec3(std::cos(pitch) * std::cos(yaw),
                                        std::sin(pitch),
                                        std::cos(pitch) * std::sin(yaw)));
    }
    glm::vec3 right() const { return glm::normalize(glm::cross(forward(), glm::vec3(0, 1, 0))); }
    glm::mat4 viewRotation() const { return glm::lookAt(glm::vec3(0.0f), forward(), glm::vec3(0, 1, 0)); }

    void setDirection(const glm::dvec3& d) {
        const glm::vec3 n = glm::vec3(glm::normalize(d));
        yaw = std::atan2(n.z, n.x);
        pitch = std::asin(glm::clamp(n.y, -1.0f, 1.0f));
    }
    void lookAt(const glm::dvec3& target) { setDirection(target - position); }
};

int main(int argc, char* argv[]) {
    (void)argc; (void)argv;
    namespace fs = std::filesystem;

    if (!SDL_Init(SDL_INIT_VIDEO)) {
        std::cerr << "Fehler beim Initialisieren von SDL3: " << SDL_GetError() << std::endl;
        return -1;
    }

    // Engine-Einstellungen: <exe-Ordner>/conf.json (fehlt sie, gelten die Standardwerte und die Datei wird angelegt)
    std::string exeDir;
    if (const char* b = SDL_GetBasePath()) exeDir = b;
    EngineConfig config;
    config.load(exeDir + "conf.json");

    Renderer::configureGLAttributes(0);   // Das Fenster braucht kein MSAA: die Szene ist offscreen, MSAA steht in RenderSettings::msaaSamples
    SDL_WindowFlags winFlags = SDL_WINDOW_OPENGL | SDL_WINDOW_RESIZABLE;
    if (config.fullscreen) winFlags |= SDL_WINDOW_FULLSCREEN;
    SDL_Window* window = SDL_CreateWindow("Railworks Austria Engine", config.windowW, config.windowH, winFlags);
    if (!window) {
        std::cerr << "Fehler beim Erstellen des SDL-Fensters: " << SDL_GetError() << std::endl;
        SDL_Quit();
        return -1;
    }

    Renderer renderer;
    if (!renderer.init(window)) {
        std::cerr << "Kritischer Fehler: Renderer konnte nicht initialisiert werden!" << std::endl;
        SDL_DestroyWindow(window);
        SDL_Quit();
        return -1;
    }

    // Physik-Anzeige (Jolt): Gleis- und Wagen-Collider als Linien. Standard aus, Taste F3. Solange sie aus ist, kostet sie nichts
    // (keine Collider, kein Neuaufbau). Der Zug faehrt weiter mit der Schienenphysik (rail/train.cpp).
    PhysicsWorld physics;
    PhysicsDebugDraw physDraw;
    if (!physics.init()) std::cerr << "Physik-Welt konnte nicht gestartet werden - Physik-Anzeige aus." << std::endl;
    if (!physDraw.init()) std::cerr << "Debug-Anzeige nicht verfuegbar (Taste F3 ohne Wirkung)." << std::endl;
    physDraw.settings.customColor = config.physCustomColor;   // Linienfarbe aus conf.json
    std::copy(config.physColor, config.physColor + 3, physDraw.settings.color);

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    ImGui::StyleColorsDark();

    SDL_GLContext glContext = SDL_GL_GetCurrentContext();
    ImGui_ImplSDL3_InitForOpenGL(window, glContext);
    ImGui_ImplOpenGL3_Init("#version 460 core");

    EditorUI editor;
    editor.init();

    {   // Qualitaet: erst die Stufe aus conf.json (Standard: Niedrig), dann die einzelnen Werte darueber
        QualityPreset preset = QualityPreset::Low;
        config.presetFromConfig(preset);
        renderer.setQualityPreset(preset);
        config.applyTo(renderer.settings);
    }

    // Ordner der .exe (mit abschliessendem Trennzeichen) - Modelle und Maps liegen daneben
    std::string baseDir;
    if (const char* base = SDL_GetBasePath()) baseDir = base;
    renderer.setModelBaseDir(baseDir);   // Schluessel fuer "LOD_1 zur Kamera drehen" (relativ zum exe-Ordner)
    {   // Asset-Ordner anlegen (der Asset-Browser im Editor zeigt <exe-Ordner>/assets)
        std::error_code ec;
        fs::create_directories(baseDir + "assets", ec);
        fs::create_directories(baseDir + trainlib::kFolder, ec);   // Spielerzuege: train/<Name>.glb + <Name>.json
    }

    // Eingabe (Tastatur + Gamepad, einstellbar) und Audio
    SDL_InitSubSystem(SDL_INIT_AUDIO | SDL_INIT_GAMEPAD);   // optional: fehlt Audio/Gamepad, laeuft die Engine trotzdem
    InputMap input;
    input.load(baseDir + "input.json");
    if (!fs::exists(baseDir + "input.json")) input.save(baseDir + "input.json");   // erster Start: Datei zum Bearbeiten anlegen
    input.openExisting();
    TrainAudio audio;
    audio.init();

    FlyCamera camera;
    camera.lookAt(glm::dvec3(0.0, 0.0, 0.0));
    camera.speed = config.cameraSpeed;

    const float nearPlane = 0.1f;
    const float viewDistance = 2000.0f;
    renderer.env.fogStart = viewDistance * 0.25f;
    renderer.env.fogEnd = viewDistance * 0.95f;

    float hour = 12.0f;
    bool headlight = false;
    bool drawScene = true;
    bool mouseLook = false;
    bool cabCamera = false;      // Fuehrerstand-Kamera (Taste C)
    // Fuehrerstand: Blickrichtung = Fahrtrichtung des Zuges (folgt Kurven und Steigungen); die Maus dreht nur den Blick DARUEBER (Offset)
    double cabHeading = 0.0, cabSlope = 0.0;     // geglaettete Zugrichtung (Winkel um Y bzw. Steigung)
    float  cabYawOffset = 0.0f, cabPitchOffset = 0.0f;
    float fovDeg = config.fovDeg;
    float timeScale = 0.0f;      // Spielminuten pro Sekunde (0 = Uhrzeit steht)

    // ---------------------------------------------------------------------------------------
    // Maps: <exe-Ordner>/maps/<name>/  (map.json = Kopf, chunks/<x>_<z>.json = ein Chunk pro Rasterfeld,
    // rail.json = Gleise + Zug). Zuletzt benutzte Map steht in maps/last.txt. Im Editor (Datei-Menue / Tab "Map")
    // gibt es Neu / Oeffnen / Speichern unter. Es sind immer nur die Chunks um die Kamera geladen; weiter
    // entfernte werden beim Entladen gespeichert (falls geaendert).
    // ---------------------------------------------------------------------------------------
    const std::string mapsRoot = baseDir + "maps/";
    {
        std::error_code ec;
        fs::create_directories(mapsRoot, ec);
        // Einmalige Umstellung: der Ordner "map" (Chunk-Format ohne Mehrfach-Maps) wird zu "maps/default"
        const fs::path oldDir = fs::path(baseDir) / "map";
        const fs::path defDir = fs::path(mapsRoot) / "default";
        if (!fs::exists(defDir, ec) && fs::exists(oldDir / "map.json", ec)) fs::rename(oldDir, defDir, ec);
    }
    std::string mapName = "default";
    {
        std::ifstream f(mapsRoot + "last.txt");
        std::string n;
        if (f >> n && fs::exists(fs::path(mapsRoot) / n / "map.json")) mapName = n;
    }
    std::string mapPath = mapsRoot + mapName;
    renderer.setLodConfigDir(mapPath);   // LOD-Billboards gehoeren zur Map: <Map-Ordner>/lod_billboards.txt
    renderer.loadLodBillboards();        // (fehlt sie dort, dient die alte Datei im exe-Ordner als Vorlage)

    MapData map;
    MapScene mapScene;
    RailWorld rail;
    RailScene railScene;
    Train train;
    Terrain terrain;
    bool mapReadOnly = false;   // Map existiert, ist aber unlesbar -> NICHT ueberschreiben (Speichern gesperrt)
    {
        const std::string legacyPath = baseDir + "map.json";   // alte Einzeldatei (Format v1/v2)
        if (!map.load(mapPath)) {
            if (fs::exists(fs::path(mapPath) / "map.json")) {
                mapReadOnly = true;
                std::cerr << "Map: " << mapPath << " ist unlesbar und wird nicht automatisch ueberschrieben." << std::endl;
            } else if (fs::exists(legacyPath)) {
                if (map.importLegacy(legacyPath) && map.save(mapPath)) {
                    std::error_code ec;
                    fs::rename(legacyPath, legacyPath + ".bak", ec);
                    std::cout << "Map: alte map.json in Chunks umgewandelt (Sicherung: map.json.bak)" << std::endl;
                } else {
                    mapReadOnly = true;
                    std::cerr << "Map: " << legacyPath << " konnte nicht umgewandelt werden." << std::endl;
                }
            } else {
                map.name = mapName;
                map.timeOfDay = hour;
                map.save(mapPath);
            }
        }
        if (!mapReadOnly && !rail.load(mapPath)) {
            mapReadOnly = true;
            std::cerr << "Rail: " << mapPath << "/rail.json ist unlesbar - Speichern gesperrt." << std::endl;
        }
    }
    hour = map.timeOfDay;
    if (map.fogEnd > 0.0f) {   // gespeicherte Sicht/Nebel und Start-Kamera der Map
        if (map.fogStart >= 0.0f) renderer.env.fogStart = map.fogStart;
        renderer.env.fogEnd = map.fogEnd;
    }
    if (map.hasCamera) {
        camera.position = map.camPos;
        camera.yaw = map.camYaw;
        camera.pitch = map.camPitch;
    }
    TextureStreamer texStreamer(renderer);
    terrain.setTextureStreamer(&texStreamer);
    terrain.configure(map.chunkSize);
    terrain.setAssetDir(baseDir);   // Texturen (Boden) relativ zum Asset-Ordner
    // Occlusion Culling: der Renderer fragt die Gelaendehoehe ab, um weit entfernte Objekte hinter Bergruecken wegzulassen
    renderer.setTerrainHeightFunction([&terrain](double x, double z, double& y) { return terrain.heightAt(x, z, y); });
    terrain.open(mapPath + "/terrain");
    terrain.stream(camera.position, map.loadRadius, map.unloadRadius, true);   // Gelaende um die Kamera sofort laden
    {
        int noSelection = -1;
        map.stream(camera.position, noSelection, true);          // Start: alle Chunks um die Kamera sofort laden
    }
    mapScene.build(renderer, map, baseDir);
    train.reset(rail);

    // Bewuchs (Regeln), Signalmodelle, Map-Assistent
    veg::ScatterLayer scatter;
    SignalModels signalModels;
    signalModels.init(renderer);
    assist::State assistState;
    bool assistOpen = false;
    float relinkTimer = 0.0f;

    // Betrieb: Signale, Tempolimits, Bahnhoefe, Fahrplan (operations.json im Map-Ordner)
    ops::Data opsData;
    ops::Runtime opsRt;
    std::string opsMapPath;
    bool opsDirty = false, opsSaveReq = false, opsTestReq = false, opsEditorOpen = false;

    // Lua (LuaJIT): Betriebsregeln, Kartenpruefung, Bedienung. Skripte in <Spielordner>/scripts/ (F6 laedt sie neu)
    script::Engine::get().init(baseDir + "scripts/");
    script::refs().rail = &rail;
    script::refs().terrain = &terrain;
    script::refs().data = &opsData;
    script::refs().vegRules = &scatter.rules();
    script::refs().baseDir = &baseDir;
    script::registerApi();
    script::boot();   // Startpruefung: alle Skripte und Zugprofile laden, Fehler sofort melden
    auto syncOps = [&]() {   // Map gewechselt -> Betriebsdaten der neuen Map laden (die der alten vorher speichern)
        if (mapPath == opsMapPath) return;
        if (opsDirty && !opsMapPath.empty()) ops::save(opsMapPath, opsData);
        opsData = ops::Data();
        ops::load(mapPath, opsData);
        opsMapPath = mapPath;
        opsDirty = false;
        opsRt.stop();
        { veg::Rules vr; veg::load(mapPath, vr); scatter.setRules(vr); }   // Bewuchs-Regeln der neuen Map
        assistState = assist::State();
        if (ops::relinkAll(rail, opsData) > 0) opsDirty = true;            // Gleis-Zuordnung pruefen
    };
    syncOps();
    std::vector<opsui::MapEntry> menuMaps = opsui::listMaps(mapsRoot);
    int menuSel = -1;
    for (size_t i = 0; i < menuMaps.size(); ++i) if (menuMaps[i].folder == fs::path(mapPath).filename().string()) menuSel = static_cast<int>(i);
    std::string pendingMapName;      // Hauptmenue: Map, die fuer die Fahrt geoeffnet wird
    bool pendingPlay = false;        // Fahrt startet, sobald die Map geladen ist
    bool wantCab = false;            // Fuehrerstand-Kamera einschalten, sobald der Zug gueltig ist

    // Fahrbedienung
    float throttle = 0.0f;
    float brake = 0.0f;
    // Fahrpult: Fahrstufe 0..8, Wendeschalter (+1 vor / -1 zurueck), Bremsstufe 0..1 in Viertelschritten
    int   notch = 0;
    int   reverser = 1;
    float brakeLevel = 0.0f;
    bool  showHud = true;

    // Mausstrahl durch den Bildpunkt (mx, my) in Fenster-Koordinaten (Richtung normalisiert)
    auto mouseRay = [&](float mx, float my) {
        int w = 1, h = 1;
        SDL_GetWindowSize(window, &w, &h);
        w = std::max(w, 1);
        h = std::max(h, 1);
        const float tanHalf = std::tan(glm::radians(fovDeg) * 0.5f);
        const float nx = (2.0f * mx / static_cast<float>(w) - 1.0f) * tanHalf * (static_cast<float>(w) / static_cast<float>(h));
        const float ny = (1.0f - 2.0f * my / static_cast<float>(h)) * tanHalf;
        const glm::vec3 f = camera.forward(), r = camera.right();
        const glm::vec3 u = glm::cross(r, f);
        return glm::normalize(glm::dvec3(f + r * nx + u * ny));
    };
    auto rebuildMap = [&]() { mapScene.build(renderer, map, baseDir); renderer.markSceneDirty(); };

    // Taste T: die naechste Weiche (im Umkreis von 400 m um die Zugspitze, sonst um die Kamera) umstellen
    auto toggleNearestSwitch = [&]() {
        glm::dvec3 p = camera.position, f;
        train.frontPose(p, f);
        int best = -1;
        double bestD = 400.0;
        for (size_t i = 0; i < rail.junctions.size(); ++i) {
            if (rail.junctions[i].branches.size() < 2) continue;
            const double d = glm::length(rail.junctions[i].pos - p);
            if (d < bestD) { bestD = d; best = static_cast<int>(i); }
        }
        if (best >= 0) rail.toggleSwitch(static_cast<size_t>(best));
    };

    // Fuehrerstand-Kamera ein/aus (Blick geradeaus in Fahrtrichtung)
    auto toggleCab = [&]() {
        cabCamera = !cabCamera;
        glm::dvec3 p, f;
        if (cabCamera && train.frontPose(p, f) && glm::length(f) > 1e-6) {
            f = glm::normalize(f);
            camera.position = p;
            cabHeading = std::atan2(f.z, f.x);
            cabSlope = std::asin(glm::clamp(f.y, -1.0, 1.0));
            cabYawOffset = cabPitchOffset = 0.0f;
            camera.yaw = static_cast<float>(cabHeading);
            camera.pitch = static_cast<float>(cabSlope);
        } else {
            cabCamera = false;
        }
    };

    // Spielmodus: Editor (wie bisher) oder Spiel (Editor-Oberflaeche aus, Fuehrerstand, Esc = Pause)
    enum class Mode { Menu, Editor, Play };
    Mode mode = menuMaps.empty() ? Mode::Editor : Mode::Menu;   // Start im Hauptmenue (ohne Maps direkt im Editor)
    if (mode == Mode::Menu) editor.visible = false;
    bool paused = false;
    int  rebindIndex = -1;   // >= 0: Pausemenue wartet auf die neue Taste fuer diese Aktion

    // Fahrt von vorn: Zug auf den Start, Bedienung zurueck, Fahrplan/Uhr starten
    auto startRun = [&]() {
        train.reset(rail);
        notch = 0; reverser = 1; brakeLevel = 0.0f;
        opsRt.start(opsData, ops::loadScenarioText(mapPath));   // <map>/scenario.lua (optional)
    };

    // Bedienung (Fahrstufe, Bremse, Wendeschalter) laeuft in scripts/s_controls.lua. Faellt das Skript aus, gilt die einfache Standardbelegung.
    auto luaControl = [&](const char* name) {
        script::ControlState cs;
        cs.notch = notch; cs.brake = brakeLevel; cs.reverser = reverser; cs.speed = train.speed();
        if (script::applyControl(name, cs)) { notch = cs.notch; brakeLevel = cs.brake; reverser = cs.reverser; return; }
        const std::string n = name;   // Rueckfall
        if (n == "throttleUp") notch = std::min(notch + 1, 8);
        else if (n == "throttleDown") notch = std::max(notch - 1, 0);
        else if (n == "throttleZero") notch = 0;
        else if (n == "reverser") { if (std::abs(train.speed()) < 0.5) { reverser = -reverser; notch = 0; } }
        else if (n == "brakeApply") brakeLevel = std::min(brakeLevel + 0.25f, 1.0f);
        else if (n == "brakeRelease") brakeLevel = std::max(brakeLevel - 0.25f, 0.0f);
    };

    // Alle Aktionen (Tastatur UND Gamepad) laufen hier zusammen
    auto applyAction = [&](Action a) {
        if (mode == Mode::Menu && a != Action::ToggleMode) return;             // im Hauptmenue nur F10 (-> Editor)
        if (paused && a != Action::Pause && a != Action::ToggleMode) return;   // in der Pause keine Fahrbefehle
        switch (a) {
            case Action::ThrottleUp:     luaControl("throttleUp"); break;
            case Action::ThrottleDown:   luaControl("throttleDown"); break;
            case Action::ThrottleZero:   luaControl("throttleZero"); break;
            case Action::Reverser:       luaControl("reverser"); break;
            case Action::BrakeApply:     luaControl("brakeApply"); break;
            case Action::BrakeRelease:   luaControl("brakeRelease"); break;
            case Action::ToggleHud:      showHud = !showHud; break;
            case Action::ToggleSwitch:   toggleNearestSwitch(); break;
            case Action::ToggleCab:      toggleCab(); break;
            case Action::Pause:          if (mode == Mode::Play) { paused = !paused; rebindIndex = -1; } break;
            case Action::ToggleMode:
                if (mode == Mode::Menu) { mode = Mode::Editor; editor.visible = true; break; }
                mode = mode == Mode::Editor ? Mode::Play : Mode::Editor;
                paused = false;
                rebindIndex = -1;
                editor.visible = (mode == Mode::Editor);
                if (mode == Mode::Play) { startRun(); wantCab = true; }   // Probefahrt aus dem Editor: von vorn mit Fahrplan
                else opsRt.stop();
                break;
            default: break;
        }
    };

    // Pausemenue (nur im Spielmodus): Weiter, Tastenbelegung, Lautstaerke, Beenden
    float masterVolume = 0.6f;
    auto drawPauseMenu = [&]() {
        if (mode != Mode::Play || !paused) return;
        ImGui::SetNextWindowPos(ImVec2(io.DisplaySize.x * 0.5f, io.DisplaySize.y * 0.5f), ImGuiCond_Always, ImVec2(0.5f, 0.5f));
        ImGui::SetNextWindowBgAlpha(0.92f);
        if (ImGui::Begin("Pause", nullptr, ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoSavedSettings)) {
            if (ImGui::Button("Weiter", ImVec2(260, 0))) paused = false;
            ImGui::SliderFloat("Lautstaerke", &masterVolume, 0.0f, 1.0f);
            if (ImGui::CollapsingHeader("Tastenbelegung")) {
                for (int i = 0; i < InputMap::kCount; ++i) {
                    const Action a = static_cast<Action>(i);
                    ImGui::PushID(i);
                    ImGui::TextUnformatted(InputMap::label(a));
                    ImGui::SameLine(210.0f);
                    const std::string cap = rebindIndex == i ? std::string("Taste druecken ...") : input.keyName(a);
                    if (ImGui::Button(cap.c_str(), ImVec2(130, 0))) rebindIndex = i;
                    ImGui::PopID();
                }
                if (input.hasPad()) ImGui::TextDisabled("Gamepad: Stick/Steuerkreuz = Fahrstufe, LT = Vollbremsung, RB/LB = Bremse");
                if (ImGui::Button("Standard")) { input.setDefaults(); input.save(baseDir + "input.json"); }
            }
            if (ImGui::Button("Hauptmenue", ImVec2(260, 0))) {
                mode = Mode::Menu; paused = false; editor.visible = false; opsRt.stop(); notch = 0; brakeLevel = 0.0f;
                if (opsDirty) { ops::save(mapPath, opsData); opsDirty = false; }
                menuMaps = opsui::listMaps(mapsRoot);
            }
            if (ImGui::Button("Zurueck zum Editor", ImVec2(260, 0))) { applyAction(Action::ToggleMode); }
            if (ImGui::Button("Beenden", ImVec2(260, 0))) {   // der Editor fragt bei Aenderungen nach
                mode = Mode::Editor; paused = false; editor.visible = true; editor.quitRequested = true;
            }
        }
        ImGui::End();
    };

    // Map-Objekt mit der Maus verschieben (auf der Hoehe, in der es angeklickt wurde)
    bool       mapDragging = false;
    double     mapDragY = 0.0;
    glm::dvec3 mapDragOffset(0.0);
    glm::dvec3 mapDragStart(0.0);                 // Position des Objekts beim Anklicken (Basis der Achsensperre)
    glm::dvec3 mapDragNormal(0.0, 0.0, 1.0);      // Ebene fuer senkrechtes Ziehen (zeigt zur Kamera)
    int        mapDragAxis = 0;                   // 0 = frei (waagerecht), 1 = nur X, 2 = nur Y (senkrecht), 3 = nur Z
    bool       mapRebuildPending = false;         // Karte wurde beim Ziehen veraendert: pro Frame nur EINMAL neu aufbauen (nicht pro Mausereignis)

    if (!config.existed()) {   // erster Start: conf.json mit den Standardwerten anlegen, damit man sie bearbeiten kann
        config.physCustomColor = physDraw.settings.customColor;
    std::copy(physDraw.settings.color, physDraw.settings.color + 3, config.physColor);
    config.capture(renderer.settings, renderer.qualityPreset(), window, camera.speed, fovDeg);
        config.save();
    }

    Uint64 lastTicks = SDL_GetTicksNS();

    // Szene nur bei Aenderungen neu zeichnen: Merkmale des letzten Frames zum Vergleich
    struct SceneSig {
        uint32_t   railRev = 0, terrainRev = 0;
        size_t     meshes = 0, textures = 0;
        bool       hasPose = false;
        glm::dvec3 trainPos = glm::dvec3(0.0), trainFwd = glm::dvec3(0.0);
        bool       headlight = false, drawScene = true, grid = false, physDraw = false;
        float      gridCell = 0.0f;
        uint32_t   opsSig = 0, scatterGen = 0;   // Signalzustaende, Bewuchs neu verteilt
        bool operator==(const SceneSig& o) const {
            if (opsSig != o.opsSig || scatterGen != o.scatterGen) return false;
            return railRev == o.railRev && terrainRev == o.terrainRev && meshes == o.meshes && textures == o.textures &&
                   hasPose == o.hasPose && trainPos == o.trainPos && trainFwd == o.trainFwd &&
                   headlight == o.headlight && drawScene == o.drawScene && grid == o.grid && gridCell == o.gridCell && physDraw == o.physDraw;
        }
    } lastSig;
    bool lastInteraction = false;
    // Fahrpult: Tacho mit Kurvengeschwindigkeit, Fahrstufe, Bremse, Wendeschalter, Zugkraft, Steigung
    auto drawHud = [&]() {
        if (!showHud || !train.valid()) return;
        ImDrawList* dl = ImGui::GetForegroundDrawList();
        const ImVec2 ds = io.DisplaySize;
        if (ds.x < 200.0f || ds.y < 200.0f) return;
        constexpr float kHudPi = 3.14159265f;
        const float u = std::max(ds.y / 1080.0f, 0.6f);
        const float R = 78.0f * u;
        const ImVec2 c(ds.x * 0.5f, ds.y - R - 34.0f * u);
        const double kmh = std::abs(train.speed()) * 3.6;
        const double vmax = std::max(static_cast<double>(rail.train.maxSpeed) * 3.6, 20.0);
        const double scaleMax = std::ceil(vmax / 20.0) * 20.0;
        const float a0 = 0.75f * kHudPi, a1 = 2.25f * kHudPi;
        const double lim = train.curveLimit() * 3.6;
        const bool hasLim = lim < 1000.0;
        const bool over = hasLim && kmh > lim + 1.0;

        // Tafel
        dl->AddRectFilled(ImVec2(c.x - 3.0f * R, c.y - R - 14.0f * u), ImVec2(c.x + 3.0f * R, ds.y - 8.0f * u), IM_COL32(14, 17, 23, 175), 10.0f * u);

        // Tacho
        dl->PathArcTo(c, R, a0, a1, 56);
        dl->PathStroke(IM_COL32(70, 76, 92, 255), 0, 9.0f * u);
        const float frac = static_cast<float>(std::clamp(kmh / scaleMax, 0.0, 1.0));
        if (frac > 0.004f) {
            dl->PathArcTo(c, R, a0, a0 + (a1 - a0) * frac, 56);
            dl->PathStroke(over ? IM_COL32(239, 68, 68, 255) : IM_COL32(74, 222, 128, 255), 0, 9.0f * u);
        }
        const double labelStep = scaleMax <= 120.0 ? 20.0 : 40.0;
        for (double v = 0.0; v <= scaleMax + 0.01; v += 20.0) {
            const float ang = a0 + (a1 - a0) * static_cast<float>(v / scaleMax);
            const ImVec2 p0(c.x + std::cos(ang) * (R - 9.0f * u), c.y + std::sin(ang) * (R - 9.0f * u));
            const ImVec2 p1(c.x + std::cos(ang) * (R - 15.0f * u), c.y + std::sin(ang) * (R - 15.0f * u));
            dl->AddLine(p0, p1, IM_COL32(200, 205, 215, 220), 1.5f);
            if (std::fmod(v, labelStep) < 0.01) {
                char t[16];
                std::snprintf(t, sizeof(t), "%.0f", v);
                const ImVec2 ts = ImGui::CalcTextSize(t);
                dl->AddText(ImVec2(c.x + std::cos(ang) * (R - 26.0f * u) - ts.x * 0.5f, c.y + std::sin(ang) * (R - 26.0f * u) - ts.y * 0.5f),
                            IM_COL32(200, 205, 215, 220), t);
            }
        }
        if (hasLim && lim < scaleMax) {   // gelbe Marke: empfohlene Hoechstgeschwindigkeit in der Kurve
            const float ang = a0 + (a1 - a0) * static_cast<float>(lim / scaleMax);
            dl->AddLine(ImVec2(c.x + std::cos(ang) * (R - 12.0f * u), c.y + std::sin(ang) * (R - 12.0f * u)),
                        ImVec2(c.x + std::cos(ang) * (R + 12.0f * u), c.y + std::sin(ang) * (R + 12.0f * u)), IM_COL32(250, 204, 21, 255), 3.0f);
        }
        {
            char t[16];
            std::snprintf(t, sizeof(t), "%.0f", kmh);
            const float fsz = ImGui::GetFontSize() * 2.6f * u;
            const ImVec2 ts = ImGui::GetFont()->CalcTextSizeA(fsz, 1.0e6f, 0.0f, t);
            dl->AddText(ImGui::GetFont(), fsz, ImVec2(c.x - ts.x * 0.5f, c.y - ts.y * 0.5f - 4.0f * u), IM_COL32(245, 247, 250, 255), t);
            const ImVec2 us = ImGui::CalcTextSize("km/h");
            dl->AddText(ImVec2(c.x - us.x * 0.5f, c.y + ts.y * 0.5f - 2.0f * u), IM_COL32(160, 168, 180, 255), "km/h");
        }

        // Balken: n Segmente, die ersten `on` gefuellt
        auto bar = [&](float x, float y, int n, int on, ImU32 colOn) {
            const float w = 15.0f * u, h = 13.0f * u, g = 3.0f * u;
            for (int i = 0; i < n; ++i)
                dl->AddRectFilled(ImVec2(x + i * (w + g), y), ImVec2(x + i * (w + g) + w, y + h), i < on ? colOn : IM_COL32(60, 66, 80, 255), 2.0f);
        };
        char buf[96];
        const float lx = c.x - 3.0f * R + 14.0f * u;       // linke Spalte
        const float rx = c.x + R + 28.0f * u;              // rechte Spalte
        float y = c.y - R + 2.0f * u;
        const float lh = ImGui::GetTextLineHeightWithSpacing();

        std::snprintf(buf, sizeof(buf), "Fahrstufe %d/8", notch);
        dl->AddText(ImVec2(lx, y), IM_COL32(220, 224, 232, 255), buf);
        bar(lx, y + lh, 8, notch, IM_COL32(74, 222, 128, 255));
        y += lh * 2.0f + 8.0f * u;
        std::snprintf(buf, sizeof(buf), "Wendeschalter: %s", reverser > 0 ? "VOR" : "RUECK");
        dl->AddText(ImVec2(lx, y), IM_COL32(220, 224, 232, 255), buf);
        y += lh;
        std::snprintf(buf, sizeof(buf), "Zugkraft %.0f kN", train.tractiveForce() / 1000.0 * (train.speed() < -0.1 ? -1.0 : 1.0));
        dl->AddText(ImVec2(lx, y), IM_COL32(160, 168, 180, 255), buf);

        y = c.y - R + 2.0f * u;
        const int bq = static_cast<int>(std::lround(brake * 4.0f));
        std::snprintf(buf, sizeof(buf), "Bremse %.0f%%", brake * 100.0f);
        dl->AddText(ImVec2(rx, y), IM_COL32(220, 224, 232, 255), buf);
        bar(rx, y + lh, 4, bq, IM_COL32(248, 113, 113, 255));
        y += lh * 2.0f + 8.0f * u;
        std::snprintf(buf, sizeof(buf), "Steigung %+.1f %%", train.gradient() * 100.0);
        dl->AddText(ImVec2(rx, y), IM_COL32(220, 224, 232, 255), buf);
        y += lh;
        if (hasLim) std::snprintf(buf, sizeof(buf), "Kurve: max %.0f km/h", lim);
        else        std::snprintf(buf, sizeof(buf), "Gerade Strecke");
        dl->AddText(ImVec2(rx, y), over ? IM_COL32(248, 113, 113, 255) : IM_COL32(160, 168, 180, 255), buf);

        // Warnung vor einer Kurve voraus
        double ahead = 0.0;
        const double aLim = train.curveLimitAhead(rail, 500.0, &ahead) * 3.6;
        if (aLim < 1000.0 && kmh > aLim + 1.0 && ahead > 1.0) {
            std::snprintf(buf, sizeof(buf), "Kurve in %.0f m: max %.0f km/h", ahead, aLim);
            const ImVec2 ts = ImGui::CalcTextSize(buf);
            dl->AddText(ImVec2(c.x - ts.x * 0.5f, c.y - R - 36.0f * u), IM_COL32(250, 204, 21, 255), buf);
        }
        const char* help = "Pfeil hoch/runter: Fahrstufe | B/V: Bremse | Leertaste: Vollbremsung | R: Wendeschalter | T: Weiche | C: Fuehrerstand | H: Pult aus";
        const ImVec2 hs = ImGui::CalcTextSize(help);
        dl->AddText(ImVec2(c.x - hs.x * 0.5f, ds.y - 8.0f * u - hs.y - 2.0f * u), IM_COL32(120, 128, 142, 255), help);
    };

    int  railSettleFrames = 0;

    bool running = true;
    while (running) {
        Uint64 now = SDL_GetTicksNS();
        float dt = std::min(static_cast<float>(now - lastTicks) * 1e-9f, 0.1f);
        lastTicks = now;

        SDL_Event event;
        while (SDL_PollEvent(&event)) {
            ImGui_ImplSDL3_ProcessEvent(&event);
            input.onDeviceEvent(event);   // Gamepad angesteckt / entfernt
            if (event.type == SDL_EVENT_GAMEPAD_BUTTON_DOWN) {
                Action pa;
                if (input.fromPadButton(static_cast<SDL_GamepadButton>(event.gbutton.button), pa)) applyAction(pa);
            }

            if (event.type == SDL_EVENT_QUIT) editor.quitRequested = true;   // Editor fragt bei Aenderungen nach

            if (event.type == SDL_EVENT_WINDOW_FOCUS_LOST) {   // Fokus weg (Alt+Tab): Mausblick und Ziehen beenden, sonst bleibt die Maus gefangen
                if (mouseLook) { mouseLook = false; SDL_SetWindowRelativeMouseMode(window, false); }
                mapDragging = false;
            }

            if (event.type == SDL_EVENT_KEY_DOWN && !event.key.repeat && !io.WantCaptureKeyboard) {
                const bool ctrl  = (event.key.mod & SDL_KMOD_CTRL) != 0;
                const bool shift = (event.key.mod & SDL_KMOD_SHIFT) != 0;
                if (rebindIndex >= 0) {   // Pausemenue: neue Taste fuer eine Aktion
                    if (event.key.key != SDLK_ESCAPE) { input.rebind(static_cast<Action>(rebindIndex), event.key.key); input.save(baseDir + "input.json"); }
                    rebindIndex = -1;
                    continue;
                }
                Action boundAction;
                if (!ctrl && input.fromKey(event.key.key, boundAction)) { applyAction(boundAction); continue; }   // Fahren, Pause, Modus
                switch (event.key.key) {
                    case SDLK_F1: editor.visible = !editor.visible; break;
                    case SDLK_F2: renderer.settings.wireframe = !renderer.settings.wireframe; break;
                    case SDLK_F3: if (physDraw.available()) physDraw.settings.enabled = !physDraw.settings.enabled; break;   // Physik-Collider anzeigen
                    case SDLK_G:  editor.showGrid = !editor.showGrid; break;   // Orientierungsraster bei Hoehe 0
                    case SDLK_1:  editor.gizmoOp = 0; break;   // Gizmo: verschieben
                    case SDLK_9:  editor.toggleMap2D = true; break;   // 2D-Karte ein/aus
                    case SDLK_2:  editor.gizmoOp = 1; break;   // Gizmo: drehen
                    case SDLK_3:  editor.gizmoOp = 2; break;   // Gizmo: skalieren
                    case SDLK_Z:  if (ctrl) { if (shift) editor.requestRedo = true; else editor.requestUndo = true; } break;
                    case SDLK_Y:  if (ctrl) editor.requestRedo = true; break;
                    case SDLK_DELETE: editor.requestDelete = true; mapDragging = false; break;
                    case SDLK_F5: editor.requestSave = true; break;
                    case SDLK_F9: editor.requestReload = true; mapDragging = false; break;
                    case SDLK_F8: opsEditorOpen = !opsEditorOpen; break;
                    case SDLK_F7: assistOpen = !assistOpen; break;   // Map-Assistent
                    case SDLK_F6: script::reload(); break;           // Lua-Skripte neu laden   // Betrieb: Signale, Limits, Bahnhoefe, Fahrplan
                    case SDLK_V:  if (ctrl) editor.requestPaste = true; break;
                    case SDLK_A:  if (ctrl) editor.requestSelectAll = true; break;
                    case SDLK_C:  if (ctrl) editor.requestCopy = true; break;   // C allein: Fuehrerstand (Aktion)
                    default: break;
                }
            }
            if (event.type == SDL_EVENT_WINDOW_CLOSE_REQUESTED &&
                event.window.windowID == SDL_GetWindowID(window)) editor.quitRequested = true;

            // Linksklick im 3D-Bild: Map-Objekt waehlen (Strg = zur Auswahl hinzufuegen) und gedrueckt halten = verschieben.
            // Shift+Ziehen (Rahmenauswahl), Gleis-Modus (Tab "Gleis") und Gelaende-Modus uebernimmt der Editor selbst.
            if (event.type == SDL_EVENT_MOUSE_BUTTON_DOWN && event.button.button == SDL_BUTTON_LEFT &&
                !io.WantCaptureMouse && !mouseLook && editor.visible && !editor.trackMode && !editor.terrainMode &&
                !editor.gizmoBusy() && (SDL_GetModState() & SDL_KMOD_SHIFT) == 0) {
                const bool additive = (SDL_GetModState() & SDL_KMOD_CTRL) != 0;
                const glm::dvec3 dir = mouseRay(event.button.x, event.button.y);
                const int hit = mapScene.pick(map, camera.position, dir);
                editor.selectClick(map, hit, additive);
                mapDragging = false;
                if (hit >= 0 && map.objects[hit].selected) {
                    const MapObject& o = map.objects[hit];
                    // Achsensperre: aus dem Editor (Radiobuttons) oder durch Halten von X / Y / Z beim Anklicken
                    const bool* ks = SDL_GetKeyboardState(nullptr);
                    int axis = editor.axisLock;
                    if (ks[SDL_SCANCODE_X]) axis = 1;
                    else if (ks[SDL_SCANCODE_Y]) axis = 2;
                    else if (ks[SDL_SCANCODE_Z]) axis = 3;
                    mapDragAxis = axis;
                    mapDragStart = o.position;
                    if (axis == 2) {
                        // senkrecht: Ebene durch das Objekt, die waagerecht zur Kamera zeigt
                        glm::dvec3 n(camera.position.x - o.position.x, 0.0, camera.position.z - o.position.z);
                        if (glm::length(n) > 1e-6) {
                            n = glm::normalize(n);
                            const double den = glm::dot(dir, n);
                            if (std::abs(den) > 1e-6) {
                                const double t = glm::dot(o.position - camera.position, n) / den;
                                if (t > 0.0) {
                                    mapDragging = true;
                                    mapDragNormal = n;
                                    mapDragOffset = o.position - (camera.position + dir * t);
                                }
                            }
                        }
                    } else if (std::abs(dir.y) > 1e-6) {
                        const double t = (o.position.y - camera.position.y) / dir.y;
                        if (t > 0.0) {
                            mapDragging = true;
                            mapDragY = o.position.y;
                            mapDragOffset = o.position - (camera.position + dir * t);
                        }
                    }
                }
            }
            if (event.type == SDL_EVENT_MOUSE_BUTTON_UP && event.button.button == SDL_BUTTON_LEFT) mapDragging = false;
            if (event.type == SDL_EVENT_MOUSE_MOTION && mapDragging) {
                const int sel = editor.mapSelected;
                if (editor.gizmoUsing()) {
                    mapDragging = false;   // das Gizmo zieht gerade (nur auf seiner Achse): nicht zusaetzlich frei ziehen
                } else if (sel >= 0 && sel < static_cast<int>(map.objects.size())) {
                    const glm::dvec3 dir = mouseRay(event.motion.x, event.motion.y);
                    glm::dvec3 p(0.0);
                    bool ok = false;
                    if (mapDragAxis == 2) {   // senkrecht ziehen
                        const double den = glm::dot(dir, mapDragNormal);
                        if (std::abs(den) > 1e-6) {
                            const double t = glm::dot(mapDragStart - camera.position, mapDragNormal) / den;
                            if (t > 0.0) { p = camera.position + dir * t + mapDragOffset; ok = true; }
                        }
                    } else if (std::abs(dir.y) > 1e-6) {   // waagerecht auf der Hoehe des Objekts
                        const double t = (mapDragY - camera.position.y) / dir.y;
                        if (t > 0.0) { p = camera.position + dir * t + mapDragOffset; ok = true; }
                    }
                    if (ok) {
                        p = editor.snapPoint(p);   // Raster (nur wenn an)
                        switch (mapDragAxis) {     // gesperrte Achsen bleiben auf dem Startwert
                            case 1:  p.y = mapDragStart.y; p.z = mapDragStart.z; break;
                            case 2:  p.x = mapDragStart.x; p.z = mapDragStart.z; break;
                            case 3:  p.x = mapDragStart.x; p.y = mapDragStart.y; break;
                            default: p.y = mapDragY; break;
                        }
                        const glm::dvec3 delta = p - map.objects[sel].position;
                        for (MapObject& o : map.objects)   // ausgewaehlte Objekte zusammen verschieben
                            if (o.selected) o.position += delta;
                        mapRebuildPending = true;          // Neuaufbau einmal nach der Ereignisschleife (Maeuse mit 1000 Hz erzeugen viele Ereignisse pro Frame)
                    }
                } else {
                    mapDragging = false;
                }
            }

            if (event.type == SDL_EVENT_MOUSE_BUTTON_DOWN && event.button.button == SDL_BUTTON_RIGHT &&
                !io.WantCaptureMouse) {
                mouseLook = true;
                SDL_SetWindowRelativeMouseMode(window, true);
            }
            if (event.type == SDL_EVENT_MOUSE_BUTTON_UP && event.button.button == SDL_BUTTON_RIGHT) {
                mouseLook = false;
                SDL_SetWindowRelativeMouseMode(window, false);
            }
            if (event.type == SDL_EVENT_MOUSE_MOTION && mouseLook) {
                if (cabCamera) {   // Umschauen relativ zur Fahrtrichtung (Kopfdrehung bis ca. 125 Grad)
                    cabYawOffset = glm::clamp(cabYawOffset + event.motion.xrel * config.mouseSensitivity, -2.2f, 2.2f);
                    cabPitchOffset = glm::clamp(cabPitchOffset - event.motion.yrel * config.mouseSensitivity, -1.2f, 1.2f);
                } else {
                    camera.yaw += event.motion.xrel * config.mouseSensitivity;
                    camera.pitch -= event.motion.yrel * config.mouseSensitivity;
                    camera.pitch = glm::clamp(camera.pitch, -1.55f, 1.55f);
                }
            }
        }

        if (mapRebuildPending) { mapRebuildPending = false; rebuildMap(); }

        // Eingaben verarbeiten
        // Fahrstufe, Bremsstufe und Wendeschalter bleiben stehen; nur die Vollbremsung (Leertaste) gilt solange sie gehalten wird
        bool brakeHold = false;
        if (!io.WantCaptureKeyboard) {
            const bool* keys = SDL_GetKeyboardState(nullptr);

            // Kamera (im Fuehrerstand folgt sie dem Zug)
            if (!cabCamera) {
                double v = static_cast<double>(camera.speed * dt * (keys[SDL_SCANCODE_LSHIFT] ? 4.0f : 1.0f));
                if (keys[SDL_SCANCODE_W]) camera.position += glm::dvec3(camera.forward()) * v;
                if (keys[SDL_SCANCODE_S]) camera.position -= glm::dvec3(camera.forward()) * v;
                if (keys[SDL_SCANCODE_D]) camera.position += glm::dvec3(camera.right()) * v;
                if (keys[SDL_SCANCODE_A]) camera.position -= glm::dvec3(camera.right()) * v;
                if (keys[SDL_SCANCODE_E]) camera.position += glm::dvec3(0, 1, 0) * v;
                if (keys[SDL_SCANCODE_Q]) camera.position -= glm::dvec3(0, 1, 0) * v;
            }

        }
        { std::vector<Action> pa; input.pollPad(pa); for (Action a : pa) applyAction(a); }   // Stick: Fahrstufe
        if (!io.WantCaptureKeyboard) brakeHold = input.emergencyHeld();   // Vollbremsung: Taste oder linker Trigger
        brake = brakeHold ? 1.0f : brakeLevel;
        // Bei angelegter Bremse faellt die Zugkraft weg (Zugkraftabschaltung)
        throttle = brake > 0.05f ? 0.0f : static_cast<float>(reverser) * static_cast<float>(notch) / 8.0f;

        // Zug: eigene Schienenphysik
        if (opsRt.emergency()) { throttle = 0.0f; brake = 1.0f; }   // Zwangsbremse: Fahrer hat keinen Einfluss bis zum Stillstand
        train.setInput(throttle, brake);
        train.update(rail, paused ? 0.0f : dt);
        if (wantCab && train.valid()) { if (!cabCamera) toggleCab(); wantCab = false; }
        if (mode == Mode::Play) opsRt.update(rail, train, paused ? 0.0 : static_cast<double>(dt), opsData);

        {   // Zugklang aus dem Fahrzustand
            TrainAudio::State as;
            as.speed    = static_cast<float>(train.speed());
            as.throttle = std::clamp(static_cast<float>(std::abs(train.tractiveForce()) / std::max(static_cast<double>(rail.train.maxTractiveForce), 1.0)), 0.0f, 1.0f);
            as.brake    = brake;
            as.curve    = std::clamp(static_cast<float>(train.curveResistance() / std::max(train.mass() * 9.81 * 0.004, 1.0)), 0.0f, 1.0f);
            audio.setVolume(masterVolume);
            audio.setState(as, paused || !train.valid() || mode == Mode::Menu);
        }

        if (cabCamera) {
            glm::dvec3 p, f;
            if (train.frontPose(p, f)) {
                camera.position = p;
                const double fl = glm::length(f);
                if (fl > 1e-6) {   // Zugrichtung leicht glaetten (Gleisstoesse, Weichen), Differenz immer ueber den kuerzesten Weg
                    f /= fl;
                    const double target = std::atan2(f.z, f.x);
                    constexpr double kPi = 3.14159265358979323846;
                    double dh = target - cabHeading;
                    while (dh > kPi) dh -= 2.0 * kPi;
                    while (dh < -kPi) dh += 2.0 * kPi;
                    const double k = 1.0 - std::exp(-15.0 * static_cast<double>(dt));
                    cabHeading += dh * k;
                    cabSlope += (std::asin(glm::clamp(f.y, -1.0, 1.0)) - cabSlope) * k;
                }
                camera.yaw = static_cast<float>(cabHeading) + cabYawOffset;
                camera.pitch = glm::clamp(static_cast<float>(cabSlope) + cabPitchOffset, -1.55f, 1.55f);
            } else {
                cabCamera = false;
            }
        }

        // Physik-Welt nachfuehren (nur wenn die Anzeige an ist; sonst werden alle Collider entfernt)
        physics.showTracks = physDraw.settings.enabled && editor.physTracks;
        physics.showCars   = physDraw.settings.enabled && editor.physCars;
        if (physics.ready()) physics.update(rail, train, camera.position, dt);

        // Chunk-Streaming: Chunks um die Kamera laden/entladen. Arbeitet nur bei Chunk-Wechsel (sonst sofort zurueck);
        // nur wenn sich Objekte geaendert haben, werden die Instanzen neu gebaut.
        if (map.stream(camera.position, editor.mapSelected)) rebuildMap();
        terrain.stream(camera.position, map.loadRadius, map.unloadRadius);

        ImGui_ImplOpenGL3_NewFrame();
        ImGui_ImplSDL3_NewFrame();
        ImGui::NewFrame();
        drawHud();
        drawPauseMenu();

        // --- Betrieb: Hauptmenue, Markierungen, Anzeige, Ergebnis, Editor-Fenster ---
        syncOps();
        relinkTimer += dt;
        if (relinkTimer > 0.5f) { relinkTimer = 0.0f; if (ops::relinkAll(rail, opsData) > 0) opsDirty = true; }   // Gleis geloescht/umsortiert -> Objekte folgen ihrer Stelle
        if (mode == Mode::Menu) {
            std::string chosen;
            const int act = opsui::drawMainMenu(io.DisplaySize, menuMaps, menuSel, chosen);
            if (act == 3) running = false;
            else if (act == 1 || act == 2) {
                const bool other = !chosen.empty() && chosen != fs::path(mapPath).filename().string();
                if (other) editor.requestOpenMap(chosen);
                if (act == 2) { mode = Mode::Editor; editor.visible = true; }
                else { pendingMapName = chosen.empty() ? fs::path(mapPath).filename().string() : chosen; pendingPlay = true; }
            }
        }
        if (pendingPlay && fs::path(mapPath).filename().string() == pendingMapName) {   // Map ist geladen: Fahrt starten
            pendingPlay = false;
            syncOps();
            mode = Mode::Play; paused = false; editor.visible = false;
            startRun(); wantCab = true;
        }
        if (mode != Mode::Menu) {
            opsui::View ov;
            ov.cam = camera.position; ov.f = camera.forward(); ov.r = camera.right();
            ov.tanHalf = std::tan(glm::radians(fovDeg) * 0.5f); ov.ds = io.DisplaySize;
            opsui::drawMarkers(ov, opsData, rail, opsRt.clock(), 800.0, true);   // Formen kommen aus den 3D-Modellen, hier nur die Beschriftung
            if (mode == Mode::Play) {
                opsui::drawHud(opsRt, opsData, io.DisplaySize);
                const int res = opsui::drawResult(opsRt, io.DisplaySize);
                if (res == 1) startRun();
                else if (res == 2) { mode = Mode::Menu; opsRt.stop(); editor.visible = false; menuMaps = opsui::listMaps(mapsRoot); }
            } else if (mode == Mode::Editor) {
                opsui::drawEditor(opsEditorOpen, opsData, rail, train, opsDirty, opsSaveReq, opsTestReq);
                assist::Context ac{ assistOpen, assistState, terrain, rail, train, opsData, opsDirty, scatter, mapPath, baseDir, camera.position };
                assist::draw(ac);
            }
        }
        if (opsSaveReq) { opsSaveReq = false; if (ops::save(mapPath, opsData)) opsDirty = false; }
        if (opsTestReq) { opsTestReq = false; if (opsDirty && ops::save(mapPath, opsData)) opsDirty = false; applyAction(Action::ToggleMode); }

        // Zeitraffer fuer die Tageszeit
        hour = std::fmod(hour + timeScale / 60.0f * dt, 24.0f);
        if (hour < 0.0f) hour += 24.0f;   // fmod liefert bei negativem Zeitraffer negative Werte

        editor.mapDragActive = mapDragging;
        {
            EditorContext ctx{ renderer, dt,
                               hour, timeScale, headlight, drawScene,
                               camera.position, camera.speed, fovDeg, camera.yaw, camera.pitch,
                               train, throttle, brake, cabCamera,
                               map, mapScene, mapPath, baseDir, mapReadOnly,
                               rail, railScene, terrain,
                               camera.viewRotation(), mouseRay,
                               physics, physDraw };
            editor.draw(ctx);
        }
        if (editor.quitConfirmed) running = false;

        ImGui::Render();

        // Gleis-Instanzen und Wagenmodelle vorbereiten (laedt ggf. Modelle) - vor beginFrame
        railScene.update(renderer, rail, camera.position, baseDir, std::min(map.loadRadius, 1000.0f));
        train.ensureModels(renderer, rail, baseDir);
        texStreamer.pump(2.0);                    // fertig dekodierte Bilder hochladen (max. ca. 2 ms pro Frame)
        texStreamer.trim(384ull << 20);           // Textur-Speicher begrenzen: lange nicht benutzte Kacheln freigeben
        terrain.updateMeshes(renderer);
        scatter.update(renderer, terrain, rail, baseDir, camera.position, dt);   // Bewuchs um die Kamera (nach Regeln)
        renderer.setTerrainRevision(terrain.revision());   // Gelaende geaendert -> Horizont fuer das Occlusion Culling neu bauen

        renderer.setTimeOfDay(hour);

        // --- Szene nur neu zeichnen, wenn sich etwas geaendert hat (sonst wird das letzte Bild wiederverwendet) ---
        bool reuseScene = false;
        if (renderer.settings.renderOnChange) {
            SceneSig sig;
            sig.railRev = rail.revision;
            sig.terrainRev = terrain.revision();
            sig.meshes = renderer.meshCount();       // neue Modelle/Texturen geladen -> neu zeichnen
            sig.textures = renderer.textureCount();
            sig.hasPose = train.frontPose(sig.trainPos, sig.trainFwd);
            sig.headlight = headlight;
            sig.drawScene = drawScene;
            sig.grid = editor.showGrid;
            sig.physDraw = physDraw.settings.enabled;
            sig.gridCell = static_cast<float>(editor.gridCell);
            sig.scatterGen = scatter.generation();
            for (const ops::Signal& sg : opsData.signals) sig.opsSig = sig.opsSig * 31u + (ops::signalIsHalt(sg, opsRt.clock()) ? 2u : 1u);
            // Maus gedrueckt / Mausrad / Regler wird gezogen: moeglicherweise aendert der Editor gerade etwas
            const bool interacting = io.MouseDown[0] || io.MouseDown[1] || io.MouseDown[2] ||
                                     io.MouseWheel != 0.0f || io.MouseWheelH != 0.0f || ImGui::IsAnyItemActive();
            if (sig.railRev != lastSig.railRev) railSettleFrames = 6;   // RailScene baut Gleis-Aenderungen verzoegert
            const bool changed = !(sig == lastSig) || interacting || lastInteraction || railSettleFrames > 0;
            if (railSettleFrames > 0) --railSettleFrames;
            lastSig = sig;
            lastInteraction = interacting;
            reuseScene = !changed && renderer.canReuseScene(camera.position, camera.viewRotation(), glm::radians(fovDeg), nearPlane);
        }

        if (reuseScene) {
            renderer.presentCachedScene();   // nichts hat sich geaendert: gespeichertes Szenenbild aufs Fenster kopieren
        } else {
            renderer.beginFrame(camera.position, camera.viewRotation(), glm::radians(fovDeg), nearPlane);

            if (headlight) {
                SpotLight s;
                s.position = camera.position;
                s.direction = camera.forward();
                s.range = 150.0f;
                renderer.setSpotLights({ s });
            }

            if (drawScene) {
                terrain.draw(renderer);
                railScene.draw(renderer);
                train.draw(renderer);
                mapScene.draw(renderer);   // Map-Objekte (Instancing: jedes Modell einmal geladen)
                scatter.draw(renderer);    // Bewuchs (Regeln)
                signalModels.draw(renderer, opsData, rail, opsRt.clock(), camera.position);
            }

            // Raster zuletzt: halbtransparent, mit Tiefentest gegen alles Undurchsichtige
            if (editor.showGrid) renderer.drawGrid(editor.gridCell);

            // Physik-Collider als Linien (kamera-relativ zum Physik-Ursprung)
            if (physDraw.settings.enabled && physDraw.available() && physics.ready()) {
                physDraw.collect(physics.system(), camera.position - physics.origin());
                physDraw.render(renderer.viewProjection());
            }

            renderer.endScene();
        }

        ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());
        renderer.endFrame();
    }

    // Engine-Einstellungen sichern (Grafik, Fenstergroesse, Kamera)
    config.physCustomColor = physDraw.settings.customColor;
    std::copy(physDraw.settings.color, physDraw.settings.color + 3, config.physColor);
    config.capture(renderer.settings, renderer.qualityPreset(), window, camera.speed, fovDeg);
    config.save();

    // Map, Gleise und Gelaende beim Beenden sichern - nicht, wenn die vorhandene Datei beim Start unlesbar war
    // oder im Beenden-Dialog "Verwerfen" gewaehlt wurde
    if (opsDirty) ops::save(mapPath, opsData);
    if (!mapReadOnly && !editor.discardOnQuit) {
        map.timeOfDay = hour;
        map.fogStart = renderer.env.fogStart;
        map.fogEnd = renderer.env.fogEnd;
        bool ok = map.save(mapPath);
        ok = rail.save(mapPath) && ok;
        ok = terrain.save(mapPath + "/terrain") && ok;
        if (ok) std::cout << "Map gespeichert: " << mapPath << std::endl;
        else std::cerr << "Map: Speichern beim Beenden fehlgeschlagen: " << mapPath << std::endl;
    }

    ImGui_ImplOpenGL3_Shutdown();
    ImGui_ImplSDL3_Shutdown();
    ImGui::DestroyContext();

    physDraw.shutdown();   // vor dem Renderer (braucht den GL-Kontext)
    physics.shutdown();
    renderer.shutdown();

    audio.shutdown();
    input.shutdown();
    opsRt.stop();
    script::Engine::get().shutdown();

    SDL_DestroyWindow(window);
    SDL_Quit();

    return 0;
}