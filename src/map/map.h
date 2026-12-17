#pragma once

#include <cstdint>
#include <functional>
#include <glm/glm.hpp>
#include <string>
#include <unordered_map>
#include <vector>

#include "renderer/renderer.h"

// ---------------------------------------------------------------------------------------------
// Map-Daten (reine Daten, werden als .json gespeichert)
//
// Speicherformat (Ordner statt einer Datei):
//   <mapPath>/map.json              Kopf: version, name, timeOfDay, chunkSize
//   <mapPath>/chunks/<cx>_<cz>.json ein Chunk = ein Quadrat von chunkSize x chunkSize Metern (X/Z-Raster)
//
// Welcher Chunk ein Objekt besitzt, ergibt sich allein aus seiner Position -> wird ein Objekt im
// Editor ueber eine Chunk-Grenze geschoben, landet es beim Speichern automatisch im richtigen Chunk.
// Im Speicher (MapData::objects) liegen nur die Objekte der gerade geladenen Chunks.
// ---------------------------------------------------------------------------------------------

// Ein platziertes Objekt: eine .glb-Datei an einer Position (double -> kein Zittern auf langen Strecken)
struct MapObject {
    std::string model;                 // Pfad zur .glb (relativ zum Arbeitsverzeichnis)
    glm::dvec3  position = glm::dvec3(0.0);
    glm::vec3   rotation = glm::vec3(0.0f);   // Euler-Winkel in Grad (X, Y, Z), Matrix = Rz * Ry * Rx (wie ImGuizmo)
    float       scale    = 1.0f;              // gleichmaessig (der Renderer nimmt das fuer die Beleuchtung an)
    uint32_t    id       = 0;                 // nur zur Laufzeit (Undo/Redo), wird NICHT gespeichert; vergibt MapData
    bool        selected = false;             // nur Editor: Objekt ist ausgewaehlt (Mehrfachauswahl), wird NICHT gespeichert

    glm::dmat4 matrix() const;
};

// Chunk-Koordinate im X/Z-Raster
struct ChunkKey {
    int32_t x = 0;
    int32_t z = 0;
    bool operator==(const ChunkKey& o) const { return x == o.x && z == o.z; }
    bool operator!=(const ChunkKey& o) const { return !(*this == o); }
};

struct ChunkKeyHash {
    size_t operator()(const ChunkKey& k) const {
        const uint64_t v = (static_cast<uint64_t>(static_cast<uint32_t>(k.x)) << 32) | static_cast<uint32_t>(k.z);
        return std::hash<uint64_t>()(v * 0x9E3779B97F4A7C15ull);
    }
};

struct MapData {
    std::string name      = "Neue Map";
    float       timeOfDay = 12.0f;            // Uhrzeit (0..24), wird an Renderer::setTimeOfDay gegeben

    // Chunk-Einstellungen
    float chunkSize         = 256.0f;   // Kantenlaenge eines Chunks in Metern. Steht im map.json und wird beim Laden gelesen.
                                        // NICHT aendern, wenn schon Chunk-Dateien existieren (sonst passt das Raster nicht mehr).
    float loadRadius        = 1000.0f;  // Chunks, die naeher als das an der Kamera liegen, werden geladen (Meter)
    float unloadRadius      = 1300.0f;  // Chunks, die weiter weg liegen, werden entladen (> loadRadius, sonst flackert es an der Grenze)
    int   maxLoadsPerUpdate = 2;        // so viele Chunk-DATEIEN pro stream()-Aufruf lesen (verteilt Ruckler auf mehrere Frames)

    // Pro Map gespeicherte Einstellungen (im Kopf map.json). -1 bzw. false = nicht gesetzt.
    float fogStart = -1.0f, fogEnd = -1.0f;                 // Sicht/Nebel (m)
    bool  hasCamera = false;                                // gespeicherte Start-Kamera
    glm::dvec3 camPos = glm::dvec3(0.0);
    float camYaw = 0.0f, camPitch = 0.0f;
    struct Bookmark { std::string name; glm::dvec3 pos = glm::dvec3(0.0); float yaw = 0.0f, pitch = 0.0f; };
    std::vector<Bookmark> bookmarks;                        // Kamera-Lesezeichen

    // Alle Objekte der derzeit geladenen Chunks. Der Editor darf die Liste direkt aendern
    // (hinzufuegen, loeschen, verschieben): beim Speichern bzw. Entladen werden geaenderte Chunks automatisch erkannt.
    std::vector<MapObject> objects;

    // Fuegt ein Objekt hinzu (vergibt eine neue id, wenn es keine hat) und liefert seinen Index.
    int addObject(MapObject o);

    // Welcher Chunk liegt an dieser Weltposition?
    ChunkKey chunkOf(const glm::dvec3& p) const;

    // Speichert in den Ordner `dir`: Kopf + alle GEAENDERTEN geladenen Chunks (unveraenderte werden nicht angefasst).
    // Jede Datei wird atomar geschrieben (erst .tmp, dann umbenennen). false = mindestens eine Datei ging schief.
    // Der erste save() in einen neuen Ordner schreibt alle geladenen Chunks.
    bool save(const std::string& dir);

    // Liest nur den Kopf (name, timeOfDay, chunkSize) und verwirft alle geladenen Objekte.
    // Danach stream(..., immediate = true) aufrufen, um die Chunks um die Kamera zu laden.
    // false = Ordner/Kopf fehlt oder ist kaputt, MapData bleibt dann unveraendert.
    bool load(const std::string& dir);

    // Einmalige Umstellung: liest eine alte Einzeldatei (Format v1/v2) komplett in den Speicher.
    // Danach save(dir) aufrufen -> schreibt alle Chunks. false = Datei fehlt/kaputt, MapData bleibt unveraendert.
    bool importLegacy(const std::string& file);

    // Chunk-Streaming: laedt Chunks im loadRadius um `center`, entlaedt Chunks ausserhalb von unloadRadius
    // (geaenderte werden vorher gespeichert; schlaegt das fehl, bleibt der Chunk geladen).
    // `selected` = Index des gewaehlten Objekts in `objects`; wird nachgefuehrt (-1, wenn es entladen wurde).
    // Arbeitet nur, wenn die Kamera den Chunk gewechselt hat oder noch Chunks ausstehen -> pro Frame aufrufbar.
    // immediate = true laedt alles auf einmal (fuer den Start). Rueckgabe true = `objects` hat sich
    // geaendert -> MapScene::build() neu aufrufen.
    bool stream(const glm::dvec3& center, int& selected, bool immediate = false);

    // Beim naechsten stream()-Aufruf auf jeden Fall pruefen (z.B. nach Aenderung von loadRadius)
    void requestStream() { m_streamReady = false; }

    size_t loadedChunkCount() const { return m_loaded.size(); }
    bool   streamPending() const { return m_streamPending; }

private:
    std::string m_dir;   // Zielordner (gesetzt durch load()/save())
    // Geladene Chunks -> Hash des Inhalts, so wie er auf der Platte liegt. Weicht der aktuelle Hash ab, ist der Chunk geaendert.
    std::unordered_map<ChunkKey, uint64_t, ChunkKeyHash> m_loaded;
    uint32_t m_nextId        = 1;
    bool     m_streamReady   = false;
    bool     m_streamPending = false;
    ChunkKey m_lastCam;

    bool adoptOrphans();   // Objekte in nicht geladenen Chunks (z.B. weit weggeschoben) -> deren Chunk nachladen
    bool loadChunk(const ChunkKey& key);   // true = Datei existierte
};

// ---------------------------------------------------------------------------------------------
// Karte zeichnen: laedt jedes Modell nur einmal und zeichnet alle Kopien per Instancing
// ---------------------------------------------------------------------------------------------
class MapScene {
public:
    // Baut die Instanzen aus der Map neu auf. Bereits geladene Modelle bleiben erhalten und werden
    // nicht doppelt hochgeladen (der Renderer kann Meshes nicht freigeben) -> gefahrlos nach jeder
    // Aenderung im Editor oder nach jedem Chunk-Wechsel aufrufbar. baseDir wird den Modellpfaden der Map vorangestellt.
    void build(Renderer& renderer, const MapData& map, const std::string& baseDir = "", bool mergeStatic = true);
    // Zwischen beginFrame() und endScene() aufrufen.
    void draw(Renderer& renderer) const;
    void clear() { m_entries.clear(); m_index.clear(); }

    size_t modelCount() const { return m_entries.size(); }

    // Welches Objekt trifft der Strahl (origin + t * dir, dir normalisiert)? -1 = keins.
    // Grobe Pruefung ueber Kugeln um die Modell-Bounds; bei mehreren Treffern gewinnt das KLEINSTE Objekt,
    // damit man Dinge auf einem grossen Gelaende-Modell trotzdem anklicken kann.
    int pick(const MapData& map, const glm::dvec3& origin, const glm::dvec3& dir) const;

    // Bounds des geladenen Modells (lokaler Raum). false = Modell nicht geladen.
    bool boundsOf(const std::string& path, ModelBounds& out) const {
        const auto it = m_index.find(path);
        if (it == m_index.end() || m_entries[it->second].nodes.empty() || !m_entries[it->second].bounds.valid) return false;
        out = m_entries[it->second].bounds;
        return true;
    }

    // true, wenn das Modell mit diesem Pfad (wie in der Map) erfolgreich geladen wurde
    bool modelLoaded(const std::string& path) const {
        const auto it = m_index.find(path);
        return it != m_index.end() && !m_entries[it->second].nodes.empty();
    }

private:
    struct Entry {
        std::string             path;      // Modellpfad aus der Map
        std::vector<ModelNode>  nodes;
        ModelBounds             bounds;
        std::vector<glm::dmat4> instances;
    };
    std::vector<Entry> m_entries;
    std::unordered_map<std::string, size_t> m_index;   // Modellpfad -> Index in m_entries
};