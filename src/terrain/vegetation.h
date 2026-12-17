#pragma once
// ============================================================================
// Bewuchs als REGEL statt als einzelne Objekte (vegetation.json im Map-Ordner).
//
//  Pro Art: Modell, Dichte (Stueck je km^2), erlaubte Neigung und Hoehe, Groessenbereich. Die Positionen ergeben sich
//  deterministisch aus Seed + Chunk (immer dieselben Baeume), werden nur um die Kamera erzeugt und nie gespeichert.
//  Ausgespart: Gleiskorridor (trackClearance), Wasser, Tunnelstrecken, zu steile oder zu hohe Hanglagen.
//  Gezeichnet wird per Instancing ueber eine eigene MapScene (wie die Map-Objekte).
// ============================================================================
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <string>
#include <unordered_map>
#include <vector>

#include <glm/glm.hpp>
#include <nlohmann/json.hpp>

#include "map/map.h"
#include "rail/track.h"
#include "terrain/terrain.h"

namespace veg {

struct Species {
    std::string model;               // relativ zum exe-Ordner, wie bei Map-Objekten
    float perKm2       = 2000.0f;    // Stueck je Quadratkilometer
    float minSlopeDeg  = 0.0f,  maxSlopeDeg = 35.0f;
    float minHeight    = -1.0e9f, maxHeight = 1.0e9f;   // Hoehe ueber 0 (Weltkoordinate)
    float scaleMin     = 0.8f,  scaleMax = 1.3f;
};

struct Rules {
    uint32_t seed = 1;
    float trackClearance = 6.0f;     // Abstand zur Gleisachse, in dem nichts waechst (m, hoechstens 15)
    float radius = 500.0f;           // Umkreis um die Kamera, in dem Bewuchs erzeugt wird (m)
    std::vector<Species> species;
};

inline bool load(const std::string& mapDir, Rules& out) {
    out = Rules();
    std::ifstream f(std::filesystem::path(mapDir) / "vegetation.json");
    if (!f) return false;
    try {
        const nlohmann::json j = nlohmann::json::parse(f);
        Rules r;
        r.seed = j.value("seed", 1u);
        r.trackClearance = j.value("trackClearance", r.trackClearance);
        r.radius = j.value("radius", r.radius);
        for (const auto& e : j.value("species", nlohmann::json::array())) {
            Species s;
            s.model = e.value("model", std::string());
            s.perKm2 = e.value("perKm2", s.perKm2);
            s.minSlopeDeg = e.value("minSlopeDeg", s.minSlopeDeg); s.maxSlopeDeg = e.value("maxSlopeDeg", s.maxSlopeDeg);
            s.minHeight = e.value("minHeight", s.minHeight); s.maxHeight = e.value("maxHeight", s.maxHeight);
            s.scaleMin = e.value("scaleMin", s.scaleMin); s.scaleMax = e.value("scaleMax", s.scaleMax);
            if (!s.model.empty()) r.species.push_back(std::move(s));
        }
        out = std::move(r);
        return true;
    } catch (...) { return false; }
}

inline bool save(const std::string& mapDir, const Rules& r) {
    nlohmann::json j;
    j["seed"] = r.seed; j["trackClearance"] = r.trackClearance; j["radius"] = r.radius;
    j["species"] = nlohmann::json::array();
    for (const Species& s : r.species)
        j["species"].push_back({ { "model", s.model }, { "perKm2", s.perKm2 }, { "minSlopeDeg", s.minSlopeDeg }, { "maxSlopeDeg", s.maxSlopeDeg },
                                 { "minHeight", s.minHeight }, { "maxHeight", s.maxHeight }, { "scaleMin", s.scaleMin }, { "scaleMax", s.scaleMax } });
    const std::filesystem::path p = std::filesystem::path(mapDir) / "vegetation.json";
    std::filesystem::path tmp = p; tmp += ".tmp";
    { std::ofstream f(tmp, std::ios::trunc); if (!f) return false; f << j.dump(2); if (!f) return false; }
    std::error_code ec;
    std::filesystem::rename(tmp, p, ec);
    return !ec;
}

// Raster aus Gleispunkten fuer schnelle "wie weit bis zum naechsten Gleis"-Abfragen
class TrackGrid {
public:
    void build(const RailWorld& w) {
        m_cells.clear();
        for (const Track& t : w.tracks) {
            if (!t.valid()) continue;
            const double len = t.length();
            for (double s = 0.0; s <= len + 0.001; s += 3.0) {
                glm::dvec3 p, f;
                t.sample(std::min(s, len), p, f);
                m_cells[key(cellOf(p.x), cellOf(p.z))].emplace_back(static_cast<float>(p.x), static_cast<float>(p.z));
            }
        }
    }
    bool nearer(double x, double z, double dist) const {   // gibt es Gleis naeher als dist (hoechstens kCell)?
        const int cx = cellOf(x), cz = cellOf(z);
        const double d2 = dist * dist;
        for (int dz = -1; dz <= 1; ++dz)
            for (int dx = -1; dx <= 1; ++dx) {
                const auto it = m_cells.find(key(cx + dx, cz + dz));
                if (it == m_cells.end()) continue;
                for (const glm::vec2& q : it->second) {
                    const double ex = q.x - x, ez = q.y - z;
                    if (ex * ex + ez * ez <= d2) return true;
                }
            }
        return false;
    }
    static constexpr double kCell = 16.0;
private:
    static int cellOf(double v) { return static_cast<int>(std::floor(v / kCell)); }
    static int64_t key(int x, int z) { return (static_cast<int64_t>(x) << 32) ^ static_cast<uint32_t>(z); }
    std::unordered_map<int64_t, std::vector<glm::vec2>> m_cells;
};

class ScatterLayer {
public:
    void setRules(const Rules& r) { m_rules = r; m_dirty = true; }
    Rules& rules() { return m_rules; }           // Aenderungen danach mit invalidate() melden
    void invalidate() { m_dirty = true; }
    const std::vector<MapObject>& objects() const { return m_map.objects; }
    size_t count() const { return m_map.objects.size(); }
    uint32_t generation() const { return m_gen; }   // steigt bei jeder Neuverteilung (fuer "Szene neu zeichnen")

    // Pro Frame. Erzeugt neu, wenn die Kamera den Chunk wechselt, sich Gelaende/Gleise/Regeln aendern (hoechstens alle ~0.4 s).
    void update(Renderer& renderer, const Terrain& terrain, const RailWorld& rail, const std::string& baseDir, const glm::dvec3& cam, float dt) {
        m_since += dt;
        if (m_rules.species.empty()) { if (!m_map.objects.empty()) { m_map.objects.clear(); m_scene.build(renderer, m_map, baseDir, true); } return; }
        const double cs = std::max(static_cast<double>(terrain.chunkSize()), 16.0);
        const int cx = static_cast<int>(std::floor(cam.x / cs)), cz = static_cast<int>(std::floor(cam.z / cs));
        const double sig = trackSignature(rail);
        const bool moved = !m_have || cx != m_cx || cz != m_cz;
        const bool changed = m_dirty || terrain.revision() != m_rev || sig != m_trackSig;
        if (!(moved || changed) || (m_since < 0.4 && m_have && !m_dirty)) return;
        if (sig != m_trackSig || !m_have) { m_grid.build(rail); m_trackSig = sig; }
        generate(terrain, cam, cs);
        m_scene.build(renderer, m_map, baseDir, true);
        m_have = true; m_cx = cx; m_cz = cz; m_rev = terrain.revision(); m_dirty = false; m_since = 0.0f; ++m_gen;
    }
    void draw(Renderer& renderer) const { m_scene.draw(renderer); }

private:
    static double trackSignature(const RailWorld& w) {
        double s = static_cast<double>(w.tracks.size());
        for (const Track& t : w.tracks) s += t.length() * 1.0001;
        return s;
    }
    static uint32_t mix(uint32_t h) { h ^= h >> 16; h *= 0x7feb352dU; h ^= h >> 15; h *= 0x846ca68bU; h ^= h >> 16; return h; }
    struct Rng {
        uint32_t s;
        explicit Rng(uint32_t seed) : s(seed ? seed : 1u) {}
        float next() { s ^= s << 13; s ^= s >> 17; s ^= s << 5; return static_cast<float>(s & 0xFFFFFF) / 16777216.0f; }
    };
    static double distSeg2(double px, double pz, double x0, double z0, double x1, double z1) {
        const double dx = x1 - x0, dz = z1 - z0, l2 = dx * dx + dz * dz;
        double t = l2 > 1e-12 ? ((px - x0) * dx + (pz - z0) * dz) / l2 : 0.0;
        t = std::clamp(t, 0.0, 1.0);
        const double qx = x0 + t * dx - px, qz = z0 + t * dz - pz;
        return qx * qx + qz * qz;
    }

    void generate(const Terrain& terrain, const glm::dvec3& cam, double cs) {
        constexpr size_t kMax = 80000;   // Schutz vor versehentlich riesigen Dichten
        std::vector<MapObject> out;
        const double R = std::max(10.0, static_cast<double>(m_rules.radius));
        const double clear = std::clamp(static_cast<double>(m_rules.trackClearance), 0.0, TrackGrid::kCell - 1.0);
        const int x0 = static_cast<int>(std::floor((cam.x - R) / cs)), x1 = static_cast<int>(std::floor((cam.x + R) / cs));
        const int z0 = static_cast<int>(std::floor((cam.z - R) / cs)), z1 = static_cast<int>(std::floor((cam.z + R) / cs));
        const double areaKm2 = cs * cs / 1.0e6;
        const bool water = terrain.waterOn();
        const double waterY = static_cast<double>(terrain.waterLevel());
        for (int cz = z0; cz <= z1 && out.size() < kMax; ++cz)
            for (int cx = x0; cx <= x1 && out.size() < kMax; ++cx) {
                for (size_t si = 0; si < m_rules.species.size(); ++si) {
                    const Species& sp = m_rules.species[si];
                    Rng rng(mix(m_rules.seed * 2654435761u ^ mix(static_cast<uint32_t>(cx) * 73856093u ^ static_cast<uint32_t>(cz) * 19349663u ^ static_cast<uint32_t>(si) * 83492791u)));
                    const int n = static_cast<int>(std::lround(static_cast<double>(sp.perKm2) * areaKm2));
                    for (int i = 0; i < n && out.size() < kMax; ++i) {
                        // Zufallszahlen immer in derselben Reihenfolge ziehen -> Positionen bleiben stabil, egal was herausgefiltert wird
                        const double x = (cx + rng.next()) * cs, z = (cz + rng.next()) * cs;
                        const float yaw = rng.next() * 360.0f, sc = sp.scaleMin + rng.next() * (sp.scaleMax - sp.scaleMin);
                        if ((x - cam.x) * (x - cam.x) + (z - cam.z) * (z - cam.z) > R * R) continue;
                        double y;
                        if (!terrain.heightAt(x, z, y)) continue;
                        if (y < sp.minHeight || y > sp.maxHeight) continue;
                        if (water && y < waterY + 0.2) continue;
                        double hx0, hx1, hz0, hz1;
                        if (!terrain.heightAt(x - 1.0, z, hx0) || !terrain.heightAt(x + 1.0, z, hx1) || !terrain.heightAt(x, z - 1.0, hz0) || !terrain.heightAt(x, z + 1.0, hz1)) continue;
                        const double slope = std::atan(std::sqrt((hx1 - hx0) * (hx1 - hx0) + (hz1 - hz0) * (hz1 - hz0)) * 0.5) * 180.0 / 3.14159265358979;
                        if (slope < sp.minSlopeDeg || slope > sp.maxSlopeDeg) continue;
                        if (clear > 0.0 && m_grid.nearer(x, z, clear)) continue;
                        if (inTunnel(terrain, x, z)) continue;
                        MapObject o;
                        o.model = sp.model;
                        o.position = glm::dvec3(x, y, z);
                        o.rotation = glm::vec3(0.0f, yaw, 0.0f);
                        o.scale = sc;
                        out.push_back(std::move(o));
                    }
                }
            }
        m_map.objects = std::move(out);
    }
    static bool inTunnel(const Terrain& t, double x, double z) {
        for (const Terrain::Tunnel& tn : t.tunnels()) {
            const double r2 = static_cast<double>(tn.radius + 2.0f) * static_cast<double>(tn.radius + 2.0f);
            for (size_t i = 0; i + 1 < tn.path.size(); ++i)
                if (distSeg2(x, z, tn.path[i].x, tn.path[i].z, tn.path[i + 1].x, tn.path[i + 1].z) <= r2) return true;
        }
        return false;
    }

    Rules m_rules;
    MapData m_map;          // nur als Objektliste fuer die MapScene (wird nie gespeichert)
    MapScene m_scene;
    TrackGrid m_grid;
    double m_trackSig = -1.0;
    uint32_t m_rev = 0;
    int m_cx = 0, m_cz = 0;
    bool m_have = false, m_dirty = true;
    float m_since = 0.0f;
    uint32_t m_gen = 0;
};

}  // namespace veg
