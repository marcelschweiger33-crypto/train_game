#pragma once

#include <SDL3/SDL.h>
#include <glm/glm.hpp>
#include <glm/gtc/matrix_inverse.hpp>
#include <vector>
#include <unordered_map>
#include <string>
#include <functional>
#include <utility>
#include <cstdint>

#include "model_physics.h"
#include "model_lod.h"

struct Vertex {
    glm::vec3 position;
    glm::vec3 normal;
    glm::vec2 uv;
};

struct MeshBuffer {
    uint32_t vao = 0;        // normales Zeichnen
    uint32_t vaoInst = 0;    // Instancing (zusaetzlicher Instanz-Puffer mit Matrix pro Instanz)
    uint32_t vbo = 0;
    uint32_t ebo = 0;
    uint32_t indexCount = 0;
    bool     index16 = false;   // true = 16-Bit-Indizes (halber Speicher bei kleinen Meshes)
};

// Ein Zeichen-Eintrag = eine glTF-Primitive (oder ein zusammengefasster Batch) samt Material
struct ModelNode {
    uint32_t  meshId       = 0;
    uint32_t  texture      = 0;                 // GL-Textur-ID (0 = weiss)
    glm::vec4 baseColor    = glm::vec4(1.0f);   // Materialfarbe (multipliziert mit Textur)
    glm::vec3 emissive     = glm::vec3(0.0f);   // Leuchten (in der Farbe der Basistextur), v.a. nachts sichtbar
    float     alphaCutoff  = 0.0f;              // >0 = Alpha-Test (Laub, Zaeune)
    bool      blend        = false;             // Transparenz (Glas)
    uint8_t   lod          = 0;                 // ALTES Teile-LOD (Gleise): 0 = immer sichtbar (Schienen), 1 = nur nah (Schwellen, Name enthaelt "schwelle"/"sleeper").
                                                // Unabhaengig vom Modell-LOD unten. Bei Nodes mit lodGroup != 0 immer 0.
    bool      doubleSided  = false;
    glm::mat3 uvTransform  = glm::mat3(1.0f);   // KHR_texture_transform (Tiling/Offset/Rotation)

    std::string name;
    std::string path;                           // Vollstaendiger Node-Pfad im GLB-Baum (fuer Physik-Zuordnung)
    glm::vec3 localMin     = glm::vec3(0.0f);   // Bounds im lokalen Node-Raum
    glm::vec3 localMax     = glm::vec3(0.0f);   // (min == max -> keine Bounds, wird nie gecullt)
    glm::mat4 transform    = glm::mat4(1.0f);   // Transform des Nodes im Modellraum
    glm::mat3 normalMatrix = glm::mat3(1.0f);   // inverseTranspose(mat3(transform)), vorberechnet

    // Modell-LOD (Namensmuster [Name]_LOD_0 / [Name]_LOD_1 im GLB, siehe model_lod.h). Gilt automatisch fuer jedes geladene Modell.
    // Pro Gruppe wird immer genau EINE Stufe gezeichnet: LOD_0 (voll) nah, LOD_1 (vereinfacht) jenseits von RenderSettings::lodDistance.
    uint32_t  lodGroup  = 0;                    // 0 = keine LOD-Gruppe (Node wird immer gezeichnet), sonst Gruppen-Nr. im Modell (1..n)
    uint8_t   lodLevel  = 0;                    // 0 = LOD_0 (nah), 1 = LOD_1 (fern); nur mit lodGroup != 0
    glm::vec3 lodCenter = glm::vec3(0.0f);      // gemeinsame Kugel beider Stufen im Modellraum: die Umschaltung haengt NUR hiervon ab
    float     lodRadius = 0.0f;
    // Nur fuer LOD_1: "zur Kamera drehen" (Editor, pro Modelldatei). Id 0 = nie; sonst Index in Renderer::m_billboardOn.
    uint32_t  lodBillboardId = 0;
    float     lodBaseY = 0.0f;                     // Unterkante der LOD-Gruppe (Kipp-Drehpunkt beim vollen Billboard)
    glm::vec2 lodFacing = glm::vec2(0.0f, 1.0f);   // Richtung (XZ, Modellraum), in die die LOD_1-Flaeche schaut

    // Transform aendern IMMER ueber diese Funktion, damit die Normalmatrix stimmt.
    void setTransform(const glm::mat4& m) {
        transform = m;
        normalMatrix = glm::inverseTranspose(glm::mat3(m));
    }
};

// CPU-Geometrie einer glTF-Primitive im Modellraum (Node-Transform schon eingerechnet), z.B. zum Verformen entlang eines Gleises
struct GlbGeometry {
    std::vector<Vertex>   vertices;
    std::vector<uint32_t> indices;
    ModelNode             material;   // Materialfelder (Farbe, Textur ...); meshId bleibt 0
};

// Achsenausgerichtete Bounding-Box im Modellraum des zuletzt geladenen Modells
struct ModelBounds {
    glm::vec3 min = glm::vec3(1e30f);
    glm::vec3 max = glm::vec3(-1e30f);
    bool valid = false;

    glm::vec3 center() const { return (min + max) * 0.5f; }
    float radius() const { return valid ? glm::length(max - min) * 0.5f : 1.0f; }
};

// Licht, Himmel & Nebel (Farben linear). setTimeOfDay() fuellt alles passend zur Uhrzeit.
struct Environment {
    glm::vec3 sunDir     = glm::vec3(0.4f, 0.8f, 0.3f);    // Richtung ZUR Sonne
    glm::vec3 sunColor   = glm::vec3(0.65f, 0.62f, 0.55f);
    glm::vec3 ambient    = glm::vec3(0.35f, 0.38f, 0.45f);
    glm::vec3 fogColor   = glm::vec3(0.32f, 0.52f, 0.79f); // = Horizontfarbe des Himmels
    glm::vec3 skyZenith  = glm::vec3(0.12f, 0.30f, 0.66f); // Himmelsfarbe oben
    float nightFactor    = 0.0f;                           // 0 = Tag, 1 = Nacht (steuert Emissive-Leuchten)
    float fogStart = 300.0f;
    float fogEnd   = 1800.0f;
};

// Scheinwerfer (z.B. Lok-Frontlicht). Maximal kMaxSpotLights gleichzeitig.
struct SpotLight {
    glm::dvec3 position   = glm::dvec3(0.0);        // Weltposition (double)
    glm::vec3  direction  = glm::vec3(0, 0, -1);
    glm::vec3  color      = glm::vec3(1.0f, 0.95f, 0.8f);   // inkl. Helligkeit
    float range           = 150.0f;                 // Reichweite in Metern
    float innerAngleDeg   = 10.0f;                  // volle Helligkeit bis hier
    float outerAngleDeg   = 22.0f;                  // danach dunkel
};

// Statistik des letzten Frames (wird in beginFrame() zurueckgesetzt)
struct RenderStats {
    uint32_t drawCalls   = 0;
    uint32_t culledNodes = 0;      // bei Instancing: gecullte Instanzen
    uint64_t triangles   = 0;
    // Wodurch Objekte/Instanzen in diesem Frame ausgeblendet wurden (Summe = culledNodes)
    uint32_t culledFrustum  = 0;   // ausserhalb der Kamera
    uint32_t culledDistance = 0;   // weiter weg als drawDistance
    uint32_t culledSize     = 0;   // kleiner als minObjectPixels
    uint32_t culledLod      = 0;   // nicht gewaehlte LOD-Stufe (Modell-LOD) bzw. Schwellen jenseits lodDistance
    uint32_t culledOcclusion = 0;  // vom Gelaende verdeckt (Occlusion Culling)
    uint32_t culledThinned  = 0;   // Laub: in der Ferne ausgeduennt (foliageThinStart)
};

// Gelaende-Horizont fuer das Occlusion Culling: Fuer jede Himmelsrichtung (Eimer) und jede Entfernungsstufe der groesste Hoehenwinkel
// (tan) des Gelaendes bis dorthin. Ein Objekt, dessen hoechster Punkt unter diesem Winkel liegt, wird vom Gelaende verdeckt.
// Die Werte sind bewusst verkleinert (Kamera-Drift, Gelaendegitter, Nachbar-Eimer) - es wird lieber zu wenig als zu viel weggelassen.
struct HorizonMap {
    static constexpr int kBuckets = 180;   // 2 Grad je Eimer
    int   steps = 0;                       // Anzahl Entfernungsstufen
    float stepM = 20.0f;                   // Abstand der Stufen in Metern
    bool  valid = false;
    std::vector<float> maxTan;             // [Eimer * steps + Stufe]
};

// Gemessene Zeiten (geglaettet, in Millisekunden). GPU-Zeiten kommen aus Timer-Queries (um ein paar Frames verzoegert).
struct FrameTimings {
    float cpuFrameMs     = 0.0f;   // Zeit zwischen zwei Frames (gesamte Schleife inkl. UI und Warten)
    float cpuSubmitMs    = 0.0f;   // CPU-Zeit fuer das Absetzen der Szene (beginFrame bis endScene)
    float gpuSkyMs       = 0.0f;
    float gpuSceneMs     = 0.0f;   // Geometrie
    float gpuPresentMs   = 0.0f;   // Hochskalieren aufs Fenster
    float gpuTotalMs() const { return gpuSkyMs + gpuSceneMs + gpuPresentMs; }
};

enum class QualityPreset { Low, Medium, High };

// Alles hier darf jederzeit zur Laufzeit geaendert werden (wirkt ab dem naechsten Frame).
// Ausnahme: maxTextureSize gilt nur fuer danach geladene Texturen.
struct RenderSettings {
    float renderScale     = 0.75f;   // Aufloesung der 3D-Szene relativ zum Fenster (0.25 .. 2.0). Groesster Hebel auf schwachen GPUs.
    float anisotropy      = 1.0f;    // 1 = aus, 4/8/16 = schaerfer bei flachem Blickwinkel (kostet Bandbreite)
    int   msaaSamples     = 0;       // Kantenglaettung (MSAA) auf dem Szenen-Ziel: 0 = aus, 2 / 4 / 8 (wird auf GL_MAX_SAMPLES und eine Zweierpotenz begrenzt).
                                     // Kostet GPU-Zeit und Speicher; wirkt ab dem naechsten Frame (das Szenen-Ziel wird neu angelegt). Laub (Alpha-Test) wird nicht geglaettet.
    int   maxTextureSize  = 1024;    // Texturen werden beim Laden darauf verkleinert (0 = Originalgroesse)
    float drawDistance    = 0.0f;    // >0: Objekte weiter weg werden nicht gezeichnet (0 = aus)
    bool  cullBeyondFog   = true;    // Bei drawDistance = 0: alles jenseits des Nebel-Endes weglassen (dort ist ohnehin nur Nebelfarbe zu sehen)
    bool  occlusionCulling = true;   // Gelaende verdeckt weit entfernte Objekte (Bergruecken). Braucht setTerrainHeightFunction()
    bool  backfaceCulling  = true;   // Rueckseiten nicht zeichnen (aus = alles doppelseitig, nur zum Debuggen)

    // Laub (Baeume/Straeucher aus Bildkarten mit Alpha-Test). Wirkt auf alle doppelseitigen Alpha-Test-Materialien.
    float alphaMipBoost        = 0.25f;  // gleicht aus, dass Blaetter mit Entfernung (Mip-Stufen) "duenn" werden und verschwinden (0 = aus)
    float foliageTranslucency  = 0.35f;  // Licht, das durch die Blaetter scheint (0 = aus, 1 = voll)
    float foliageNormalSmooth  = 0.35f;  // Normalen Richtung "oben" glaetten: weichere Beleuchtung statt harter Karten (0 = aus)
    bool  foliageBlendToCutout = true;   // Blatt-Materialien mit Transparenz-Mischen (Blend) als Cutout laden (richtige Tiefe, kein Sortierfehler)
                                         // Gilt nur fuer danach geladene Modelle

    // Laub-Leistung (Wald): gilt fuer Instanzen von Modellen mit Alpha-Test-Material (Baeume, Straeucher), nicht fuer Gleise/Gebaeude.
    //  - Ausduennen: weit entfernte Baeume werden stabil (pro Baum fest, ohne Flackern) zufaellig weggelassen, die Dichte sinkt von 100 % bei
    //    foliageThinStart auf foliageThinKeep bei foliageThinEnd. Spart Dreiecke und vor allem ueberlappende Blattflaechen im fernen Wald.
    //  - Sortieren: nahe Instanzen werden grob von vorn nach hinten gezeichnet, damit Early-Z dahinterliegende Blaetter verwirft, bevor der
    //    teure Laub-Shader laeuft (Ueberzeichnung ist im dichten Wald der groesste GPU-Fresser).
    float foliageThinStart = 0.0f;       // ab dieser Entfernung (m) ausduennen; 0 = aus
    float foliageThinEnd   = 600.0f;     // ab hier bleibt nur noch foliageThinKeep (m)
    float foliageThinKeep  = 0.4f;       // Anteil der Instanzen bei foliageThinEnd und darueber (0.05 .. 1)
    bool  sortFoliage      = true;       // nahe Laub-Instanzen von vorn nach hinten sortieren
    float minObjectPixels = 3.0f;    // Objekte, die kleiner als so viele Pixel erscheinen, werden uebersprungen (0 = aus)
    bool  lodPreviewFar   = false;   // Vorschau: ueberall LOD_1 zeichnen (nur Modell-LOD; Schwellen/altes lod bleiben), zum Pruefen im Editor
    float lodDistance     = 250.0f;  // Modell-LOD: bis zu dieser Distanz (m) wird [Name]_LOD_0 gezeichnet, danach [Name]_LOD_1 (nie beide). Schwellen (altes lod = 1) verschwinden jenseits.
                                     // 0 = aus: immer LOD_0, alles zeichnen
    bool  frustumCulling  = true;    // Objekte ausserhalb der Kamera ueberspringen
    bool  vsync           = true;
    bool  drawSky         = true;    // Himmel zeichnen (aus = einfarbiger Horizont)
    bool  profiling       = true;    // GPU-Timer-Queries (kostet fast nichts)
    bool  wireframe       = false;   // Drahtgitter-Ansicht der Szene (Debug)
    int   maxFps          = 144;     // Bildraten-Limit, nur wenn VSync aus ist (0 = unbegrenzt)

    // Szene nur bei Aenderungen neu zeichnen: Aendert sich nichts (Kamera, Umgebung, Einstellungen, Inhalt), wird das letzte
    // Szenenbild wiederverwendet (spart fast die ganze GPU-/CPU-Last). refresh = Sicherheits-Auffrischung in Sekunden (0 = nie).
    bool  renderOnChange        = true;
    float renderOnChangeRefresh = 1.0f;

    // Dynamische Aufloesung: regelt die Szenen-Aufloesung automatisch nach der GPU-Zeit (braucht profiling = true).
    // Wirkt als Faktor auf renderScale (nie ueber renderScale hinaus, nie unter dynamicMinScale * renderScale).
    bool  dynamicResolution = false;
    float dynamicTargetMs   = 16.0f; // Ziel fuer die GPU-Zeit pro Frame (16.0 = 60 FPS, 8.3 = 120 FPS)
    float dynamicMinScale   = 0.5f;  // kleinster Faktor (0.25 .. 1)
};

class Renderer {
public:
    static constexpr int kMaxSpotLights = 4;

private:
    SDL_Window* m_window = nullptr;
    SDL_GLContext m_glContext = nullptr;

    // 8 Shader-Varianten: Bit0 = Alpha-Test (discard), Bit1 = Instancing, Bit2 = Scheinwerfer
    uint32_t m_prog[8] = {};
    uint32_t m_progSky = 0;
    uint32_t m_progGrid = 0;      // Orientierungsraster (Ebene bei Hoehe 0)
    uint32_t m_emptyVao = 0;      // fuer das Vollbild-Dreieck (Himmel)
    uint32_t m_instBuf = 0;       // Instanz-Matrizen (dauerhaft gemappter Ring, siehe unten)
    uint32_t m_activeProg = 0;

    std::vector<MeshBuffer> m_meshes;
    std::vector<uint32_t> m_textures;
    uint32_t m_whiteTexture = 0;
    uint32_t m_missingTexture = 0;   // Schachbrett = Textur konnte nicht geladen werden
    float m_hwMaxAniso = 1.0f;
    float m_appliedAniso = -1.0f;
    int   m_appliedVSync = -1;
    uint64_t m_lastFrameNs = 0;
    bool  m_hasS3tc = false;
    bool  m_hasS3tcSrgb = false;
    ModelBounds m_lastBounds;

    // LOD_1 zur Kamera drehen: Schalter pro Modelldatei (Schluessel = Pfad relativ zum exe-Ordner, kleingeschrieben).
    // Die geladenen Nodes tragen nur die Id -> ein Umschalten wirkt sofort, ohne Neuladen.
    std::string                                  m_modelBaseDir;
    std::string                                  m_lodConfigDir;   // Map-Ordner (lod_billboards.txt); leer = exe-Ordner
    bool readLodFile(const std::string& path);
    std::unordered_map<std::string, uint32_t>    m_billboardIds;
    std::vector<char>                            m_billboardOn = std::vector<char>(1, 0);   // Index 0 = reserviert ("kein Billboard")
    std::unordered_map<std::string, int>         m_lodPairsByKey;                           // geladene Modelle -> Anzahl LOD-Paare
    std::string modelKey(const std::string& path) const;
    uint32_t    billboardIdFor(const std::string& path);
    LodBillboardMode billboardMode(const ModelNode& n) const {
        if (n.lodBillboardId == 0 || n.lodBillboardId >= m_billboardOn.size()) return LodBillboardMode::Off;
        return static_cast<LodBillboardMode>(m_billboardOn[n.lodBillboardId]);
    }
    bool        billboardOn(const ModelNode& n) const { return billboardMode(n) != LodBillboardMode::Off; }
    uint32_t    m_billboardRev = 0;   // zaehlt jede Aenderung der Schalter hoch (Szenen-Cache wird ungueltig)

    // Szenen-Ziel (immer offscreen: Farbe RGBA8 + Tiefe 32F fuer Reverse-Z)
    // Ohne MSAA: m_fbo = Farb-Textur m_fboColor + Tiefe. Mit MSAA: m_fbo = mehrfach abgetastete Farbe (m_fboMsColor) + Tiefe;
    // am Ende der Szene wird nach m_fboResolve (Farb-Textur m_fboColor) aufgeloest - das ist auch das gespeicherte Szenenbild.
    uint32_t m_fbo = 0, m_fboColor = 0, m_fboDepth = 0;
    uint32_t m_fboMsColor = 0, m_fboResolve = 0;
    QualityPreset m_preset = QualityPreset::Low;
    int  m_fboSamples = 0;      // Abtastungen des aktuellen Ziels (1 = kein MSAA, 0 = noch kein Ziel)
    int  m_maxSamples = 0;      // GL_MAX_SAMPLES (0 = noch nicht abgefragt)
    int  wantedSamples();       // gewuenschte Abtastungen aus settings.msaaSamples, begrenzt (1 = aus)
    uint32_t sceneReadFbo() const { return m_fboSamples > 1 ? m_fboResolve : m_fbo; }   // fertiges, einfach abgetastetes Bild
    int  m_fboW = 0, m_fboH = 0;
    int  m_winW = 1, m_winH = 1;
    bool m_sceneInFbo = false;
    bool m_frameActive = false;

    // Zustands-Cache (wird in beginFrame zurueckgesetzt)
    uint32_t m_boundVao = 0;
    uint32_t m_boundTex = 0xFFFFFFFFu;
    bool     m_cullFaceOn = true;
    const ModelNode* m_prevMat = nullptr;

    // Kamera (alles Zeichnen passiert relativ zur Kameraposition)
    glm::dvec3  m_camPos = glm::dvec3(0.0);
    glm::mat4   m_viewRot = glm::mat4(1.0f);
    float       m_fovY = 1.0f;
    float       m_pxScale = 1.0f;      // Pixel pro Meter bei 1 m Abstand (fuer Kleinteile-Culling)
    glm::vec4   m_frustum[5];          // links, rechts, unten, oben, near (kamera-relativ)

    // Pro-Frame-Daten fuer ALLE Szenen-Shader (std140, Binding 0): ein Upload statt ~60 Uniform-Aufrufe pro Frame.
    struct FrameUbo {
        glm::mat4 viewProj;
        glm::vec4 lightDir, lightColor, ambient, fogColor;
        glm::vec4 params;   // x = Nebel-Ende, y = 1/(Ende-Start), z = Emissive-Skala, w = Anzahl Scheinwerfer
        glm::vec4 spotPos[kMaxSpotLights], spotDir[kMaxSpotLights], spotColor[kMaxSpotLights];
        glm::vec4 foliage;  // y = Transluzenz, z = Normalen-Glaettung, w = Mip-Ausgleich fuer Alpha-Test
    };
    FrameUbo    m_frame{};
    uint32_t    m_frameUbo = 0;
    glm::mat4   m_viewProj = glm::mat4(1.0f);   // Projektion * Kameradrehung des aktuellen Frames (kamera-relativ)
    std::string m_gpuName;

    RenderStats m_stats;
    int         m_spotCount = 0;       // Scheinwerfer in diesem Frame (0 = billigere Shader-Variante ohne Licht-Schleife)

    // Profiling
    static constexpr int kQueryRing = 4;
    uint32_t    m_queries[kQueryRing][3] = {};   // Himmel, Szene, Present
    bool        m_queryValid[kQueryRing] = {};
    int         m_queryFrame = 0;
    int         m_curSlot = 0;
    bool        m_sceneQueryOpen = false;
    uint64_t    m_perfFreq = 1;
    uint64_t    m_lastBeginTicks = 0;
    uint64_t    m_submitStartTicks = 0;
    FrameTimings m_timings;

    std::vector<std::pair<float, const ModelNode*>> m_blendScratch;
    // Instanz-Puffer: kInstRing Frame-Bereiche in EINEM dauerhaft gemappten Puffer. Jeder drawModelInstanced-Aufruf
    // schreibt hinten an und zeichnet mit baseInstance -> kein Neuanlegen des Puffers pro Aufruf, keine GPU-Wartezeit.
    // Ein Fence pro Bereich stellt sicher, dass die GPU einen Bereich fertig gelesen hat, bevor er neu beschrieben wird.
    static constexpr int      kInstRing     = 3;
    static constexpr uint32_t kInstPerFrameInit = 262144;    // Start: Matrizen pro Frame (16 MB je Bereich)
    static constexpr uint32_t kInstPerFrameMax  = 1048576;   // Obergrenze beim automatischen Vergroessern (64 MB je Bereich)
    uint8_t*  m_instMapped = nullptr;
    void*     m_instFence[kInstRing] = {};              // GLsync
    int       m_instRegion = 0;
    uint32_t  m_instHead = 0;                           // belegte Matrizen im aktuellen Bereich
    uint32_t  m_instPerFrame = kInstPerFrameInit;       // aktuelle Groesse eines Bereichs (waechst bei Bedarf)
    uint32_t  m_instWanted = 0;                         // Bedarf des laufenden Frames (Ring waechst im naechsten Frame)
    uint32_t  m_instOverflowBuf = 0;                    // Ausweichpuffer, wenn der Ring in einem Frame voll ist
    void createInstRing(uint32_t perFrame);

    // Dynamische Aufloesung
    float     m_dynScale = 1.0f;
    int       m_dynCounter = 0;

    // Szene nur bei Aenderungen neu zeichnen
    bool       m_sceneValid = false;      // Szenen-Puffer enthaelt ein fertiges Bild
    bool       m_sceneDirty = true;       // Inhalt geaendert (markSceneDirty)
    bool       m_sceneReused = false;     // letzter Frame war ein wiederverwendetes Bild
    uint64_t   m_sceneKey = 0;            // Hash aus Umgebung und Einstellungen des zuletzt gezeichneten Bildes
    glm::dvec3 m_lastCamPos = glm::dvec3(0.0);
    glm::mat4  m_lastViewRot = glm::mat4(1.0f);
    float      m_lastFov = 0.0f, m_lastNear = 0.0f;
    uint64_t   m_lastRenderTicks = 0;
    uint64_t computeSceneKey() const;

    // Occlusion Culling (Gelaende-Horizont)
    HorizonMap m_horizon;
    std::function<bool(double, double, double&)> m_heightFn;
    glm::dvec3 m_horizonCam = glm::dvec3(0.0);
    uint32_t   m_terrainRev = 0, m_horizonRev = ~0u;
    float      m_horizonRange = 0.0f;
    // Der Horizont wird NICHT mehr in einem Frame gebaut (das war der "Huegel" im Frame-Graphen bei jeder Bewegung), sondern ueber
    // kHorizonSlices Frames verteilt: pro Frame nur ein Teil der Himmelsrichtungen. Alle Teile messen von derselben Kameraposition
    // (m_hzBuildCam); fertig -> Tausch gegen die aktive Karte. Entfernt sich die Kamera weiter als kHorizonReserve von der Karte,
    // wird das Occlusion Culling bis zur naechsten fertigen Karte ausgesetzt (lieber zeichnen als faelschlich weglassen).
    static constexpr int    kHorizonSlices  = 6;     // Frames pro Neuaufbau
    static constexpr double kHorizonTrigger = 3.0;   // ab dieser Kamera-Abweichung (m) wird ein Neuaufbau gestartet
    static constexpr double kHorizonReserve = 8.0;   // so viel Abweichung steckt als Reserve in den Werten; darueber ist die Karte unbrauchbar
    bool       m_hzBuilding = false;
    int        m_hzNextBucket = 0;
    int        m_hzSteps = 0;
    float      m_hzRange = 0.0f;
    uint32_t   m_hzBuildRev = 0;
    glm::dvec3 m_hzBuildCam = glm::dvec3(0.0);
    std::vector<float> m_hzRaw;                      // Zwischenergebnis des laufenden Neuaufbaus [Eimer * steps + Stufe]
    void updateHorizon();
    const HorizonMap* activeHorizon() const { return (settings.occlusionCulling && m_horizon.valid) ? &m_horizon : nullptr; }

    // Windungsrichtung (gespiegelte Nodes drehen sie um)
    bool m_frontCW = false;
    void setFrontFace(bool clockwise);
    // Entfernung, ab der Objekte gar nicht erst gezeichnet werden: drawDistance, sonst (cullBeyondFog) das Nebel-Ende, sonst 0 = aus
    float maxDrawDistance() const {
        if (settings.drawDistance > 0.0f) return settings.drawDistance;
        return settings.cullBeyondFog ? env.fogEnd * 1.02f : 0.0f;
    }
    void presentToWindow(bool profile);

    std::vector<glm::mat4> m_instScratch;
    std::vector<glm::mat4> m_instFarScratch;   // Instanzen jenseits der LOD-Distanz (werden hinter die nahen sortiert; zeigen LOD_1)
    std::vector<glm::mat4>      m_instSortScratch;   // Zwischenspeicher fuer das Sortieren nah -> fern

    uint32_t compileShader(const char* vertexSource, const char* fragmentSource);
    bool createSceneTarget(int w, int h, int samples);
    void destroySceneTarget();
    void drawSky();
    void useProgramIdx(int idx);
    void useMaterial(const ModelNode& n);
    void drawMesh(const MeshBuffer& mesh, bool instanced, uint32_t instanceCount, uint32_t baseInstance = 0);

public:
    Environment env;
    RenderSettings settings;

    // MUSS vor SDL_CreateWindow aufgerufen werden (Tiefenpuffer, GL-Version).
    // msaaSamples: 0 = aus (empfohlen fuer schwache GPUs). MSAA wirkt nur auf das Fenster, nicht auf die Szene.
    static void configureGLAttributes(int msaaSamples = 0);

    bool init(SDL_Window* window);
    void shutdown();

    void setQualityPreset(QualityPreset preset);
    QualityPreset qualityPreset() const { return m_preset; }   // zuletzt gewaehlte Stufe (die Einzelwerte koennen danach geaendert worden sein)
    // Stellt Sonne, Himmel, Nebel und Licht passend zur Uhrzeit ein (0..24, 12 = Mittag). Vor beginFrame() aufrufen.
    void setTimeOfDay(float hours);

    // cameraPos: Weltposition (double -> kein Zittern auf langen Strecken).
    // viewRotation: reine Drehung der Kamera OHNE Verschiebung, z.B. glm::lookAt(vec3(0), forward, up).
    // Projektion (Reverse-Z, unendliche Far-Plane) und Viewport setzt der Renderer selbst.
    void beginFrame(const glm::dvec3& cameraPos, const glm::mat4& viewRotation,
                    float fovYRadians, float nearPlane = 0.1f);
    // Nach beginFrame(), vor dem Zeichnen: Scheinwerfer setzen (Rest wird ignoriert, ohne Aufruf = keine).
    void setSpotLights(const std::vector<SpotLight>& lights);
    // Skaliert die Szene aufs Fenster. Danach ImGui o.ae. in voller Aufloesung zeichnen.
    void endScene();

    // --- Szene nur bei Aenderungen neu zeichnen ---
    // Aufrufer: Hat sich der Inhalt der Szene geaendert (Map neu gebaut, Objekt bewegt, Zug faehrt ...), markSceneDirty() rufen.
    // Pro Frame vor beginFrame(): if (settings.renderOnChange && !changed && canReuseScene(...)) presentCachedScene();
    // sonst normal beginFrame() ... endScene(). canReuseScene() prueft selbst Kamera, Fenstergroesse, Umgebung, Einstellungen und Alter.
    void markSceneDirty() { m_sceneDirty = true; }

    // Occlusion Culling: Hoehenfunktion des Gelaendes (x, z -> y; false = dort kein Gelaende) und ein Zaehler, der bei jeder Gelaende-
    // Aenderung hochgezaehlt wird (z.B. Terrain::revision()). Ohne Hoehenfunktion ist das Occlusion Culling aus.
    void setTerrainHeightFunction(std::function<bool(double, double, double&)> fn) { m_heightFn = std::move(fn); m_horizon.valid = false; }
    void setTerrainRevision(uint32_t rev) { m_terrainRev = rev; }
    bool canReuseScene(const glm::dvec3& cameraPos, const glm::mat4& viewRotation, float fovYRadians, float nearPlane = 0.1f);
    // Statt beginFrame()...endScene(): das gespeicherte Szenenbild aufs Fenster kopieren (danach ImGui + endFrame() wie gewohnt).
    void presentCachedScene();
    bool sceneReused() const { return m_sceneReused; }
    // Tauscht die Puffer.
    void endFrame();

    uint32_t uploadMesh(const std::vector<Vertex>& vertices, const std::vector<uint32_t>& indices);
    // Ersetzt Vertices/Indizes eines vorhandenen Meshes (meshId bleibt gleich, z.B. fuer Gelaende-Chunks). false = ungueltige meshId.
    bool updateMesh(uint32_t meshId, const std::vector<Vertex>& vertices, const std::vector<uint32_t>& indices);
    // wrapS/wrapT: GL-Konstanten (10497 = REPEAT, 33071 = CLAMP, 33648 = MIRROR)
    uint32_t uploadTexture(const unsigned char* rgba, int width, int height, bool srgb = true,
                           int wrapS = 10497, int wrapT = 10497, bool nearest = false);
    // Komprimierte Textur (BC1/BC2/BC3/BC7) aus einer .dds-Datei samt fertiger Mip-Kette. 0 = fehlgeschlagen.
    uint32_t loadDdsTexture(const std::string& path, bool srgb = true, int wrapS = 10497, int wrapT = 10497);
    // Bilddatei als kachelnde Textur laden: .dds (BC1/BC2/BC3/BC7) oder .png/.jpg/.jpeg. Liegt neben einem Bild eine
    // gleichnamige .dds, wird sie bevorzugt. 0 = fehlgeschlagen. Fuer Boden-/Schotter-Texturen.
    uint32_t loadTextureFile(const std::string& path, bool srgb = true);
    // Gibt eine Textur frei (GL-Objekt geloescht, aus der Liste entfernt). Weiss-/Platzhaltertextur und 0 werden ignoriert.
    // Der Aufrufer darf die ID danach nicht mehr verwenden (Streaming: siehe renderer/texture_streamer.h).
    void releaseTexture(uint32_t id);
    // Bild (.png/.jpg/...) zu RGBA dekodieren, OHNE GL: darf in einem Arbeits-Thread laufen. false = nicht lesbar / stb fehlt.
    static bool decodeImageFile(const std::string& path, std::vector<unsigned char>& rgba, int& w, int& h);

    // MODELL-LOD (automatisch fuer ALLE Modelle): Meshes/Nodes, die [Name]_LOD_0 (voll) und [Name]_LOD_1 (vereinfacht) heissen,
    // bilden eine Gruppe; beim Zeichnen wird je nach Abstand (RenderSettings::lodDistance) genau eine Stufe gezeichnet, nie beide.
    // Gruppen ohne Gegenstueck werden normal (immer) gezeichnet. Details: model_lod.h. Im CPU-Modus (cpuOut) wird nur LOD_0 geliefert.
    // ALTES Teile-LOD: enthaelt der Name "schwelle" oder "sleeper" -> lod = 1 (nur nah gezeichnet), alles andere -> lod = 0.
    // Beim Zusammenfassen (mergeStatic) werden Teile verschiedener LOD-Stufen/-Gruppen nie in dasselbe Mesh gemischt.
    // mergeStatic = true: alle Primitiven mit gleichem Material werden (pro Raumzelle) zu einem Mesh
    // zusammengefasst -> sehr wenige Draw-Calls. Einzelne Nodes sind danach nicht mehr getrennt bewegbar.
    // Liegt neben einer Textur (z.B. wand.png) eine gleichnamige .dds, wird automatisch die .dds genutzt.
    //
    // physicsOut (optional): sammelt Physik-Teile anhand der Node-Namen (COL_, HULL_, BOGIE_, WHEEL_, PANTO_, NOCOL_,
    // siehe model_physics.h). COL_- und HULL_-Nodes werden dabei nicht gezeichnet. Das Erkennen laeuft VOR dem
    // Zusammenfassen (mergeStatic) und bleibt deshalb auch mit mergeStatic = true erhalten.
    //
    // cpuOut (optional): liefert die Geometrie als CPU-Daten (GlbGeometry) und laedt NICHTS auf die GPU; die Rueckgabe ist dann leer.
    // Gedacht fuer Modelle, die der Code selbst verformt (Schiene entlang des Gleispfads). Siehe auch loadGlbGeometry().
    std::vector<ModelNode> loadGlbModel(const std::string& filepath, bool mergeStatic = true,
                                        ModelPhysics* physicsOut = nullptr, std::vector<GlbGeometry>* cpuOut = nullptr);
    // Nur die CPU-Geometrie eines GLB lesen (keine GPU-Meshes). false = Datei nicht lesbar oder leer.
    bool loadGlbGeometry(const std::string& filepath, std::vector<GlbGeometry>& out);
    const ModelBounds& getLastModelBounds() const { return m_lastBounds; }

    // LOD_1 zur Kamera drehen (Billboard um die Hochachse), einstellbar pro Modelldatei (Editor, Grafik-Tab / Objekt-Inspector).
    // modelPath = Pfad wie in der Map (relativ zum exe-Ordner); ein Pfad mit exe-Ordner davor wird erkannt. Wirkt sofort auch auf
    // schon geladene Modelle. Gespeichert wird PRO MAP in <Map-Ordner>/lod_billboards.txt (ein Pfad pro Zeile, optional " | full"),
    // siehe setLodConfigDir(). Fehlt sie dort, wird beim Laden einmalig die alte Datei <exe-Ordner>/lod_billboards.txt als Vorlage gelesen.
    void setModelBaseDir(const std::string& dir) { m_modelBaseDir = dir; }
    // Ordner der aktuellen Map: dort liegt lod_billboards.txt. Danach loadLodBillboards() aufrufen (bei jedem Map-Wechsel).
    void setLodConfigDir(const std::string& dir) { m_lodConfigDir = dir; }
    // Modus: Off = bleibt wie modelliert, Yaw = um die Hochachse (Baeume), Full = auch von oben/unten zur Kamera (siehe model_lod.h)
    void             setLodBillboardMode(const std::string& modelPath, LodBillboardMode mode);
    LodBillboardMode lodBillboardMode(const std::string& modelPath) const;
    void setLodBillboard(const std::string& modelPath, bool on) { setLodBillboardMode(modelPath, on ? LodBillboardMode::Yaw : LodBillboardMode::Off); }
    bool lodBillboard(const std::string& modelPath) const { return lodBillboardMode(modelPath) != LodBillboardMode::Off; }
    size_t lodBillboardActiveCount() const;   // Anzahl Modelle mit Billboard
    int  modelLodPairs(const std::string& modelPath) const;   // Anzahl LOD_0/LOD_1-Paare des geladenen Modells, -1 = nicht geladen
    bool loadLodBillboards();         // setzt zuerst alle Modi zurueck, liest dann die Datei der Map; false = keine Datei gefunden (kein Fehler)
    bool saveLodBillboards() const;

    // model: Weltmatrix in double (die Verschiebung wird gegen die Kamera verrechnet).
    void drawModel(const std::vector<ModelNode>& nodes, const glm::dmat4& model = glm::dmat4(1.0));
    // Viele Kopien desselben Modells in wenigen Draw-Calls. bounds = Modell-Bounds (fuer das Culling pro Instanz).
    // Hinweis: gleichmaessige Skalierung pro Instanz annehmen (Beleuchtung).
    void drawModelInstanced(const std::vector<ModelNode>& nodes, const ModelBounds& bounds,
                            const std::vector<glm::dmat4>& instances);

    // Orientierungsraster auf der Ebene y = 0 (Tiefentest, halbtransparent, blendet in der Ferne aus).
    // Linien alle cellSize m, kraeftiger alle 10x und 100x; rot = X-Achse, blau = Z-Achse.
    // Zwischen beginFrame() und endScene() NACH den undurchsichtigen Objekten aufrufen.
    void drawGrid(float cellSize = 1.0f, float viewRadius = 900.0f);

    const RenderStats& stats() const { return m_stats; }
    // Tatsaechlich genutzte Szenen-Skala (renderScale mal dynamischer Faktor)
    float effectiveRenderScale() const { return settings.renderScale * m_dynScale; }
    // Kamera-relative View-Projection des aktuellen Frames (Reverse-Z). Fuer Overlays wie den Physik-Debug-Draw.
    const glm::mat4& viewProjection() const { return m_viewProj; }
    const std::string& gpuName() const { return m_gpuName; }
    size_t meshCount() const { return m_meshes.size(); }
    size_t textureCount() const { return m_textures.size(); }
    const FrameTimings& timings() const { return m_timings; }
    // Tatsaechlich aktive MSAA-Stufe (0 = aus); kann unter settings.msaaSamples liegen (Grafikkarte, Zweierpotenz)
    int activeMsaaSamples() const { return m_fboSamples > 1 ? m_fboSamples : 0; }
};