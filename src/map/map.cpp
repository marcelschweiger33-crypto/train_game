#include "map/map.h"

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <unordered_set>

#include <glm/gtc/matrix_transform.hpp>

#include <nlohmann/json.hpp>

using json = nlohmann::json;
namespace fs = std::filesystem;

// Kopf (map.json):  version 3 = Chunk-Format
// Chunk-Datei:      { "version":1, "models":[...], "objects":[ [modelIdx, px,py,pz, rx,ry,rz, scale], ... ] }
// Alte Einzeldatei: v1 = Objekte als Dictionaries { model, pos, rot, scale }, v2 = wie Chunk-Datei, aber alles in einer Datei
static constexpr int    kMapVersion   = 3;
static constexpr int    kChunkVersion = 1;
static constexpr size_t kObjectFields = 8;

glm::dmat4 MapObject::matrix() const {
    glm::dmat4 m = glm::translate(glm::dmat4(1.0), position);
    // Reihenfolge wie bei ImGuizmo (R = Rz * Ry * Rx), damit das Gizmo und die Zahlenfelder zusammenpassen
    m = glm::rotate(m, glm::radians(static_cast<double>(rotation.z)), glm::dvec3(0, 0, 1));
    m = glm::rotate(m, glm::radians(static_cast<double>(rotation.y)), glm::dvec3(0, 1, 0));
    m = glm::rotate(m, glm::radians(static_cast<double>(rotation.x)), glm::dvec3(1, 0, 0));
    return glm::scale(m, glm::dvec3(static_cast<double>(scale)));
}

// ---------------------------------------------------------------------------------------------
// Hilfsfunktionen
// ---------------------------------------------------------------------------------------------
namespace {

using ObjectList = std::vector<const MapObject*>;
using ChunkGroups = std::unordered_map<ChunkKey, ObjectList, ChunkKeyHash>;

bool finite3(double a, double b, double c) {
    return std::isfinite(a) && std::isfinite(b) && std::isfinite(c);
}

void sanitize(MapObject& o) {
    if (!(o.scale > 0.0f) || !std::isfinite(o.scale)) o.scale = 1.0f;
}

uint64_t fnv(uint64_t h, const void* data, size_t n) {
    const unsigned char* p = static_cast<const unsigned char*>(data);
    for (size_t i = 0; i < n; ++i) { h ^= p[i]; h *= 1099511628211ull; }
    return h;
}

uint64_t hashObject(const MapObject& o) {
    uint64_t h = 1469598103934665603ull;
    h = fnv(h, o.model.data(), o.model.size());
    const double p[3] = { o.position.x, o.position.y, o.position.z };
    h = fnv(h, p, sizeof(p));
    const float r[4] = { o.rotation.x, o.rotation.y, o.rotation.z, o.scale };
    h = fnv(h, r, sizeof(r));
    h ^= h >> 33; h *= 0xff51afd7ed558ccdull; h ^= h >> 33;
    return h;
}

// Reihenfolge-unabhaengig (Summe) -> Umsortieren der Objektliste gilt nicht als Aenderung. Leerer Chunk = 0.
uint64_t hashGroup(const ObjectList& list) {
    uint64_t h = 0;
    for (const MapObject* o : list) h += hashObject(*o);
    return h;
}

ChunkGroups groupByChunk(const MapData& map) {
    ChunkGroups groups;
    for (const MapObject& o : map.objects) groups[map.chunkOf(o.position)].push_back(&o);
    return groups;
}

const ObjectList& listOf(const ChunkGroups& g, const ChunkKey& k) {
    static const ObjectList kEmpty;
    const auto it = g.find(k);
    return it != g.end() ? it->second : kEmpty;
}

// Abstand (nur X/Z) vom Punkt c zum Rechteck des Chunks
double rectDist(const ChunkKey& k, double size, const glm::dvec3& c) {
    const double minX = static_cast<double>(k.x) * size, maxX = minX + size;
    const double minZ = static_cast<double>(k.z) * size, maxZ = minZ + size;
    const double dx = std::max({ minX - c.x, 0.0, c.x - maxX });
    const double dz = std::max({ minZ - c.z, 0.0, c.z - maxZ });
    return std::sqrt(dx * dx + dz * dz);
}

fs::path chunkPath(const fs::path& root, const ChunkKey& k) {
    return root / "chunks" / (std::to_string(k.x) + "_" + std::to_string(k.z) + ".json");
}

// Schreibt erst in <datei>.tmp und benennt dann um -> bei Absturz/vollem Datentraeger bleibt die alte Datei heil
bool atomicWrite(const fs::path& p, const std::string& content) {
    std::error_code ec;
    if (p.has_parent_path()) fs::create_directories(p.parent_path(), ec);

    fs::path tmp = p;
    tmp += ".tmp";
    {
        std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
        if (!f) {
            std::cerr << "Map: kann nicht schreiben: " << tmp.string() << std::endl;
            return false;
        }
        f.write(content.data(), static_cast<std::streamsize>(content.size()));
        f.flush();
        if (!f) {
            std::cerr << "Map: Schreibfehler: " << tmp.string() << std::endl;
            f.close();
            fs::remove(tmp, ec);
            return false;
        }
    }
    fs::rename(tmp, p, ec);   // ersetzt die alte Datei
    if (ec) {
        std::cerr << "Map: Umbenennen fehlgeschlagen: " << ec.message() << std::endl;
        fs::remove(tmp, ec);
        return false;
    }
    return true;
}

// Ein Chunk auf die Platte. Leerer Chunk -> Datei wird geloescht (keine Haufen leerer Dateien).
bool writeChunkFile(const fs::path& root, const ChunkKey& key, const ObjectList& list) {
    const fs::path path = chunkPath(root, key);
    if (list.empty()) {
        std::error_code ec;
        fs::remove(path, ec);
        return !ec;
    }

    std::vector<std::string> models;
    std::unordered_map<std::string, int> modelIdx;
    for (const MapObject* o : list) {
        if (modelIdx.emplace(o->model, static_cast<int>(models.size())).second) models.push_back(o->model);
    }

    // Kopf als normales JSON, Objekte danach eine Zeile pro Objekt (kompakt, aber diff-freundlich)
    std::ostringstream s;
    s << "{\n\"version\":" << kChunkVersion << ",\n";
    s << "\"models\":" << json(models).dump() << ",\n";
    s << "\"objects\":[";
    bool first = true;
    for (const MapObject* o : list) {
        const json row = json::array({ modelIdx[o->model],
                                       o->position.x, o->position.y, o->position.z,
                                       o->rotation.x, o->rotation.y, o->rotation.z,
                                       o->scale });
        s << (first ? "\n" : ",\n") << row.dump();
        first = false;
    }
    s << "\n]\n}\n";
    return atomicWrite(path, s.str());
}

// Zeilen [modelIdx, px,py,pz, rx,ry,rz, scale] lesen. Wirft bei kaputten Daten.
void parseRows(const json& objs, const std::vector<std::string>& models, std::vector<MapObject>& out) {
    out.reserve(out.size() + objs.size());
    for (const json& row : objs) {
        if (!row.is_array() || row.size() < kObjectFields)
            throw std::runtime_error("Objekt hat zu wenige Felder");

        const size_t mi = row[0].get<size_t>();
        if (mi >= models.size()) throw std::runtime_error("Modellindex ausserhalb der Tabelle");

        MapObject o;
        o.model    = models[mi];
        o.position = glm::dvec3(row[1].get<double>(), row[2].get<double>(), row[3].get<double>());
        o.rotation = glm::vec3(row[4].get<float>(), row[5].get<float>(), row[6].get<float>());
        o.scale    = row[7].get<float>();
        if (!finite3(o.position.x, o.position.y, o.position.z) ||
            !finite3(o.rotation.x, o.rotation.y, o.rotation.z))
            throw std::runtime_error("Ungueltige Zahl (NaN/Inf)");
        sanitize(o);
        out.push_back(std::move(o));
    }
}

// Altes v1-Format: Objekte als Dictionaries
void parseDicts(const json& objs, std::vector<MapObject>& out) {
    out.reserve(out.size() + objs.size());
    for (const json& jo : objs) {
        MapObject o;
        o.model = jo.at("model").get<std::string>();
        if (jo.contains("pos"))
            o.position = glm::dvec3(jo["pos"][0].get<double>(), jo["pos"][1].get<double>(), jo["pos"][2].get<double>());
        if (jo.contains("rot"))
            o.rotation = glm::vec3(jo["rot"][0].get<float>(), jo["rot"][1].get<float>(), jo["rot"][2].get<float>());
        o.scale = jo.value("scale", 1.0f);
        if (!finite3(o.position.x, o.position.y, o.position.z) ||
            !finite3(o.rotation.x, o.rotation.y, o.rotation.z))
            throw std::runtime_error("Ungueltige Zahl (NaN/Inf)");
        sanitize(o);
        out.push_back(std::move(o));
    }
}

enum class ReadResult { Missing, Ok, Corrupt };

ReadResult readChunkFile(const fs::path& path, std::vector<MapObject>& out) {
    std::ifstream f(path, std::ios::binary);
    if (!f) return ReadResult::Missing;
    try {
        const json j = json::parse(f);
        const std::vector<std::string> models = j.at("models").get<std::vector<std::string>>();
        parseRows(j.at("objects"), models, out);
    } catch (const std::exception& e) {
        std::cerr << "Map: Chunk " << path.string() << " ist kaputt: " << e.what() << std::endl;
        out.clear();
        return ReadResult::Corrupt;
    }
    return ReadResult::Ok;
}

} // namespace

// ---------------------------------------------------------------------------------------------
// Chunk-Raster
// ---------------------------------------------------------------------------------------------
ChunkKey MapData::chunkOf(const glm::dvec3& p) const {
    const double size = std::max(static_cast<double>(chunkSize), 1.0);
    auto cell = [&](double v) {
        const double f = std::floor(v / size);
        return static_cast<int32_t>(std::clamp(f, -1.0e9, 1.0e9));
    };
    return ChunkKey{ cell(p.x), cell(p.z) };
}

int MapData::addObject(MapObject o) {
    if (o.id == 0) o.id = m_nextId++;
    objects.push_back(std::move(o));
    return static_cast<int>(objects.size()) - 1;
}

// ---------------------------------------------------------------------------------------------
// Speichern / Laden
// ---------------------------------------------------------------------------------------------
bool MapData::save(const std::string& dir) {
    const fs::path root(dir);
    const bool force = (dir != m_dir);   // neuer Zielordner -> alles schreiben, nicht nur Geaendertes

    if (force) {
        // Neuer Zielordner: es gibt dort nichts zu mergen, alle Chunks mit Objekten werden einfach geschrieben
        for (const MapObject& o : objects) m_loaded.emplace(chunkOf(o.position), 0ull);
    } else {
        adoptOrphans();   // weit weggeschobene Objekte: ihren Chunk dazuladen, damit nichts ueberschrieben wird
    }

    bool ok = true;
    {
        std::ostringstream s;
        s << "{\n\"version\":" << kMapVersion << ",\n";
        s << "\"name\":" << json(name).dump() << ",\n";
        s << "\"timeOfDay\":" << json(timeOfDay).dump() << ",\n";
        s << "\"chunkSize\":" << json(chunkSize).dump() << ",\n";
        s << "\"loadRadius\":" << json(loadRadius).dump() << ",\n";
        s << "\"fogStart\":" << json(fogStart).dump() << ",\n";
        s << "\"fogEnd\":" << json(fogEnd).dump() << ",\n";
        json jc = { { "set", hasCamera }, { "pos", json::array({ camPos.x, camPos.y, camPos.z }) },
                    { "yaw", camYaw }, { "pitch", camPitch } };
        s << "\"camera\":" << jc.dump() << ",\n";
        json jb = json::array();
        for (const Bookmark& b : bookmarks)
            jb.push_back({ { "name", b.name }, { "pos", json::array({ b.pos.x, b.pos.y, b.pos.z }) },
                           { "yaw", b.yaw }, { "pitch", b.pitch } });
        s << "\"bookmarks\":" << jb.dump() << "\n}\n";
        ok = atomicWrite(root / "map.json", s.str()) && ok;
    }

    const ChunkGroups groups = groupByChunk(*this);
    for (auto& kv : m_loaded) {
        const ObjectList& list = listOf(groups, kv.first);
        const uint64_t cur = hashGroup(list);
        if (!force && cur == kv.second) continue;   // unveraendert -> Datei nicht anfassen
        if (writeChunkFile(root, kv.first, list)) kv.second = cur;
        else ok = false;
    }

    if (ok) m_dir = dir;   // bei Fehlern bleibt der Ordner "neu" -> naechster save() schreibt wieder alles
    return ok;
}

bool MapData::load(const std::string& dir) {
    const fs::path root(dir);
    std::ifstream f(root / "map.json", std::ios::binary);
    if (!f) {
        std::cerr << "Map: Datei nicht gefunden: " << (root / "map.json").string() << std::endl;
        return false;
    }

    std::string newName = name;
    float newTime = timeOfDay;
    float newSize = chunkSize;
    float newLoad = loadRadius, newFogStart = -1.0f, newFogEnd = -1.0f;
    bool newHasCam = false;
    glm::dvec3 newCamPos(0.0);
    float newYaw = 0.0f, newPitch = 0.0f;
    std::vector<Bookmark> newBookmarks;
    try {
        const json j = json::parse(f);
        if (j.value("version", 0) < kMapVersion)
            throw std::runtime_error("kein Chunk-Format (erwartet version 3)");
        newName = j.value("name", newName);
        newTime = std::clamp(j.value("timeOfDay", newTime), 0.0f, 24.0f);
        newSize = j.value("chunkSize", newSize);
        if (!std::isfinite(newSize) || newSize < 16.0f) throw std::runtime_error("ungueltige chunkSize");
        newLoad = std::clamp(j.value("loadRadius", newLoad), 100.0f, 20000.0f);
        newFogStart = j.value("fogStart", -1.0f);
        newFogEnd = j.value("fogEnd", -1.0f);
        if (j.contains("camera")) {
            const json& jc = j.at("camera");
            newHasCam = jc.value("set", false);
            if (jc.contains("pos")) newCamPos = glm::dvec3(jc["pos"][0].get<double>(), jc["pos"][1].get<double>(), jc["pos"][2].get<double>());
            newYaw = jc.value("yaw", 0.0f);
            newPitch = jc.value("pitch", 0.0f);
        }
        if (j.contains("bookmarks")) {
            for (const json& jb : j.at("bookmarks")) {
                Bookmark b;
                b.name = jb.value("name", std::string("Lesezeichen"));
                b.pos = glm::dvec3(jb.at("pos").at(0).get<double>(), jb.at("pos").at(1).get<double>(), jb.at("pos").at(2).get<double>());
                b.yaw = jb.value("yaw", 0.0f);
                b.pitch = jb.value("pitch", 0.0f);
                newBookmarks.push_back(std::move(b));
            }
        }
    } catch (const std::exception& e) {
        std::cerr << "Map: Fehler beim Lesen von " << (root / "map.json").string() << ": " << e.what() << std::endl;
        return false;
    }

    name      = std::move(newName);
    timeOfDay = newTime;
    chunkSize = newSize;
    loadRadius = newLoad;
    unloadRadius = newLoad + newSize * 2.0f;
    fogStart = newFogStart;
    fogEnd = newFogEnd;
    hasCamera = newHasCam;
    camPos = newCamPos;
    camYaw = newYaw;
    camPitch = newPitch;
    bookmarks = std::move(newBookmarks);
    objects.clear();
    m_loaded.clear();
    m_dir = dir;
    m_streamReady = false;
    m_streamPending = false;
    return true;
}

bool MapData::importLegacy(const std::string& file) {
    std::ifstream f(file, std::ios::binary);
    if (!f) {
        std::cerr << "Map: Datei nicht gefunden: " << file << std::endl;
        return false;
    }

    std::string newName = name;
    float newTime = timeOfDay;
    std::vector<MapObject> newObjects;
    try {
        const json j = json::parse(f);
        const int version = j.value("version", 1);
        newName = j.value("name", newName);
        newTime = std::clamp(j.value("timeOfDay", newTime), 0.0f, 24.0f);
        if (version >= 2) parseRows(j.at("objects"), j.at("models").get<std::vector<std::string>>(), newObjects);
        else              parseDicts(j.at("objects"), newObjects);
    } catch (const std::exception& e) {
        std::cerr << "Map: Fehler beim Lesen von " << file << ": " << e.what() << std::endl;
        return false;
    }

    name      = std::move(newName);
    timeOfDay = newTime;
    objects   = std::move(newObjects);
    for (MapObject& o : objects) o.id = m_nextId++;
    m_loaded.clear();
    for (const MapObject& o : objects) m_loaded.emplace(chunkOf(o.position), 0ull);   // Hash 0 = "noch nie gespeichert" -> save() schreibt sie
    m_dir.clear();                                                                    // -> naechster save() schreibt alle Chunks
    m_streamReady = false;
    m_streamPending = false;
    return true;
}

// ---------------------------------------------------------------------------------------------
// Streaming
// ---------------------------------------------------------------------------------------------
bool MapData::loadChunk(const ChunkKey& key) {
    std::vector<MapObject> loaded;
    const fs::path path = chunkPath(fs::path(m_dir), key);
    const ReadResult r = readChunkFile(path, loaded);
    if (r == ReadResult::Corrupt) {
        // Datei nicht verlieren und nicht ueberschreiben: beiseite legen, Chunk gilt als leer
        std::error_code ec;
        fs::path bad = path;
        bad += ".corrupt";
        fs::rename(path, bad, ec);
        if (!ec) std::cerr << "Map: kaputter Chunk wurde nach " << bad.string() << " verschoben." << std::endl;
    }

    uint64_t h = 0;
    for (MapObject& o : loaded) { h += hashObject(o); o.id = m_nextId++; }
    m_loaded[key] = h;   // Hash des Dateiinhalts (ohne evtl. schon vorhandene Fremd-Objekte, die hierher geschoben wurden)

    objects.reserve(objects.size() + loaded.size());
    for (MapObject& o : loaded) objects.push_back(std::move(o));
    return r == ReadResult::Ok;
}

bool MapData::adoptOrphans() {
    if (m_dir.empty()) return false;
    std::vector<ChunkKey> missing;
    std::unordered_set<ChunkKey, ChunkKeyHash> seen;
    for (const MapObject& o : objects) {
        const ChunkKey k = chunkOf(o.position);
        if (m_loaded.find(k) == m_loaded.end() && seen.insert(k).second) missing.push_back(k);
    }
    bool changed = false;
    for (const ChunkKey& k : missing) changed |= loadChunk(k);   // haengt nur hinten an -> Indizes (Auswahl) bleiben stabil
    return changed;
}

bool MapData::stream(const glm::dvec3& center, int& selected, bool immediate) {
    if (m_dir.empty()) return false;

    const ChunkKey cam = chunkOf(center);
    if (!immediate && m_streamReady && !m_streamPending && cam == m_lastCam) return false;
    m_streamReady = true;
    m_lastCam = cam;

    const double size = std::max(static_cast<double>(chunkSize), 1.0);
    const double R = std::max(static_cast<double>(loadRadius), 1.0);
    const double U = std::max(static_cast<double>(unloadRadius), R + 1.0);

    bool changed = adoptOrphans();

    // 1) Entladen: Chunks ausserhalb von U. Geaenderte werden vorher gespeichert; klappt das nicht, bleiben sie geladen.
    {
        std::unordered_set<ChunkKey, ChunkKeyHash> drop;
        for (const auto& kv : m_loaded)
            if (rectDist(kv.first, size, center) > U) drop.insert(kv.first);

        if (!drop.empty()) {
            ChunkGroups groups;
            for (const MapObject& o : objects) {
                const ChunkKey k = chunkOf(o.position);
                if (drop.count(k)) groups[k].push_back(&o);
            }

            for (auto it = drop.begin(); it != drop.end();) {
                const ObjectList& list = listOf(groups, *it);
                if (hashGroup(list) != m_loaded[*it] && !writeChunkFile(fs::path(m_dir), *it, list)) {
                    it = drop.erase(it);   // Speichern fehlgeschlagen -> NICHT entladen (sonst waeren die Aenderungen weg)
                    continue;
                }
                ++it;
            }

            if (!drop.empty()) {
                std::vector<MapObject> kept;
                kept.reserve(objects.size());
                int newSelected = -1;
                bool removedAny = false;
                for (size_t i = 0; i < objects.size(); ++i) {
                    if (drop.count(chunkOf(objects[i].position))) { removedAny = true; continue; }
                    if (static_cast<int>(i) == selected) newSelected = static_cast<int>(kept.size());
                    kept.push_back(std::move(objects[i]));
                }
                objects = std::move(kept);
                selected = newSelected;
                for (const ChunkKey& k : drop) m_loaded.erase(k);
                changed |= removedAny;
            }
        }
    }

    // 2) Laden: Chunks im Radius R, naechste zuerst. Fehlende Dateien (leere Chunks) kosten nichts und zaehlen nicht zum Limit.
    {
        const int x0 = static_cast<int>(std::floor((center.x - R) / size)), x1 = static_cast<int>(std::floor((center.x + R) / size));
        const int z0 = static_cast<int>(std::floor((center.z - R) / size)), z1 = static_cast<int>(std::floor((center.z + R) / size));

        std::vector<std::pair<double, ChunkKey>> want;
        for (int z = z0; z <= z1; ++z) {
            for (int x = x0; x <= x1; ++x) {
                const ChunkKey k{ x, z };
                if (m_loaded.find(k) != m_loaded.end()) continue;
                const double d = rectDist(k, size, center);
                if (d <= R) want.emplace_back(d, k);
            }
        }
        std::sort(want.begin(), want.end(), [](const auto& a, const auto& b) { return a.first < b.first; });

        int budget = immediate ? INT32_MAX : std::max(1, maxLoadsPerUpdate);
        size_t i = 0;
        for (; i < want.size() && budget > 0; ++i) {
            if (loadChunk(want[i].second)) { --budget; changed = true; }
        }
        m_streamPending = i < want.size();
    }

    return changed;
}

// ---------------------------------------------------------------------------------------------
// MapScene
// ---------------------------------------------------------------------------------------------
void MapScene::build(Renderer& renderer, const MapData& map, const std::string& baseDir, bool mergeStatic) {
    for (Entry& e : m_entries) e.instances.clear();      // nur Instanzen leeren, Modelle bleiben

    for (const MapObject& o : map.objects) {
        size_t idx;
        const auto it = m_index.find(o.model);
        if (it != m_index.end()) {
            idx = it->second;
        } else {
            Entry e;
            e.path   = o.model;
            e.nodes  = renderer.loadGlbModel(baseDir + o.model, mergeStatic);
            e.bounds = renderer.getLastModelBounds();   // direkt nach dem Laden abholen
            if (e.nodes.empty()) {
                std::cerr << "Map: Modell konnte nicht geladen werden: " << o.model << std::endl;
            }
            idx = m_entries.size();
            m_entries.push_back(std::move(e));
            m_index.emplace(o.model, idx);
        }
        m_entries[idx].instances.push_back(o.matrix());
    }
}

void MapScene::draw(Renderer& renderer) const {
    for (const Entry& e : m_entries) {
        if (e.nodes.empty() || e.instances.empty()) continue;
        renderer.drawModelInstanced(e.nodes, e.bounds, e.instances);
    }
}

int MapScene::pick(const MapData& map, const glm::dvec3& origin, const glm::dvec3& dir) const {
    int best = -1;
    double bestRadius = 1e300;

    for (size_t i = 0; i < map.objects.size(); ++i) {
        const MapObject& o = map.objects[i];

        // Kugel um das Objekt (ohne geladenes Modell: kleine Kugel um die Position)
        const Entry* e = nullptr;
        if (const auto it = m_index.find(o.model); it != m_index.end()) e = &m_entries[it->second];
        const bool hasBounds = e && !e->nodes.empty() && e->bounds.valid;

        const double scale  = static_cast<double>(o.scale);
        const double radius = hasBounds ? std::max(static_cast<double>(e->bounds.radius()) * scale, 0.5) : 2.0;

        // Grober Vorab-Test ohne Matrix: Kugel um die Position, die den Bounds-Mittelpunkt sicher enthaelt.
        // Die meisten Objekte fallen hier raus, ohne dass die Matrix gebaut wird.
        const double reach = hasBounds ? radius + static_cast<double>(glm::length(e->bounds.center())) * scale : radius;
        {
            const glm::dvec3 oc = origin - o.position;
            const double b = glm::dot(oc, dir);
            const double disc = b * b - (glm::dot(oc, oc) - reach * reach);
            if (disc < 0.0 || -b + std::sqrt(disc) < 0.0) continue;
        }
        if (radius >= bestRadius) continue;   // kann das beste Ergebnis eh nicht mehr schlagen

        // Exakter Test mit dem echten Mittelpunkt
        const glm::dvec3 center = hasBounds
            ? glm::dvec3(o.matrix() * glm::dvec4(glm::dvec3(e->bounds.center()), 1.0))
            : o.position;

        // Strahl-Kugel-Schnitt (Kamera darf auch innerhalb der Kugel liegen)
        const glm::dvec3 oc = origin - center;
        const double b = glm::dot(oc, dir);
        const double disc = b * b - (glm::dot(oc, oc) - radius * radius);
        if (disc < 0.0) continue;
        if (-b + std::sqrt(disc) < 0.0) continue;   // Kugel liegt hinter der Kamera

        bestRadius = radius;
        best = static_cast<int>(i);
    }
    return best;
}