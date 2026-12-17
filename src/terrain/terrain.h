#pragma once
// ============================================================================
// Gelaende: Hoehenfeld pro Chunk (gleiches Raster wie die Map-Chunks).
//
//  - Jeder Chunk speichert (res+1)^2 Hoehen; die Randvertices liegen doppelt in den Nachbarchunks
//    und werden beim Malen immer gemeinsam geschrieben (keine Risse).
//  - Gespeichert in <mapordner>/terrain/<cx>_<cz>.bin (nur Chunks, die jemals bemalt wurden).
//  - Gezeichnet pro Chunk als ein Mesh in Chunk-Koordinaten (Position relativ zur Chunk-Ecke) + double-Matrix,
//    daher kein Zittern weit weg vom Ursprung.
//  - Chunks werden wie die Map-Objekte um die Kamera gestreamt; geaenderte werden beim Entladen gespeichert.
// ============================================================================

#include <cstdint>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include <glm/glm.hpp>

#include "map/map.h"          // ChunkKey / ChunkKeyHash
#include "renderer/renderer.h"

class TextureStreamer;   // renderer/texture_streamer.h

enum class BrushMode { Raise, Lower, Smooth, Flatten };

using HeightSnapshot = std::unordered_map<ChunkKey, std::vector<float>, ChunkKeyHash>;

// Einstellungen fuer Terrain::fitToPath (Gelaende an ein Gleis anpassen)
struct TrackFit {
    float flatHalfWidth = 3.0f;    // Planum: auf dieser Breite je Seite liegt das Gelaende auf der Planumshoehe (m)
    float slope         = 0.5f;    // Boeschung: Hoehenaenderung je Meter seitlich (0.5 = 1:2, 0.67 = 1:1.5)
    float depth         = 0.70f;   // Planum liegt so viel unter der Schienenoberkante (Schotter + Schwelle)
    float maxReach      = 40.0f;   // seitlich weiter als das wird nichts angepasst (m)
};

// Hoehenkarte zum Importieren (z. B. Geländemodell aus ESRI-ASCII-Grid). Zeile 0 = Nordrand, Spalte 0 = Westrand.
struct HeightGrid {
    int    w = 0, h = 0;               // Spalten (West->Ost), Zeilen (Nord->Sued)
    double cell = 10.0;                // Abstand der Datenpunkte in m
    std::vector<float> z;              // h * w Hoehen in m; NaN = keine Daten
    bool   geo = false;                // Lage in der Datei bekannt (ASC: xllcorner/yllcorner)
    double xll = 0.0, yll = 0.0;       // Ecke links unten der Datei (Koordinatensystem der Datei, in m)
    int    utmZone = 0;                // UTM-Zone 1..60, wenn aus der .prj neben der Datei erkannt (0 = unbekannt)
    bool   utmSouth = false;           // Suedhalbkugel (aus der .prj)
    bool valid() const { return w >= 2 && h >= 2 && z.size() == static_cast<size_t>(w) * static_cast<size_t>(h); }
};

// Wie die Hoehenkarte in die Welt gelegt wird
struct HeightImport {
    double centerX = 0.0, centerZ = 0.0;   // Weltposition der Kartenmitte
    double hScale = 1.0;                   // horizontale Skalierung (1 = echte Groesse, 0.5 = halb so gross)
    double vScale = 1.0;                   // Ueberhoehung der Hoehen (1 = echt)
    double baseHeight = 0.0;               // Hoehe des tiefsten Punktes (bei normalize) bzw. Versatz aller Hoehen
    bool   normalize = true;               // true: tiefster Punkt der Karte liegt auf baseHeight; false: absolute Hoehen + baseHeight
    bool   northIsMinusZ = true;           // Norden der Karte zeigt nach -Z (sonst nach +Z)
    double edgeBlend = 0.0;                // Randverlauf in m: Karte geht am Rand in das vorhandene Gelaende ueber (0 = harter Rand)
    bool   useRefHeight = false;           // true: Bezugshoehe refHeight statt "tiefster Punkt" (fuer Folge-Importe: gleicher Bezug in allen Abschnitten)
    double refHeight = 0.0;                // Hoehe der Datei, die auf baseHeight abgebildet wird
};

// Grobe Hoehenuebersicht ueber das ganze importierte Gelaende (fuer die 2D-Karte). Zeile 0 = kleinstes z (Norden, -Z oben).
struct TerrainOverview {
    bool   valid = false;
    int    w = 0, h = 0;               // Zellen
    double x0 = 0.0, z0 = 0.0;         // Weltposition der Ecke (kleinstes x, kleinstes z)
    double cell = 0.0;                 // Zellgroesse in m
    float  minH = 0.0f, maxH = 0.0f;
    std::vector<float> z;              // h * w Hoehen, NaN = kein Gelaende
};

class Terrain {
public:
    // Chunk-Groesse in Metern (muss zur MapData::chunkSize passen) und Aufloesung (Zellen pro Chunk-Kante)
    void configure(float chunkSize, int cellsPerChunk = 64);
    float cellSize() const { return m_chunkSize / static_cast<float>(m_res); }
    float chunkSize() const { return m_chunkSize; }

    // Zielordner (<mapordner>/terrain) setzen und alles Geladene verwerfen (ohne zu speichern!)
    void open(const std::string& terrainDir);

    // Hoehe an der Weltposition (bilinear). false = dort gibt es kein Gelaende
    bool heightAt(double x, double z, double& y) const;
    // Strahl gegen das Gelaende (nur geladene Chunks). false = kein Treffer innerhalb von maxDist
    bool raycast(const glm::dvec3& origin, const glm::dvec3& dir, double maxDist, glm::dvec3& hit) const;

    // Pinsel. strength in m/s (Anheben/Absenken) bzw. Anteil/s (Glaetten/Einebnen). `target` = Zielhoehe fuer Einebnen.
    // Erzeugt fehlende Chunks (flach, Hoehe 0). Sammelt die Zustaende VOR der Aenderung in `stroke` (fuer Undo).
    void paint(const glm::dvec3& center, double radius, double strength, BrushMode mode, double target, double dt,
               HeightSnapshot* stroke);
    // Chunk(s) sofort flach anlegen (z.B. ein Feld um die Kamera)
    void createAround(const glm::dvec3& center, double radius, HeightSnapshot* stroke);

    // Passt das Gelaende an einen Gleispfad an: Planum auf Hoehe (Schienenoberkante - depth) und seitlich eine Boeschung
    // (Damm, wo das Gelaende tiefer liegt; Einschnitt, wo es hoeher liegt). path = Punkte der Gleisachse (Oberkante Schiene).
    // Erzeugt fehlende Chunks (flach, Hoehe 0) bzw. laedt sie von der Platte. Sammelt den Zustand VOR der Aenderung in `stroke`.
    // Rueckgabe: Anzahl geaenderter Gelaendepunkte. Die Aufloesung ist die des Gelaendes (cellSize()): sehr feine Gleise
    // brauchen feines Gelaende.
    size_t fitToPath(const std::vector<glm::dvec3>& path, const TrackFit& fit, HeightSnapshot* stroke);
    // Schicht "Gleis-Planum": fitToPath merkt sich pro Gelaendepunkt, wie viel es veraendert hat. clearFit() nimmt genau das wieder
    // weg (Basis-Gelaende und Pinselarbeit bleiben) -> danach neu anpassen. So laesst sich das Planum nach einer Gleisaenderung
    // sauber neu berechnen, ohne dass das alte Planum stehen bleibt. Laedt auch Chunks von der Platte, die eine Schicht haben.
    // Sammelt den Zustand VOR der Aenderung in `stroke` (Undo). Rueckgabe: Anzahl zurueckgenommener Gelaendepunkte.
    size_t clearFit(HeightSnapshot* stroke);

    // Hoehenkarte ins Gelaende schreiben (ueberschreibt die Hoehen im Bereich der Karte, erzeugt fehlende Chunks, laedt vorhandene).
    // Bilinear auf das Raster des Gelaendes umgerechnet. Sammelt den Zustand VOR der Aenderung in `stroke` (darf nullptr sein:
    // bei sehr grossen Karten kein Undo). Rueckgabe: Anzahl gesetzter Gelaendepunkte. info (optional) bekommt eine Zusammenfassung.
    // Danach save() und stream() aufrufen, damit nicht tausende Chunks im Speicher bleiben.
    size_t importGrid(const HeightGrid& grid, const HeightImport& imp, HeightSnapshot* stroke, std::string* info = nullptr);
    // Wie viele Chunks die Karte voraussichtlich beruehrt (fuer die Entscheidung Undo ja/nein)
    size_t importChunkEstimate(const HeightGrid& grid, const HeightImport& imp) const;

    // Uebersicht aller Chunks (im Speicher und auf der Platte) mit etwa wantedCell Metern je Zelle (Zweierpotenz-Vielfaches der
    // Gelaende-Zelle). Liest Chunk-Dateien, die nicht geladen sind, kurz ein (aendert den Speicher nicht).
    bool buildOverview(double wantedCell, TerrainOverview& out) const;

    // Undo/Redo: Hoehen kompletter Chunks setzen / auslesen
    void applyHeights(const HeightSnapshot& snap);
    HeightSnapshot snapshotOf(const HeightSnapshot& keysFrom) const;   // aktuelle Hoehen der Chunks, die in keysFrom vorkommen

    // Streaming um die Kamera (arbeitet nur bei Chunk-Wechsel bzw. wenn noch etwas aussteht). true = Chunks geaendert.
    bool stream(const glm::dvec3& center, float loadRadius, float unloadRadius, bool immediate = false);
    // Speichert geaenderte Chunks. dir != aktueller Ordner -> alle geladenen Chunks (z.B. bei "Speichern unter").
    bool save(const std::string& terrainDir);
    bool anyDirty() const;

    // Vor Renderer::beginFrame(): fehlende/geaenderte Meshes (neu) aufbauen. Danach draw() zwischen beginFrame und endScene.
    void updateMeshes(Renderer& renderer);
    void draw(Renderer& renderer) const;

    size_t chunkCount() const { return m_chunks.size(); }
    bool   hasFitLayer() const;
    // Gibt es an dieser Weltposition Gelaende (geladen oder als Datei auf der Platte)? Fuer Pruefungen ausserhalb des geladenen Bereichs.
    bool   coversWorld(double x, double z) const;   // mindestens ein geladener Chunk hat eine Gleis-Planum-Schicht

    // ---- Fern-Gelaende: grobe Chunks (nur Hoehen von der Platte, ca. 1/8 der Aufloesung) jenseits des geladenen Bereichs, mit Rand-Schuerze gegen
    // Risse. Damit sind Berge am Horizont sichtbar, obwohl nur ~1 km voll geladen wird. 0 = aus. Gespeichert in terrain.cfg.
    // Hinweis: Fernsicht des Renderers (Far-Plane) und Nebelende muessen mindestens so weit reichen.
    void   setFarRadius(float meters);
    float  farRadius() const { return m_farRadius; }
    size_t farChunkCount() const { return m_far.size(); }

    // ---- Wasser: ebene Flaeche auf Hoehe `level`, sichtbar wo das Gelaende darunter liegt (Seen, Fluesse). Gespeichert in terrain.cfg.
    void  setWater(bool on, float level);
    bool  waterOn() const { return m_waterOn; }
    float waterLevel() const { return m_waterLevel; }

    // ---- Tunnel: das Gelaende ueber dem Pfad wird ausgeschnitten (Loecher im Mesh, Breite = 2 * radius). Regel statt Chunk-Daten,
    // gespeichert in <terrainDir>/tunnels.json. Hoehenabfragen (heightAt) ignorieren die Loecher; das Tunnelmodell setzt man als Objekt.
    struct Tunnel { std::vector<glm::dvec3> path; float radius = 6.0f; };
    const std::vector<Tunnel>& tunnels() const { return m_tunnels; }
    void setTunnels(std::vector<Tunnel> t);
    // Steigt bei jeder sichtbaren Aenderung (Mesh gebaut, Chunks geladen/entladen, Textur gewechselt). Fuer "nur bei Aenderung neu zeichnen".
    uint32_t revision() const { return m_rev; }

    // Bodentextur. path = relativ zum Asset-Ordner (setAssetDir), leer = erzeugte Gras-Textur. tileMeters = Kantenlaenge einer
    // Textur-Wiederholung in Metern. Wird in <terrainDir>/terrain.cfg gespeichert und wirkt ab dem naechsten updateMeshes().
    void setAssetDir(const std::string& dir) { m_assetDir = dir; }
    // Kachel-Texturen ueber den TextureStreamer laden (Hintergrund-Dekodierung, Upload mit Zeitbudget, Freigabe nach LRU).
    // nullptr = wie bisher synchron und ohne Freigabe. Der Streamer muss laenger leben als das Gelaende; pump()/trim() ruft der Aufrufer.
    void setTextureStreamer(TextureStreamer* ts) { m_ts = ts; }
    void setGroundTexture(const std::string& path, float tileMeters);
    const std::string& groundTexture() const { return m_texPath; }

    // Kachel-Texturen (z. B. Luftbild): liegt in <terrainDir>/tex/<cx>_<cz>.png ein Bild fuer einen Chunk, wird es auf diesen Chunk
    // gelegt (Kante an Kante, ein Bild je Chunk); Chunks ohne Bild behalten die Bodentextur. Erzeugt wird das mit
    // terrain_textur_kacheln.py. Die Bilder werden erst beim Aufbau des Chunk-Meshes geladen. Hinweis: Der Renderer kann Texturen
    // nicht freigeben, jeder besuchte Chunk behaelt seine Textur im Grafikspeicher (bei 128 px etwa 85 KB je Chunk).
    void setChunkTextures(bool on);
    bool chunkTexturesEnabled() const { return m_useChunkTex; }
    size_t chunkTextureCount() const { return m_photo.size(); }        // Chunks mit Kachel-Textur
    void reloadChunkTextures();                                        // Dateien erneut suchen (z. B. nach neuem Skriptlauf)
    float tileMeters() const { return m_tileMeters; }
    bool  textureFailed() const { return m_texFailed; }   // Datei nicht ladbar -> Ersatztextur aktiv

private:
    struct Far {   // grober Chunk fuer die Fernsicht
        std::vector<float> h;             // (nf+1)^2 Hoehen, nf = res / m_farStep
        float minH = 0.0f, maxH = 0.0f;
        uint32_t meshId = 0;
        bool hasMesh = false, meshDirty = true;
        std::vector<ModelNode> nodes;
    };
    struct TunSeg { double x0, z0, x1, z1, r; };

    struct Chunk {
        std::vector<float> h;             // (res+1)^2, Index = j * (res+1) + i
        bool dirty = false;               // Hoehen noch nicht gespeichert
        bool meshDirty = true;
        bool hasMesh = false;
        bool photo = false;               // Chunk hat eine eigene Kachel-Textur
        uint32_t photoHandle = 0;         // TextureStreamer-Handle der Kachel (0 = synchron geladen)
        std::vector<float> fit;           // Schicht "Gleis-Planum": Hoehenaenderung durch fitToPath je Punkt (leer = keine)
        uint32_t meshId = 0;
        float minH = 0.0f, maxH = 0.0f;
        std::vector<ModelNode> nodes;     // genau ein Node, sobald hasMesh
    };

    static int floorDiv(int a, int b) { int q = a / b; if ((a % b != 0) && ((a < 0) != (b < 0))) --q; return q; }
    Chunk* find(const ChunkKey& k);
    const Chunk* find(const ChunkKey& k) const;
    Chunk& getOrCreate(const ChunkKey& k);
    bool vertexHeight(int gx, int gz, float& out) const;
    // fitDelta: Anteil der Aenderung, der zur Planum-Schicht gehoert; resetFit: Planum-Schicht an diesem Punkt loeschen (Import)
    void setVertex(int gx, int gz, float v, HeightSnapshot* stroke, float fitDelta = 0.0f, bool resetFit = false);
    static std::vector<float> snapOf(const Chunk& c);   // Hoehen (+ Planum-Schicht, falls vorhanden) fuer Undo
    void resolvePhotos();
    void markNeighborsDirty(const ChunkKey& k);
    void buildMesh(Renderer& renderer, const ChunkKey& k, Chunk& c);
    bool loadChunkFile(const ChunkKey& k);
    void loadConfig();
    bool writeConfig(const std::string& dir) const;
    bool writeChunkFile(const ChunkKey& k, const Chunk& c, const std::string& dir) const;

    // Fern-Gelaende, Wasser, Tunnel
    int   m_farStep = 8;
    float m_farRadius = 3000.0f;
    bool  m_farPending = false;
    std::unordered_map<ChunkKey, Far, ChunkKeyHash> m_far;
    std::unordered_set<ChunkKey, ChunkKeyHash> m_diskKeys;   // Chunks, zu denen es eine Datei gibt (Kandidaten fuer die Fernsicht)
    std::vector<uint32_t> m_freeFarMeshes;
    bool m_waterOn = false;
    float m_waterLevel = 0.0f;
    uint32_t m_waterMesh = 0;
    ModelNode m_waterNode;
    std::vector<Tunnel> m_tunnels;
    std::vector<TunSeg> m_tunSegs;
    bool m_tunDirty = false;
    std::vector<uint32_t> m_holeIdx;
    bool readFarChunk(const ChunkKey& k, Far& out) const;
    void scanDisk();
    void streamFar(const glm::dvec3& center, bool immediate);
    void buildFarMesh(Renderer& renderer, const ChunkKey& k, Far& f);
    void ensureWaterMesh(Renderer& renderer);
    void rebuildTunSegs();
    void loadTunnels();
    bool writeTunnels(const std::string& dir) const;

    float m_chunkSize = 256.0f;
    int   m_res = 64;
    std::string m_dir;
    std::unordered_map<ChunkKey, Chunk, ChunkKeyHash> m_chunks;
    struct PhotoInfo { uint32_t handle = 0, tex = 0; int w = 0, h = 0; };   // Streamer-Handle ODER synchron geladene Textur-ID, Bildgroesse
    std::unordered_map<ChunkKey, PhotoInfo, ChunkKeyHash> m_photo;     // Kachel-Texturen je Chunk (Abmessungen gemerkt: kein Dateizugriff pro Mesh)
    std::unordered_set<ChunkKey, ChunkKeyHash> m_noChunkTex;           // Chunks ohne (ladbare) Kachel-Textur
    bool     m_useChunkTex = true;
    PhotoInfo chunkPhoto(Renderer& renderer, const ChunkKey& k);
    TextureStreamer* m_ts = nullptr;
    std::vector<Vertex> m_vertScratch;      // wiederverwendete Puffer fuer buildMesh (keine Allokation pro Chunk)
    std::vector<uint32_t> m_idx;            // Indexpuffer: fuer alle Chunks gleich
    int m_idxRes = 0;
    std::vector<ChunkKey> m_dirtyScratch;
    std::unordered_set<ChunkKey, ChunkKeyHash> m_missing;   // Chunks, zu denen es keine Datei gibt (nicht bei jedem Chunk-Wechsel erneut versuchen)
    std::vector<uint32_t> m_freeMeshes;   // Meshes entladener Chunks (der Renderer kann sie nicht freigeben -> wiederverwenden)
    uint32_t m_texture = 0;               // aktive Textur (Datei oder erzeugt)
    uint32_t m_procTexture = 0;           // erzeugte Gras-Textur
    std::unordered_map<std::string, uint32_t> m_texCache;   // geladene Dateien (der Renderer kann Texturen nicht freigeben)
    std::string m_assetDir, m_texPath;
    float    m_tileMeters = 8.0f;
    uint32_t m_rev = 1;
    bool     m_texDirty = true;           // Textur muss (neu) gewaehlt werden
    bool     m_texFailed = false;
    bool     m_cfgDirty = false;          // terrain.cfg noch nicht gespeichert
    bool     m_streamReady = false;
    bool     m_streamPending = false;
    ChunkKey m_lastCam;
};