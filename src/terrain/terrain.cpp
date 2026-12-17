#include "terrain/terrain.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>

#include <glm/gtc/matrix_transform.hpp>
#include <nlohmann/json.hpp>

#include "renderer/texture_streamer.h"

namespace fs = std::filesystem;

namespace {

// Abstand (X/Z) vom Punkt zum Rechteck eines Chunks
double rectDist(const ChunkKey& k, double size, const glm::dvec3& c) {
    const double minX = static_cast<double>(k.x) * size, maxX = minX + size;
    const double minZ = static_cast<double>(k.z) * size, maxZ = minZ + size;
    const double dx = std::max({ minX - c.x, 0.0, c.x - maxX });
    const double dz = std::max({ minZ - c.z, 0.0, c.z - maxZ });
    return std::sqrt(dx * dx + dz * dz);
}

constexpr char kMagic[4]    = { 'T', 'R', 'N', '1' };   // nur Hoehen
constexpr char kMagicFit[4] = { 'T', 'R', 'N', '2' };   // Hoehen + Planum-Schicht
constexpr double kMeshBudgetMs = 3.0;                   // Mesh-Aufbau pro Frame (mindestens 2 Chunks)

} // namespace

// ---------------------------------------------------------------------------------------------
void Terrain::configure(float chunkSize, int cellsPerChunk) {
    m_chunkSize = std::max(chunkSize, 16.0f);
    m_res = std::clamp(cellsPerChunk, 8, 250);
    m_farStep = 1;   // groesster Teiler von res, der hoechstens res/8 ist (ca. 8 Zellen je Fern-Chunk)
    for (int d = std::max(m_res / 8, 1); d >= 1; --d) if (m_res % d == 0) { m_farStep = d; break; }
    for (auto& kv : m_far) kv.second.meshDirty = true;
}

void Terrain::open(const std::string& terrainDir) {
    for (auto& kv : m_chunks)
        if (kv.second.hasMesh) m_freeMeshes.push_back(kv.second.meshId);
    m_chunks.clear();
    m_missing.clear();
    m_photo.clear();        // Kachel-Texturen anderer Map-Ordner nicht weiterverwenden (der Streamer gibt sie nach LRU frei)
    m_noChunkTex.clear();
    for (auto& kv : m_far) if (kv.second.hasMesh) m_freeFarMeshes.push_back(kv.second.meshId);
    m_far.clear();
    m_farPending = false;
    m_dir = terrainDir;
    scanDisk();
    loadTunnels();
    m_streamReady = false;
    m_streamPending = false;
    ++m_rev;
    loadConfig();
}

// <terrainDir>/terrain.cfg: Zeilen "texture=<pfad>" und "tile=<meter>"
void Terrain::loadConfig() {
    m_texPath.clear();
    m_tileMeters = 8.0f;
    m_useChunkTex = true;
    m_farRadius = 3000.0f;
    m_waterOn = false;
    m_waterLevel = 0.0f;
    m_texDirty = true;
    m_cfgDirty = false;
    std::ifstream f(fs::path(m_dir) / "terrain.cfg");
    std::string line;
    while (f && std::getline(f, line)) {
        while (!line.empty() && (line.back() == '\r' || line.back() == '\n')) line.pop_back();
        const size_t eq = line.find('=');
        if (eq == std::string::npos) continue;
        const std::string key = line.substr(0, eq), val = line.substr(eq + 1);
        if (key == "texture") m_texPath = val;
        else if (key == "photo") m_useChunkTex = (val != "0");
        else if (key == "far") { const float r = std::strtof(val.c_str(), nullptr); m_farRadius = std::clamp(r, 0.0f, 50000.0f); }
        else if (key == "water") m_waterOn = (val != "0");
        else if (key == "waterlevel") m_waterLevel = std::strtof(val.c_str(), nullptr);
        else if (key == "tile") { const float t = std::strtof(val.c_str(), nullptr); if (t > 0.0f) m_tileMeters = std::clamp(t, 0.5f, 256.0f); }
    }
    for (auto& kv : m_chunks) kv.second.meshDirty = true;
}

bool Terrain::writeConfig(const std::string& dir) const {
    std::error_code ec;
    fs::create_directories(dir, ec);
    std::ofstream f(fs::path(dir) / "terrain.cfg", std::ios::trunc);
    if (!f) { std::cerr << "Gelaende: kann terrain.cfg nicht schreiben in " << dir << std::endl; return false; }
    f << "texture=" << m_texPath << "\ntile=" << m_tileMeters << "\nphoto=" << (m_useChunkTex ? 1 : 0)
      << "\nfar=" << m_farRadius << "\nwater=" << (m_waterOn ? 1 : 0) << "\nwaterlevel=" << m_waterLevel << "\n";
    return static_cast<bool>(f);
}

void Terrain::setGroundTexture(const std::string& path, float tileMeters) {
    const float tile = std::clamp(tileMeters, 0.5f, 256.0f);
    if (path == m_texPath && tile == m_tileMeters) return;
    m_texPath = path;
    m_tileMeters = tile;
    m_texDirty = true;
    m_cfgDirty = true;
    for (auto& kv : m_chunks) kv.second.meshDirty = true;   // UV-Skalierung geaendert
}

Terrain::Chunk* Terrain::find(const ChunkKey& k) {
    const auto it = m_chunks.find(k);
    return it == m_chunks.end() ? nullptr : &it->second;
}
const Terrain::Chunk* Terrain::find(const ChunkKey& k) const {
    const auto it = m_chunks.find(k);
    return it == m_chunks.end() ? nullptr : &it->second;
}

Terrain::Chunk& Terrain::getOrCreate(const ChunkKey& k) {
    auto it = m_chunks.find(k);
    // FIX: Gibt es den Chunk schon auf der Platte (nur gerade nicht geladen, z.B. am Rand des Streaming-Radius),
    // MUSS er von dort geladen werden. Sonst wird ein flacher Chunk angelegt, der spaeter die Datei ueberschreibt
    // (passiert beim Malen an Chunk-Raendern und bei createAround()).
    if (it == m_chunks.end() && !m_dir.empty() && loadChunkFile(k)) it = m_chunks.find(k);
    if (it == m_chunks.end()) {
        it = m_chunks.emplace(k, Chunk()).first;
        it->second.h.assign(static_cast<size_t>(m_res + 1) * (m_res + 1), 0.0f);
        m_missing.erase(k);
    }
    return it->second;
}

// ---------------------------------------------------------------------------------------------
// Abfragen
// ---------------------------------------------------------------------------------------------
bool Terrain::vertexHeight(int gx, int gz, float& out) const {
    const int cx = floorDiv(gx, m_res), cz = floorDiv(gz, m_res);
    const Chunk* c = find(ChunkKey{ cx, cz });
    if (!c) return false;
    out = c->h[static_cast<size_t>(gz - cz * m_res) * (m_res + 1) + (gx - cx * m_res)];
    return true;
}

bool Terrain::heightAt(double x, double z, double& y) const {
    const double cs = m_chunkSize;
    const int cx = static_cast<int>(std::floor(x / cs)), cz = static_cast<int>(std::floor(z / cs));
    const Chunk* c = find(ChunkKey{ cx, cz });
    if (!c) return false;

    const double cell = cellSize();
    const double u = (x - cx * cs) / cell, v = (z - cz * cs) / cell;
    const int i = std::clamp(static_cast<int>(std::floor(u)), 0, m_res - 1);
    const int j = std::clamp(static_cast<int>(std::floor(v)), 0, m_res - 1);
    const double fx = u - i, fz = v - j;
    const size_t w = static_cast<size_t>(m_res) + 1;
    const double h00 = c->h[j * w + i], h10 = c->h[j * w + i + 1];
    const double h01 = c->h[(j + 1) * w + i], h11 = c->h[(j + 1) * w + i + 1];
    y = glm::mix(glm::mix(h00, h10, fx), glm::mix(h01, h11, fx), fz);
    return true;
}

bool Terrain::raycast(const glm::dvec3& origin, const glm::dvec3& dir, double maxDist, glm::dvec3& hit) const {
    if (m_chunks.empty()) return false;
    const double step = std::max(1.0, static_cast<double>(cellSize()) * 0.5);
    double prevT = 0.0;
    bool prevAbove = false, havePrev = false;
    for (double t = 0.0; t <= maxDist; t += step) {
        const glm::dvec3 p = origin + dir * t;
        double y;
        if (!heightAt(p.x, p.z, y)) { havePrev = false; continue; }
        const bool above = p.y > y;
        if (havePrev && prevAbove && !above) {
            double lo = prevT, hi = t;   // Treffer zwischen lo (ueber dem Boden) und hi (darunter): eingrenzen
            for (int it = 0; it < 12; ++it) {
                const double mid = (lo + hi) * 0.5;
                const glm::dvec3 q = origin + dir * mid;
                double qy;
                if (heightAt(q.x, q.z, qy) && q.y <= qy) hi = mid; else lo = mid;
            }
            hit = origin + dir * hi;
            double hy;
            if (heightAt(hit.x, hit.z, hy)) hit.y = hy;
            return true;
        }
        prevT = t;
        prevAbove = above;
        havePrev = true;
    }
    return false;
}

// ---------------------------------------------------------------------------------------------
// Bearbeiten
// ---------------------------------------------------------------------------------------------
void Terrain::markNeighborsDirty(const ChunkKey& k) {
    for (int dz = -1; dz <= 1; ++dz)
        for (int dx = -1; dx <= 1; ++dx)
            if (Chunk* c = find(ChunkKey{ k.x + dx, k.z + dz })) c->meshDirty = true;
}

// Schreibt die Hoehe in alle Chunks, die diesen Vertex enthalten (Randvertices liegen in bis zu 4 Chunks)
std::vector<float> Terrain::snapOf(const Chunk& c) {
    std::vector<float> s = c.h;
    if (!c.fit.empty()) s.insert(s.end(), c.fit.begin(), c.fit.end());   // Groesse 2n = Hoehen + Planum-Schicht
    return s;
}

void Terrain::setVertex(int gx, int gz, float v, HeightSnapshot* stroke, float fitDelta, bool resetFit) {
    const int cx = floorDiv(gx, m_res), cz = floorDiv(gz, m_res);
    const int lx = gx - cx * m_res, lz = gz - cz * m_res;
    const size_t w = static_cast<size_t>(m_res) + 1;
    for (int ax = 0; ax < (lx == 0 ? 2 : 1); ++ax) {
        for (int az = 0; az < (lz == 0 ? 2 : 1); ++az) {
            const ChunkKey k{ cx - ax, cz - az };
            Chunk& c = getOrCreate(k);
            if (stroke && stroke->find(k) == stroke->end()) stroke->emplace(k, snapOf(c));   // Zustand VOR der ersten Aenderung
            const size_t vi = static_cast<size_t>(az ? m_res : lz) * w + (ax ? m_res : lx);
            c.h[vi] = v;
            if (fitDelta != 0.0f || (resetFit && !c.fit.empty())) {
                if (c.fit.empty()) c.fit.assign(c.h.size(), 0.0f);
                c.fit[vi] = resetFit ? 0.0f : c.fit[vi] + fitDelta;
            }
            c.dirty = true;
            c.meshDirty = true;
        }
    }
}

void Terrain::paint(const glm::dvec3& center, double radius, double strength, BrushMode mode, double target, double dt,
                    HeightSnapshot* stroke) {
    if (radius <= 0.0) return;
    const double cell = cellSize();
    const int gx0 = static_cast<int>(std::floor((center.x - radius) / cell)), gx1 = static_cast<int>(std::ceil((center.x + radius) / cell));
    const int gz0 = static_cast<int>(std::floor((center.z - radius) / cell)), gz1 = static_cast<int>(std::ceil((center.z + radius) / cell));

    struct V { int gx, gz; float h; };
    std::vector<V> out;
    for (int gz = gz0; gz <= gz1; ++gz) {
        for (int gx = gx0; gx <= gx1; ++gx) {
            const double dx = gx * cell - center.x, dz = gz * cell - center.z;
            const double d = std::sqrt(dx * dx + dz * dz);
            if (d > radius) continue;

            float cur = 0.0f;
            vertexHeight(gx, gz, cur);
            const double t = 1.0 - d / radius;
            const double w = t * t * (3.0 - 2.0 * t);   // weicher Rand
            double nh = cur;
            switch (mode) {
            case BrushMode::Raise: nh = cur + strength * w * dt; break;
            case BrushMode::Lower: nh = cur - strength * w * dt; break;
            case BrushMode::Smooth: {
                float a = cur, b = cur, c = cur, e = cur;
                vertexHeight(gx - 1, gz, a); vertexHeight(gx + 1, gz, b);
                vertexHeight(gx, gz - 1, c); vertexHeight(gx, gz + 1, e);
                const double avg = (static_cast<double>(a) + b + c + e) * 0.25;
                nh = cur + (avg - cur) * std::clamp(strength * w * dt, 0.0, 1.0);
                break;
            }
            case BrushMode::Flatten:
                nh = cur + (target - cur) * std::clamp(strength * w * dt, 0.0, 1.0);
                break;
            }
            out.push_back(V{ gx, gz, static_cast<float>(nh) });
        }
    }
    for (const V& v : out) setVertex(v.gx, v.gz, v.h, stroke);

    // Normalen am Chunk-Rand haengen von den Nachbarn ab
    const double cs = m_chunkSize;
    for (int cz = static_cast<int>(std::floor((center.z - radius) / cs)); cz <= static_cast<int>(std::floor((center.z + radius) / cs)); ++cz)
        for (int cx = static_cast<int>(std::floor((center.x - radius) / cs)); cx <= static_cast<int>(std::floor((center.x + radius) / cs)); ++cx)
            markNeighborsDirty(ChunkKey{ cx, cz });
}

size_t Terrain::fitToPath(const std::vector<glm::dvec3>& path, const TrackFit& fit, HeightSnapshot* stroke) {
    if (path.size() < 2) return 0;
    const double cell  = cellSize();
    const double flat  = std::max(0.5, static_cast<double>(fit.flatHalfWidth));
    const double reach = std::max(flat, static_cast<double>(fit.maxReach));
    const double slope = std::max(0.05, static_cast<double>(fit.slope));
    const double depth = static_cast<double>(fit.depth);

    // 1) fuer jeden Gelaendepunkt in Reichweite: Abstand zur Gleisachse und Planumshoehe an der naechsten Stelle
    struct Best { int gx, gz; float d, hp; };
    std::unordered_map<int64_t, Best> best;
    best.reserve(path.size() * 8);
    for (size_t i = 0; i + 1 < path.size(); ++i) {
        const glm::dvec3& p0 = path[i];
        const glm::dvec3& p1 = path[i + 1];
        const double dx = p1.x - p0.x, dz = p1.z - p0.z;
        const double l2 = dx * dx + dz * dz;
        const int gx0 = static_cast<int>(std::floor((std::min(p0.x, p1.x) - reach) / cell));
        const int gx1 = static_cast<int>(std::ceil((std::max(p0.x, p1.x) + reach) / cell));
        const int gz0 = static_cast<int>(std::floor((std::min(p0.z, p1.z) - reach) / cell));
        const int gz1 = static_cast<int>(std::ceil((std::max(p0.z, p1.z) + reach) / cell));
        for (int gz = gz0; gz <= gz1; ++gz) {
            for (int gx = gx0; gx <= gx1; ++gx) {
                const double vx = gx * cell, vz = gz * cell;
                const double t = l2 > 1e-12 ? std::clamp(((vx - p0.x) * dx + (vz - p0.z) * dz) / l2, 0.0, 1.0) : 0.0;
                const double dist = std::hypot(vx - (p0.x + dx * t), vz - (p0.z + dz * t));
                if (dist > reach) continue;
                const float hp = static_cast<float>(p0.y + (p1.y - p0.y) * t - depth);
                const int64_t key = (static_cast<int64_t>(gx) << 32) ^ static_cast<uint32_t>(gz);
                auto it = best.find(key);
                if (it == best.end()) best.emplace(key, Best{ gx, gz, static_cast<float>(dist), hp });
                else if (dist < it->second.d) it->second = Best{ gx, gz, static_cast<float>(dist), hp };
            }
        }
    }

    // 2) Hoehen setzen: Planum, dann Boeschung nach oben (Einschnitt) bzw. nach unten (Damm), nie ueber/unter das Gelaende hinaus
    size_t changed = 0;
    std::unordered_set<ChunkKey, ChunkKeyHash> touched;
    for (const auto& kv : best) {
        const Best& b = kv.second;
        float h0;
        if (!vertexHeight(b.gx, b.gz, h0)) {
            getOrCreate(ChunkKey{ floorDiv(b.gx, m_res), floorDiv(b.gz, m_res) });   // laedt von der Platte oder legt flach an
            if (!vertexHeight(b.gx, b.gz, h0)) continue;
        }
        const double ex = std::max(0.0, static_cast<double>(b.d) - flat);
        const float nh = h0 >= b.hp ? static_cast<float>(std::min(static_cast<double>(h0), b.hp + ex * slope))
                                    : static_cast<float>(std::max(static_cast<double>(h0), b.hp - ex * slope));
        if (std::abs(nh - h0) <= 1e-3f) continue;
        setVertex(b.gx, b.gz, nh, stroke, nh - h0);   // Planum-Schicht merkt sich die Aenderung
        touched.insert(ChunkKey{ floorDiv(b.gx, m_res), floorDiv(b.gz, m_res) });
        ++changed;
    }
    for (const ChunkKey& k : touched) markNeighborsDirty(k);   // Normalen am Chunk-Rand haengen von den Nachbarn ab
    return changed;
}

size_t Terrain::clearFit(HeightSnapshot* stroke) {
    // Chunks auf der Platte, die eine Planum-Schicht haben und gerade nicht geladen sind, nachladen (sonst blieben sie stehen)
    std::error_code ec;
    if (!m_dir.empty() && fs::is_directory(m_dir, ec)) {
        std::vector<ChunkKey> need;
        for (const auto& en : fs::directory_iterator(m_dir, ec)) {
            if (!en.is_regular_file() || en.path().extension() != ".bin") continue;
            int x = 0, z = 0;
            if (std::sscanf(en.path().stem().string().c_str(), "%d_%d", &x, &z) != 2) continue;
            const ChunkKey k{ x, z };
            if (m_chunks.find(k) != m_chunks.end()) continue;
            char magic[4] = {};
            std::ifstream f(en.path(), std::ios::binary);
            if (f.read(magic, 4) && std::memcmp(magic, kMagicFit, 4) == 0) need.push_back(k);
        }
        for (const ChunkKey& k : need) loadChunkFile(k);
    }

    size_t changed = 0;
    std::vector<ChunkKey> touched;
    for (auto& kv : m_chunks) {
        Chunk& c = kv.second;
        if (c.fit.empty()) continue;
        if (stroke && stroke->find(kv.first) == stroke->end()) stroke->emplace(kv.first, snapOf(c));
        for (size_t i = 0; i < c.fit.size() && i < c.h.size(); ++i) {
            if (c.fit[i] == 0.0f) continue;
            c.h[i] -= c.fit[i];
            ++changed;
        }
        c.fit.clear();
        c.fit.shrink_to_fit();
        c.dirty = true;
        c.meshDirty = true;
        touched.push_back(kv.first);
    }
    for (const ChunkKey& k : touched) markNeighborsDirty(k);
    if (!touched.empty()) ++m_rev;
    return changed;
}

size_t Terrain::importChunkEstimate(const HeightGrid& g, const HeightImport& imp) const {
    if (!g.valid()) return 0;
    const double cell = std::max(g.cell, 0.01) * std::max(imp.hScale, 0.01);
    const double W = (g.w - 1) * cell, D = (g.h - 1) * cell;
    const double cs = m_chunkSize;
    const size_t nx = static_cast<size_t>(std::ceil(W / cs)) + 1, nz = static_cast<size_t>(std::ceil(D / cs)) + 1;
    return nx * nz;
}

size_t Terrain::importGrid(const HeightGrid& g, const HeightImport& imp, HeightSnapshot* stroke, std::string* info) {
    if (!g.valid()) { if (info) *info = "Hoehenkarte ist leer oder zu klein."; return 0; }

    float lo = 1.0e30f, hi = -1.0e30f;
    size_t nValid = 0;
    for (float v : g.z) {
        if (!std::isfinite(v)) continue;
        lo = std::min(lo, v);
        hi = std::max(hi, v);
        ++nValid;
    }
    if (nValid == 0) { if (info) *info = "Hoehenkarte enthaelt keine gueltigen Werte."; return 0; }

    const double cell = std::max(g.cell, 0.01) * std::max(imp.hScale, 0.01);
    const double W = (g.w - 1) * cell, D = (g.h - 1) * cell;
    const double minX = imp.centerX - W * 0.5, minZ = imp.centerZ - D * 0.5;
    const double ref = imp.useRefHeight ? imp.refHeight : (imp.normalize ? static_cast<double>(lo) : 0.0);
    const double vs = imp.vScale, base = imp.baseHeight;
    const double cs = cellSize();

    auto sample = [&](int ix, int iy) {
        const float v = g.z[static_cast<size_t>(iy) * g.w + ix];
        return static_cast<double>(std::isfinite(v) ? v : lo);   // Luecken = tiefster Punkt
    };

    const int gx0 = static_cast<int>(std::floor(minX / cs)), gx1 = static_cast<int>(std::ceil((minX + W) / cs));
    const int gz0 = static_cast<int>(std::floor(minZ / cs)), gz1 = static_cast<int>(std::ceil((minZ + D) / cs));
    size_t count = 0;
    for (int gz = gz0; gz <= gz1; ++gz) {
        const double z = gz * cs;
        const double rz = z - minZ;
        if (rz < -1e-6 || rz > D + 1e-6) continue;
        const double fy = (imp.northIsMinusZ ? rz : D - rz) / cell;
        const int iy = std::clamp(static_cast<int>(std::floor(fy)), 0, g.h - 2);
        const double ty = std::clamp(fy - iy, 0.0, 1.0);
        for (int gx = gx0; gx <= gx1; ++gx) {
            const double x = gx * cs;
            const double rx = x - minX;
            if (rx < -1e-6 || rx > W + 1e-6) continue;
            const double fx = rx / cell;
            const int ix = std::clamp(static_cast<int>(std::floor(fx)), 0, g.w - 2);
            const double tx = std::clamp(fx - ix, 0.0, 1.0);
            const double v = glm::mix(glm::mix(sample(ix, iy), sample(ix + 1, iy), tx),
                                      glm::mix(sample(ix, iy + 1), sample(ix + 1, iy + 1), tx), ty);
            double h = (v - ref) * vs + base;
            if (imp.edgeBlend > 0.5) {   // zum Rand hin in das vorhandene Gelaende uebergehen
                const double dEdge = std::min({ rx, W - rx, rz, D - rz });
                if (dEdge < imp.edgeBlend) {
                    float h0 = 0.0f;
                    if (!vertexHeight(gx, gz, h0)) {
                        getOrCreate(ChunkKey{ floorDiv(gx, m_res), floorDiv(gz, m_res) });
                        if (!vertexHeight(gx, gz, h0)) h0 = 0.0f;
                    }
                    const double t = std::clamp(dEdge / imp.edgeBlend, 0.0, 1.0);
                    const double s = t * t * (3.0 - 2.0 * t);
                    h = glm::mix(static_cast<double>(h0), h, s);
                }
            }
            setVertex(gx, gz, static_cast<float>(h), stroke, 0.0f, true);   // neues Basis-Gelaende: alte Planum-Schicht ungueltig
            ++count;
        }
    }
    // Normalen am Chunk-Rand haengen von den Nachbarn ab
    const int cx0 = floorDiv(gx0, m_res) - 1, cx1 = floorDiv(gx1, m_res) + 1;
    const int cz0 = floorDiv(gz0, m_res) - 1, cz1 = floorDiv(gz1, m_res) + 1;
    for (int cz = cz0; cz <= cz1; ++cz)
        for (int cx = cx0; cx <= cx1; ++cx)
            if (Chunk* c = find(ChunkKey{ cx, cz })) c->meshDirty = true;
    ++m_rev;

    if (info) {
        char buf[256];
        std::snprintf(buf, sizeof(buf), "%d x %d Datenpunkte, %.1f x %.1f km, Hoehe %.0f bis %.0f m -> im Spiel %.0f bis %.0f m; %zu Gelaendepunkte gesetzt.",
                      g.w, g.h, W / 1000.0, D / 1000.0, static_cast<double>(lo), static_cast<double>(hi),
                      (static_cast<double>(lo) - ref) * vs + base, (static_cast<double>(hi) - ref) * vs + base, count);
        *info = buf;
    }
    return count;
}

void Terrain::createAround(const glm::dvec3& center, double radius, HeightSnapshot* stroke) {
    const double cs = m_chunkSize;
    for (int cz = static_cast<int>(std::floor((center.z - radius) / cs)); cz <= static_cast<int>(std::floor((center.z + radius) / cs)); ++cz) {
        for (int cx = static_cast<int>(std::floor((center.x - radius) / cs)); cx <= static_cast<int>(std::floor((center.x + radius) / cs)); ++cx) {
            const ChunkKey k{ cx, cz };
            if (find(k)) continue;
            Chunk& c = getOrCreate(k);
            if (stroke) stroke->emplace(k, snapOf(c));
            c.dirty = true;
            c.meshDirty = true;
            markNeighborsDirty(k);
        }
    }
}

void Terrain::applyHeights(const HeightSnapshot& snap) {
    for (const auto& kv : snap) {
        Chunk& c = getOrCreate(kv.first);
        const size_t n = c.h.size();
        if (kv.second.size() == n) { c.h = kv.second; c.fit.clear(); }
        else if (kv.second.size() == 2 * n) {   // Hoehen + Planum-Schicht
            c.h.assign(kv.second.begin(), kv.second.begin() + static_cast<std::ptrdiff_t>(n));
            c.fit.assign(kv.second.begin() + static_cast<std::ptrdiff_t>(n), kv.second.end());
        }
        c.dirty = true;
        c.meshDirty = true;
        markNeighborsDirty(kv.first);
    }
}

HeightSnapshot Terrain::snapshotOf(const HeightSnapshot& keysFrom) const {
    HeightSnapshot out;
    for (const auto& kv : keysFrom)
        if (const Chunk* c = find(kv.first)) out.emplace(kv.first, snapOf(*c));
    return out;
}

// ---------------------------------------------------------------------------------------------
// Dateien
// ---------------------------------------------------------------------------------------------
static fs::path chunkFile(const std::string& dir, const ChunkKey& k) {
    return fs::path(dir) / (std::to_string(k.x) + "_" + std::to_string(k.z) + ".bin");
}

bool Terrain::buildOverview(double wantedCell, TerrainOverview& out) const {
    out = TerrainOverview();
    // Chunk-Schluessel: geladene und auf der Platte vorhandene
    std::unordered_set<ChunkKey, ChunkKeyHash> keys;
    for (const auto& kv : m_chunks) keys.insert(kv.first);
    std::error_code ec;
    if (!m_dir.empty() && fs::is_directory(m_dir, ec)) {
        for (const auto& en : fs::directory_iterator(m_dir, ec)) {
            if (!en.is_regular_file() || en.path().extension() != ".bin") continue;
            int x = 0, z = 0;
            if (std::sscanf(en.path().stem().string().c_str(), "%d_%d", &x, &z) == 2) keys.insert(ChunkKey{ x, z });
        }
    }
    if (keys.empty()) return false;

    // Schrittweite: Zweierpotenz, die die Aufloesung teilt
    int s = 1;
    const double base = cellSize();
    while (s * 2 <= m_res && base * (s * 2) <= wantedCell) s *= 2;
    const int per = m_res / s;   // Zellen je Chunk-Kante

    int minCx = 1 << 30, maxCx = -(1 << 30), minCz = 1 << 30, maxCz = -(1 << 30);
    for (const ChunkKey& k : keys) { minCx = std::min(minCx, k.x); maxCx = std::max(maxCx, k.x); minCz = std::min(minCz, k.z); maxCz = std::max(maxCz, k.z); }
    const long long W = static_cast<long long>(maxCx - minCx + 1) * per, H = static_cast<long long>(maxCz - minCz + 1) * per;
    if (W > 8000 || H > 8000 || W * H > 40000000LL) return false;   // zu gross: groeberen Wert waehlen

    out.w = static_cast<int>(W);
    out.h = static_cast<int>(H);
    out.cell = base * s;
    out.x0 = static_cast<double>(minCx) * m_chunkSize;
    out.z0 = static_cast<double>(minCz) * m_chunkSize;
    out.z.assign(static_cast<size_t>(W) * static_cast<size_t>(H), std::numeric_limits<float>::quiet_NaN());

    float lo = 1.0e30f, hi = -1.0e30f;
    std::vector<float> tmp;
    for (const ChunkKey& k : keys) {
        const std::vector<float>* hp = nullptr;
        const auto it = m_chunks.find(k);
        if (it != m_chunks.end()) {
            hp = &it->second.h;
        } else {
            std::ifstream f(chunkFile(m_dir, k), std::ios::binary);
            char magic[4];
            int32_t res = 0;
            if (!f || !f.read(magic, 4) || !f.read(reinterpret_cast<char*>(&res), sizeof(res)) || (std::memcmp(magic, kMagic, 4) != 0 && std::memcmp(magic, kMagicFit, 4) != 0) || res != m_res) continue;
            tmp.resize(static_cast<size_t>(m_res + 1) * (m_res + 1));
            if (!f.read(reinterpret_cast<char*>(tmp.data()), static_cast<std::streamsize>(tmp.size() * sizeof(float)))) continue;
            hp = &tmp;
        }
        if (hp->size() != static_cast<size_t>(m_res + 1) * (m_res + 1)) continue;
        for (int j = 0; j < per; ++j)
            for (int i = 0; i < per; ++i) {
                const float v = (*hp)[static_cast<size_t>(j * s) * (m_res + 1) + static_cast<size_t>(i * s)];
                if (!std::isfinite(v)) continue;
                const long long gx = static_cast<long long>(k.x - minCx) * per + i, gz = static_cast<long long>(k.z - minCz) * per + j;
                out.z[static_cast<size_t>(gz) * static_cast<size_t>(W) + static_cast<size_t>(gx)] = v;
                lo = std::min(lo, v);
                hi = std::max(hi, v);
            }
    }
    if (lo > hi) return false;
    out.minH = lo;
    out.maxH = hi;
    out.valid = true;
    return true;
}

bool Terrain::loadChunkFile(const ChunkKey& k) {
    std::ifstream f(chunkFile(m_dir, k), std::ios::binary);
    if (!f) return false;

    char magic[4];
    int32_t res = 0;
    f.read(magic, 4);
    f.read(reinterpret_cast<char*>(&res), sizeof(res));
    const bool withFit = f && std::memcmp(magic, kMagicFit, 4) == 0;
    if (!f || (std::memcmp(magic, kMagic, 4) != 0 && !withFit) || res != m_res) {
        std::cerr << "Gelaende: Chunk " << k.x << "_" << k.z << " hat ein unbekanntes Format und wird ignoriert." << std::endl;
        return false;
    }
    std::vector<float> h(static_cast<size_t>(m_res + 1) * (m_res + 1));
    f.read(reinterpret_cast<char*>(h.data()), static_cast<std::streamsize>(h.size() * sizeof(float)));
    if (!f) {
        std::cerr << "Gelaende: Chunk " << k.x << "_" << k.z << " ist abgeschnitten und wird ignoriert." << std::endl;
        return false;
    }
    for (float v : h) if (!std::isfinite(v)) return false;
    std::vector<float> fit;
    if (withFit) {
        fit.resize(h.size());
        f.read(reinterpret_cast<char*>(fit.data()), static_cast<std::streamsize>(fit.size() * sizeof(float)));
        if (!f) { std::cerr << "Gelaende: Planum-Schicht von Chunk " << k.x << "_" << k.z << " ist abgeschnitten, Chunk wird ignoriert." << std::endl; return false; }
        for (float v : fit) if (!std::isfinite(v)) return false;
    }

    Chunk c;
    c.h = std::move(h);
    c.fit = std::move(fit);
    m_chunks.emplace(k, std::move(c));
    return true;
}

bool Terrain::writeChunkFile(const ChunkKey& k, const Chunk& c, const std::string& dir) const {
    std::error_code ec;
    fs::create_directories(dir, ec);
    const fs::path p = chunkFile(dir, k);
    fs::path tmp = p;
    tmp += ".tmp";
    {
        std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
        if (!f) { std::cerr << "Gelaende: kann nicht schreiben: " << tmp.string() << std::endl; return false; }
        const int32_t res = m_res;
        const bool withFit = c.fit.size() == c.h.size() && !c.fit.empty();
        f.write(withFit ? kMagicFit : kMagic, 4);
        f.write(reinterpret_cast<const char*>(&res), sizeof(res));
        f.write(reinterpret_cast<const char*>(c.h.data()), static_cast<std::streamsize>(c.h.size() * sizeof(float)));
        if (withFit) f.write(reinterpret_cast<const char*>(c.fit.data()), static_cast<std::streamsize>(c.fit.size() * sizeof(float)));
        f.flush();
        if (!f) { f.close(); fs::remove(tmp, ec); return false; }
    }
    fs::rename(tmp, p, ec);
    if (ec) { fs::remove(tmp, ec); return false; }
    return true;
}

bool Terrain::save(const std::string& terrainDir) {
    const bool force = (terrainDir != m_dir);
    bool ok = true;
    for (auto& kv : m_chunks) {
        if (!force && !kv.second.dirty) continue;
        if (writeChunkFile(kv.first, kv.second, terrainDir)) { kv.second.dirty = false; if (!force) m_diskKeys.insert(kv.first); }
        else ok = false;
    }
    if (ok && (m_tunDirty || force)) { if (writeTunnels(terrainDir)) m_tunDirty = false; else ok = false; }
    if (ok && (m_cfgDirty || force)) {
        if (writeConfig(terrainDir)) m_cfgDirty = false; else ok = false;
    }
    if (ok) {
        const bool dirChanged = (m_dir != terrainDir);
        if (dirChanged) m_missing.clear();
        m_dir = terrainDir;
        if (dirChanged) scanDisk();
    }
    return ok;
}

bool Terrain::anyDirty() const {
    if (m_cfgDirty || m_tunDirty) return true;
    for (const auto& kv : m_chunks) if (kv.second.dirty) return true;
    return false;
}

// ---------------------------------------------------------------------------------------------
// Streaming
// ---------------------------------------------------------------------------------------------
bool Terrain::stream(const glm::dvec3& center, float loadRadius, float unloadRadius, bool immediate) {
    if (m_dir.empty()) return false;
    const double cs = m_chunkSize;
    const ChunkKey cam{ static_cast<int>(std::floor(center.x / cs)), static_cast<int>(std::floor(center.z / cs)) };
    if (!immediate && m_streamReady && !m_streamPending && !m_farPending && cam == m_lastCam) return false;
    m_streamReady = true;
    m_lastCam = cam;

    const double R = std::max(static_cast<double>(loadRadius), 1.0);
    const double U = std::max(static_cast<double>(unloadRadius), R + 1.0);
    bool changed = false;

    // Entladen (geaenderte vorher speichern; klappt das nicht, bleibt der Chunk)
    std::vector<ChunkKey> drop;
    for (const auto& kv : m_chunks)
        if (rectDist(kv.first, cs, center) > U) drop.push_back(kv.first);
    for (const ChunkKey& k : drop) {
        Chunk& c = m_chunks[k];
        if (c.dirty && !writeChunkFile(k, c, m_dir)) continue;
        m_diskKeys.insert(k);   // jetzt gibt es die Datei sicher (Kandidat fuer die Fernsicht)
        if (c.hasMesh) m_freeMeshes.push_back(c.meshId);
        m_chunks.erase(k);
        changed = true;
    }

    // Laden: nur Chunks, zu denen es eine Datei gibt
    const int x0 = static_cast<int>(std::floor((center.x - R) / cs)), x1 = static_cast<int>(std::floor((center.x + R) / cs));
    const int z0 = static_cast<int>(std::floor((center.z - R) / cs)), z1 = static_cast<int>(std::floor((center.z + R) / cs));
    std::vector<std::pair<double, ChunkKey>> want;
    for (int z = z0; z <= z1; ++z)
        for (int x = x0; x <= x1; ++x) {
            const ChunkKey k{ x, z };
            if (m_chunks.find(k) != m_chunks.end() || m_missing.count(k)) continue;
            const double d = rectDist(k, cs, center);
            if (d <= R) want.emplace_back(d, k);
        }
    std::sort(want.begin(), want.end(), [](const auto& a, const auto& b) { return a.first < b.first; });

    int budget = immediate ? 1000000 : 3;
    size_t i = 0;
    for (; i < want.size() && budget > 0; ++i) {
        if (loadChunkFile(want[i].second)) {
            markNeighborsDirty(want[i].second);
            --budget;
            changed = true;
        } else {
            m_missing.insert(want[i].second);   // keine Datei -> beim naechsten Chunk-Wechsel nicht erneut oeffnen
        }
    }
    m_streamPending = i < want.size();
    streamFar(center, immediate);
    if (changed) ++m_rev;
    return changed;
}

// ---------------------------------------------------------------------------------------------
// Mesh / Zeichnen
// ---------------------------------------------------------------------------------------------
// Breite und Hoehe einer PNG-Datei aus dem Kopf lesen (ohne zu dekodieren)
static bool pngSize(const std::string& path, int& w, int& h) {
    std::ifstream f(path, std::ios::binary);
    unsigned char b[24];
    if (!f.read(reinterpret_cast<char*>(b), 24)) return false;
    static const unsigned char sig[8] = { 0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A };
    for (int i = 0; i < 8; ++i) if (b[i] != sig[i]) return false;
    if (b[12] != 'I' || b[13] != 'H' || b[14] != 'D' || b[15] != 'R') return false;
    w = static_cast<int>((b[16] << 24) | (b[17] << 16) | (b[18] << 8) | b[19]);
    h = static_cast<int>((b[20] << 24) | (b[21] << 16) | (b[22] << 8) | b[23]);
    return w > 0 && h > 0 && w <= 16384 && h <= 16384;
}

// ---------------------------------------------------------------------------------------------
// Fern-Gelaende, Wasser, Tunnel
// ---------------------------------------------------------------------------------------------
bool Terrain::coversWorld(double x, double z) const {
    const ChunkKey k{ static_cast<int>(std::floor(x / m_chunkSize)), static_cast<int>(std::floor(z / m_chunkSize)) };
    return m_chunks.count(k) != 0 || m_diskKeys.count(k) != 0;
}

bool Terrain::hasFitLayer() const {
    for (const auto& kv : m_chunks) if (!kv.second.fit.empty()) return true;
    return false;
}

void Terrain::scanDisk() {
    m_diskKeys.clear();
    if (m_dir.empty()) return;
    std::error_code ec;
    if (!fs::is_directory(m_dir, ec)) return;
    for (const auto& en : fs::directory_iterator(m_dir, ec)) {
        if (!en.is_regular_file() || en.path().extension() != ".bin") continue;
        int x = 0, z = 0;
        if (std::sscanf(en.path().stem().string().c_str(), "%d_%d", &x, &z) == 2) m_diskKeys.insert(ChunkKey{ x, z });
    }
}

void Terrain::setFarRadius(float meters) {
    const float r = std::clamp(meters, 0.0f, 50000.0f);
    if (r == m_farRadius) return;
    m_farRadius = r;
    m_cfgDirty = true;
    m_streamReady = false;   // beim naechsten stream() neu bestimmen
}

void Terrain::setWater(bool on, float level) {
    if (on == m_waterOn && level == m_waterLevel) return;
    m_waterOn = on;
    m_waterLevel = level;
    m_cfgDirty = true;
    ++m_rev;
}

void Terrain::rebuildTunSegs() {
    m_tunSegs.clear();
    for (const Tunnel& t : m_tunnels)
        for (size_t i = 0; i + 1 < t.path.size(); ++i)
            m_tunSegs.push_back(TunSeg{ t.path[i].x, t.path[i].z, t.path[i + 1].x, t.path[i + 1].z, static_cast<double>(std::max(t.radius, 0.5f)) });
}

void Terrain::setTunnels(std::vector<Tunnel> t) {
    m_tunnels = std::move(t);
    rebuildTunSegs();
    m_tunDirty = true;
    for (auto& kv : m_chunks) kv.second.meshDirty = true;
}

void Terrain::loadTunnels() {
    m_tunnels.clear();
    m_tunDirty = false;
    std::ifstream f(fs::path(m_dir) / "tunnels.json");
    if (f) {
        try {
            const nlohmann::json j = nlohmann::json::parse(f);
            for (const auto& e : j.value("tunnels", nlohmann::json::array())) {
                Tunnel t;
                t.radius = e.value("radius", 6.0f);
                for (const auto& p : e.value("path", nlohmann::json::array()))
                    if (p.is_array() && p.size() >= 3) t.path.emplace_back(p[0].get<double>(), p[1].get<double>(), p[2].get<double>());
                if (t.path.size() >= 2) m_tunnels.push_back(std::move(t));
            }
        } catch (...) { std::cerr << "Gelaende: tunnels.json ist unlesbar und wird ignoriert." << std::endl; }
    }
    rebuildTunSegs();
    for (auto& kv : m_chunks) kv.second.meshDirty = true;
}

bool Terrain::writeTunnels(const std::string& dir) const {
    const fs::path p = fs::path(dir) / "tunnels.json";
    std::error_code ec;
    if (m_tunnels.empty() && !fs::exists(p, ec)) return true;   // nichts zu schreiben
    fs::create_directories(dir, ec);
    nlohmann::json j;
    j["tunnels"] = nlohmann::json::array();
    for (const Tunnel& t : m_tunnels) {
        nlohmann::json e;
        e["radius"] = t.radius;
        e["path"] = nlohmann::json::array();
        for (const glm::dvec3& q : t.path) e["path"].push_back({ q.x, q.y, q.z });
        j["tunnels"].push_back(std::move(e));
    }
    fs::path tmp = p;
    tmp += ".tmp";
    {
        std::ofstream f(tmp, std::ios::trunc);
        if (!f) return false;
        f << j.dump(1);
        if (!f) return false;
    }
    fs::rename(tmp, p, ec);
    return !ec;
}

// Liest die Hoehen eines Chunks von der Platte und behaelt nur jeden m_farStep-ten Punkt
bool Terrain::readFarChunk(const ChunkKey& k, Far& out) const {
    std::ifstream f(chunkFile(m_dir, k), std::ios::binary);
    if (!f) return false;
    char magic[4];
    int32_t res = 0;
    f.read(magic, 4);
    f.read(reinterpret_cast<char*>(&res), sizeof(res));
    if (!f || (std::memcmp(magic, kMagic, 4) != 0 && std::memcmp(magic, kMagicFit, 4) != 0) || res != m_res) return false;
    const int w = m_res + 1;
    std::vector<float> h(static_cast<size_t>(w) * w);
    f.read(reinterpret_cast<char*>(h.data()), static_cast<std::streamsize>(h.size() * sizeof(float)));
    if (!f) return false;
    const int nf = m_res / m_farStep, wf = nf + 1;
    out.h.resize(static_cast<size_t>(wf) * wf);
    float mn = 1e30f, mx = -1e30f;
    for (int j = 0; j < wf; ++j)
        for (int i = 0; i < wf; ++i) {
            const float v = h[static_cast<size_t>(j * m_farStep) * w + static_cast<size_t>(i * m_farStep)];
            if (!std::isfinite(v)) return false;
            out.h[static_cast<size_t>(j) * wf + i] = v;
            mn = std::min(mn, v);
            mx = std::max(mx, v);
        }
    out.minH = mn;
    out.maxH = mx;
    out.meshDirty = true;
    return true;
}

// Fern-Chunks bestimmen: auf der Platte vorhanden, nicht (mehr) als voller Chunk geladen, innerhalb des Fernradius
void Terrain::streamFar(const glm::dvec3& center, bool immediate) {
    m_farPending = false;
    const double cs = m_chunkSize, FR = static_cast<double>(m_farRadius);
    std::vector<ChunkKey> drop;
    for (const auto& kv : m_far)
        if (FR <= 0.0 || m_chunks.count(kv.first) || rectDist(kv.first, cs, center) > FR * 1.1) drop.push_back(kv.first);
    for (const ChunkKey& k : drop) {
        Far& f = m_far[k];
        if (f.hasMesh) m_freeFarMeshes.push_back(f.meshId);
        m_far.erase(k);
    }
    if (FR <= 0.0) return;

    const int x0 = static_cast<int>(std::floor((center.x - FR) / cs)), x1 = static_cast<int>(std::floor((center.x + FR) / cs));
    const int z0 = static_cast<int>(std::floor((center.z - FR) / cs)), z1 = static_cast<int>(std::floor((center.z + FR) / cs));
    std::vector<std::pair<double, ChunkKey>> want;
    for (int z = z0; z <= z1; ++z)
        for (int x = x0; x <= x1; ++x) {
            const ChunkKey k{ x, z };
            if (m_chunks.count(k) || m_far.count(k) || !m_diskKeys.count(k)) continue;
            const double d = rectDist(k, cs, center);
            if (d <= FR) want.emplace_back(d, k);
        }
    std::sort(want.begin(), want.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
    int budget = immediate ? 1000000 : 8;   // Dateien pro Aufruf (je ca. 17 KB)
    size_t i = 0;
    for (; i < want.size() && budget > 0; ++i) {
        Far f;
        if (readFarChunk(want[i].second, f)) { m_far.emplace(want[i].second, std::move(f)); --budget; }
        else m_diskKeys.erase(want[i].second);   // defekt/unlesbar: nicht erneut versuchen
    }
    m_farPending = i < want.size();
}

void Terrain::buildFarMesh(Renderer& renderer, const ChunkKey& k, Far& f) {
    const int nf = m_res / m_farStep, w = nf + 1;
    const float cell = cellSize() * static_cast<float>(m_farStep);
    const double tile = static_cast<double>(std::max(m_tileMeters, 0.5f));
    const double offU = std::fmod(static_cast<double>(k.x) * m_chunkSize, tile) / tile;
    const double offV = std::fmod(static_cast<double>(k.z) * m_chunkSize, tile) / tile;
    auto H = [&](int i, int j) { return f.h[static_cast<size_t>(std::clamp(j, 0, nf)) * w + static_cast<size_t>(std::clamp(i, 0, nf))]; };

    const float skirt = 40.0f;   // Schuerze: verdeckt Spalten zu den (feineren) Nachbarchunks
    std::vector<Vertex>& verts = m_vertScratch;
    verts.resize(static_cast<size_t>(w) * w + 4 * static_cast<size_t>(w));
    for (int j = 0; j < w; ++j)
        for (int i = 0; i < w; ++i) {
            Vertex& v = verts[static_cast<size_t>(j) * w + i];
            v.position = glm::vec3(i * cell, H(i, j), j * cell);
            v.normal = glm::normalize(glm::vec3(H(i - 1, j) - H(i + 1, j), 2.0f * cell, H(i, j - 1) - H(i, j + 1)));
            v.uv = glm::vec2(static_cast<float>(offU + i * cell / tile), static_cast<float>(offV + j * cell / tile));
        }
    std::vector<uint32_t> idx;
    idx.reserve(static_cast<size_t>(nf) * nf * 6 + 4 * static_cast<size_t>(nf) * 6);
    for (int j = 0; j < nf; ++j)
        for (int i = 0; i < nf; ++i) {
            const uint32_t a = j * w + i, b = a + 1, cc = a + w, d = cc + 1;
            idx.insert(idx.end(), { a, cc, b, b, cc, d });
        }
    for (int e = 0; e < 4; ++e) {   // Kanten: j=0, j=nf, i=0, i=nf
        for (int t = 0; t < w; ++t) {
            const uint32_t bi = e == 0 ? t : e == 1 ? nf * w + t : e == 2 ? t * w : t * w + nf;
            Vertex s = verts[bi];
            s.position.y -= skirt;
            verts[static_cast<size_t>(w) * w + static_cast<size_t>(e) * w + t] = s;
        }
        for (int t = 0; t < nf; ++t) {
            auto B = [&](int q) { return static_cast<uint32_t>(e == 0 ? q : e == 1 ? nf * w + q : e == 2 ? q * w : q * w + nf); };
            const uint32_t s0 = static_cast<uint32_t>(w * w + e * w + t), s1 = s0 + 1;
            idx.insert(idx.end(), { B(t), s0, B(t + 1), B(t + 1), s0, s1 });
        }
    }

    if (f.hasMesh) renderer.updateMesh(f.meshId, verts, idx);
    else if (!m_freeFarMeshes.empty()) { f.meshId = m_freeFarMeshes.back(); m_freeFarMeshes.pop_back(); renderer.updateMesh(f.meshId, verts, idx); f.hasMesh = true; }
    else { f.meshId = renderer.uploadMesh(verts, idx); f.hasMesh = true; }

    ModelNode n;
    n.meshId = f.meshId;
    n.texture = m_texture;
    n.name = "terrain_far";
    n.doubleSided = true;   // Schuerze von aussen und innen sichtbar
    n.localMin = glm::vec3(0.0f, f.minH - skirt, 0.0f);
    n.localMax = glm::vec3(m_chunkSize, f.maxH, m_chunkSize);
    n.setTransform(glm::mat4(1.0f));
    f.nodes.assign(1, n);
    f.meshDirty = false;
}

void Terrain::ensureWaterMesh(Renderer& renderer) {
    if (m_waterMesh != 0) return;
    const glm::vec3 up(0.0f, 1.0f, 0.0f);
    std::vector<Vertex> v = { { { 0, 0, 0 }, up, { 0, 0 } }, { { 1, 0, 0 }, up, { 1, 0 } }, { { 0, 0, 1 }, up, { 0, 1 } }, { { 1, 0, 1 }, up, { 1, 1 } } };
    const std::vector<uint32_t> i = { 0, 2, 1, 1, 2, 3 };
    m_waterMesh = renderer.uploadMesh(v, i);
    m_waterNode = ModelNode();
    m_waterNode.meshId = m_waterMesh;
    m_waterNode.baseColor = glm::vec4(0.10f, 0.30f, 0.42f, 0.62f);
    m_waterNode.blend = true;
    m_waterNode.doubleSided = true;
    m_waterNode.name = "water";
    m_waterNode.localMin = glm::vec3(0.0f);
    m_waterNode.localMax = glm::vec3(1.0f, 0.0f, 1.0f);
    m_waterNode.setTransform(glm::mat4(1.0f));
}

static double distPointSeg2(double px, double pz, double x0, double z0, double x1, double z1) {
    const double dx = x1 - x0, dz = z1 - z0, l2 = dx * dx + dz * dz;
    double t = l2 > 1e-12 ? ((px - x0) * dx + (pz - z0) * dz) / l2 : 0.0;
    t = std::clamp(t, 0.0, 1.0);
    const double qx = x0 + t * dx - px, qz = z0 + t * dz - pz;
    return qx * qx + qz * qz;
}

void Terrain::setChunkTextures(bool on) {
    if (on == m_useChunkTex) return;
    m_useChunkTex = on;
    m_cfgDirty = true;
    for (auto& kv : m_chunks) kv.second.meshDirty = true;
    ++m_rev;
}

void Terrain::reloadChunkTextures() {
    if (m_ts) for (const auto& kv : m_photo) if (kv.second.handle) m_ts->release(kv.second.handle);   // Dateien neu einlesen
    m_photo.clear();
    m_noChunkTex.clear();
    for (auto& kv : m_chunks) kv.second.meshDirty = true;
    ++m_rev;
}

// Kachel-Textur des Chunks (<terrainDir>/tex/<cx>_<cz>.png). Mit TextureStreamer: nur ein Handle (Laden im Hintergrund, Freigabe nach LRU);
// ohne: synchron und dauerhaft. Bildgroesse wird einmal aus dem PNG-Kopf gelesen und gemerkt (kein Dateizugriff pro Mesh-Neuaufbau).
Terrain::PhotoInfo Terrain::chunkPhoto(Renderer& renderer, const ChunkKey& k) {
    if (!m_useChunkTex || m_dir.empty()) return PhotoInfo();
    const auto it = m_photo.find(k);
    if (it != m_photo.end()) return it->second;
    if (m_noChunkTex.count(k)) return PhotoInfo();
    const std::string path = (fs::path(m_dir) / "tex" / (std::to_string(k.x) + "_" + std::to_string(k.z) + ".png")).string();
    std::error_code ec;
    PhotoInfo p;
    if (!fs::exists(path, ec) || !pngSize(path, p.w, p.h)) { m_noChunkTex.insert(k); return PhotoInfo(); }
    if (m_ts) {
        p.handle = m_ts->request(path, true);
    } else {
        p.tex = renderer.loadTextureFile(path, true);
        if (!p.tex) { m_noChunkTex.insert(k); return PhotoInfo(); }
    }
    m_photo.emplace(k, p);
    return p;
}

void Terrain::buildMesh(Renderer& renderer, const ChunkKey& k, Chunk& c) {
    const int w = m_res + 1;
    const float cell = cellSize();
    // UV aus der Weltposition (Versatz des Chunks modulo Kachel): auch bei beliebiger Kachelgroesse keine Naht an den Chunk-Kanten
    const double tile = static_cast<double>(std::max(m_tileMeters, 0.5f));
    const double offU = std::fmod(static_cast<double>(k.x) * m_chunkSize, tile) / tile;
    const double offV = std::fmod(static_cast<double>(k.z) * m_chunkSize, tile) / tile;

    // Hoehe an Chunk-lokalen Indizes, auch ausserhalb (-1 .. res+1) ueber die Nachbarn; fehlt der Nachbar: Randwert
    auto H = [&](int i, int j) -> float {
        if (i >= 0 && i <= m_res && j >= 0 && j <= m_res) return c.h[static_cast<size_t>(j) * w + i];   // Innenpunkt: keine Hash-Suche
        float v;
        if (vertexHeight(k.x * m_res + i, k.z * m_res + j, v)) return v;
        const int ci = std::clamp(i, 0, m_res), cj = std::clamp(j, 0, m_res);
        return c.h[static_cast<size_t>(cj) * w + ci];
    };

    const PhotoInfo ph = chunkPhoto(renderer, k);
    const int texW = ph.w, texH = ph.h;
    const bool havePhoto = ph.w > 0;
    c.photo = havePhoto;
    c.photoHandle = ph.handle;
    // geladene Kachel-Textur (oder Platzhalter, bis der Streamer sie liefert; resolvePhotos() tauscht sie dann ein)
    const uint32_t photoTex = !havePhoto ? 0u : (ph.handle && m_ts ? m_ts->get(ph.handle) : ph.tex);

    std::vector<Vertex>& verts = m_vertScratch;
    verts.resize(static_cast<size_t>(w) * w);
    float mn = 1e30f, mx = -1e30f;
    for (int j = 0; j < w; ++j) {
        for (int i = 0; i < w; ++i) {
            const float h = c.h[static_cast<size_t>(j) * w + i];
            mn = std::min(mn, h);
            mx = std::max(mx, h);
            Vertex& v = verts[static_cast<size_t>(j) * w + i];
            v.position = glm::vec3(i * cell, h, j * cell);
            v.normal = glm::normalize(glm::vec3(H(i - 1, j) - H(i + 1, j), 2.0f * cell, H(i, j - 1) - H(i, j + 1)));
            if (havePhoto) {   // ein Bild je Chunk, Kante an Kante; halber Texel Abstand zum Rand, damit nichts vom Nachbarrand durchscheint
                const float tu = static_cast<float>(i) / static_cast<float>(m_res), tv = static_cast<float>(j) / static_cast<float>(m_res);
                v.uv = glm::vec2((0.5f + tu * static_cast<float>(texW - 1)) / static_cast<float>(texW),
                                 (0.5f + tv * static_cast<float>(texH - 1)) / static_cast<float>(texH));
            } else {
                v.uv = glm::vec2(static_cast<float>(offU + i * cell / tile), static_cast<float>(offV + j * cell / tile));
            }
        }
    }

    // Tunnel: Zellen, deren Mitte ueber einem Tunnel liegt, werden ausgelassen
    std::vector<const TunSeg*> segBuf;   // Tunnelstuecke, die diesen Chunk beruehren
    if (!m_tunSegs.empty()) {
        const double cx0 = static_cast<double>(k.x) * m_chunkSize, cz0 = static_cast<double>(k.z) * m_chunkSize;
        const double cx1 = cx0 + m_chunkSize, cz1 = cz0 + m_chunkSize;
        for (const TunSeg& s : m_tunSegs) {
            if (std::max(s.x0, s.x1) + s.r < cx0 || std::min(s.x0, s.x1) - s.r > cx1 || std::max(s.z0, s.z1) + s.r < cz0 || std::min(s.z0, s.z1) - s.r > cz1) continue;
            segBuf.push_back(&s);
        }
    }
    if (m_idxRes != m_res) {   // Indexpuffer ist fuer alle Chunks gleich: einmal bauen
        m_idx.clear();
        m_idx.reserve(static_cast<size_t>(m_res) * m_res * 6);
        for (int j = 0; j < m_res; ++j) {
            for (int i = 0; i < m_res; ++i) {
                const uint32_t a = j * w + i, b = a + 1, cc = a + w, d = cc + 1;
                m_idx.push_back(a); m_idx.push_back(cc); m_idx.push_back(b);    // Normale zeigt nach +Y
                m_idx.push_back(b); m_idx.push_back(cc); m_idx.push_back(d);
            }
        }
        m_idxRes = m_res;
    }
    const int nSegs = static_cast<int>(segBuf.size());
    if (nSegs > 0) {
        m_holeIdx.clear();
        m_holeIdx.reserve(m_idx.size());
        const double cx0 = static_cast<double>(k.x) * m_chunkSize, cz0 = static_cast<double>(k.z) * m_chunkSize;
        for (int j = 0; j < m_res; ++j)
            for (int i = 0; i < m_res; ++i) {
                const double px = cx0 + (i + 0.5) * cell, pz = cz0 + (j + 0.5) * cell;
                bool hole = false;
                for (int s = 0; s < nSegs && !hole; ++s) hole = distPointSeg2(px, pz, segBuf[s]->x0, segBuf[s]->z0, segBuf[s]->x1, segBuf[s]->z1) <= segBuf[s]->r * segBuf[s]->r;
                if (hole) continue;
                const size_t o = (static_cast<size_t>(j) * m_res + i) * 6;
                m_holeIdx.insert(m_holeIdx.end(), m_idx.begin() + static_cast<std::ptrdiff_t>(o), m_idx.begin() + static_cast<std::ptrdiff_t>(o + 6));
            }
    }
    const std::vector<uint32_t>& idx = nSegs > 0 ? m_holeIdx : m_idx;

    if (c.hasMesh) {
        renderer.updateMesh(c.meshId, verts, idx);
    } else if (!m_freeMeshes.empty()) {
        c.meshId = m_freeMeshes.back();
        m_freeMeshes.pop_back();
        renderer.updateMesh(c.meshId, verts, idx);
        c.hasMesh = true;
    } else {
        c.meshId = renderer.uploadMesh(verts, idx);
        c.hasMesh = true;
    }

    c.minH = mn;
    c.maxH = mx;
    ModelNode n;
    n.meshId = c.meshId;
    n.texture = photoTex ? photoTex : m_texture;
    n.baseColor = glm::vec4(1.0f);
    n.name = "terrain";
    n.localMin = glm::vec3(0.0f, mn, 0.0f);
    n.localMax = glm::vec3(m_chunkSize, mx, m_chunkSize);
    n.setTransform(glm::mat4(1.0f));
    c.nodes.assign(1, n);
    c.meshDirty = false;
    ++m_rev;
}

void Terrain::updateMeshes(Renderer& renderer) {
    if (m_texDirty || m_texture == 0) {
        m_texDirty = false;
        m_texFailed = false;
        uint32_t tex = 0;
        if (!m_texPath.empty()) {
            const auto it = m_texCache.find(m_texPath);
            if (it != m_texCache.end()) {
                tex = it->second;
            } else {
                const fs::path p(m_texPath);
                const std::string full = (p.is_absolute() || m_assetDir.empty()) ? m_texPath : (fs::path(m_assetDir) / p).string();
                tex = renderer.loadTextureFile(full, true);
                if (tex) m_texCache[m_texPath] = tex; else m_texFailed = true;
            }
        }
        if (tex == 0) {
            if (m_procTexture == 0) {
                // Einfache Gras-Textur (Rauschen), damit das Gelaende nicht einfarbig aussieht
                const int n = 64;
                std::vector<unsigned char> px(static_cast<size_t>(n) * n * 4);
                uint32_t seed = 12345u;
                for (int y = 0; y < n; ++y) {
                    for (int x = 0; x < n; ++x) {
                        seed = seed * 1664525u + 1013904223u;
                        const float t = static_cast<float>((seed >> 8) & 0xFFFF) / 65535.0f;
                        unsigned char* p = &px[(static_cast<size_t>(y) * n + x) * 4];
                        p[0] = static_cast<unsigned char>(70.0f + t * 40.0f);
                        p[1] = static_cast<unsigned char>(110.0f + t * 50.0f);
                        p[2] = static_cast<unsigned char>(55.0f + t * 25.0f);
                        p[3] = 255;
                    }
                }
                m_procTexture = renderer.uploadTexture(px.data(), n, n, true);
            }
            tex = m_procTexture;
        }
        m_texture = tex;
        ++m_rev;
        for (auto& kv : m_chunks)
            if (!kv.second.photo)
                for (ModelNode& n : kv.second.nodes) n.texture = m_texture;
        for (auto& kv : m_far)
            for (ModelNode& n : kv.second.nodes) n.texture = m_texture;
    }

    // Meshes bauen: nahe Chunks zuerst, mit Zeitbudget statt fester Anzahl (Chunk-Wechsel und Pinsel sollen nicht ruckeln)
    m_dirtyScratch.clear();
    for (const auto& kv : m_chunks)
        if (kv.second.meshDirty) m_dirtyScratch.push_back(kv.first);
    if (!m_dirtyScratch.empty()) {
        const ChunkKey cam = m_lastCam;
        std::sort(m_dirtyScratch.begin(), m_dirtyScratch.end(), [&](const ChunkKey& a, const ChunkKey& b) {
            const long long ax = a.x - cam.x, az = a.z - cam.z, bx = b.x - cam.x, bz = b.z - cam.z;
            return ax * ax + az * az < bx * bx + bz * bz;
        });
        const auto t0 = std::chrono::steady_clock::now();
        int built = 0;
        for (const ChunkKey& k : m_dirtyScratch) {
            const auto it = m_chunks.find(k);
            if (it == m_chunks.end()) continue;
            buildMesh(renderer, k, it->second);
            ++built;
            if (built >= 2 && std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count() >= kMeshBudgetMs) break;
        }
    }
    // Fern-Gelaende: kleine Meshes, eigenes kleines Zeitbudget
    if (!m_far.empty()) {
        const auto t1 = std::chrono::steady_clock::now();
        int builtFar = 0;
        for (auto& kv : m_far) {
            if (!kv.second.meshDirty) continue;
            buildFarMesh(renderer, kv.first, kv.second);
            ++builtFar;
            if (builtFar >= 4 && std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t1).count() >= 2.0) break;
        }
    }
    if (m_waterOn) ensureWaterMesh(renderer);
    resolvePhotos();
}

// Kachel-Texturen aus dem Streamer einsetzen: geladen -> Foto, sonst (noch/nicht mehr) die Bodentextur als Platzhalter
void Terrain::resolvePhotos() {
    if (!m_ts) return;
    for (auto& kv : m_chunks) {
        Chunk& c = kv.second;
        if (!c.photo || c.photoHandle == 0 || c.nodes.empty()) continue;
        const uint32_t t = m_ts->get(c.photoHandle);   // markiert als benutzt; eine freigegebene Textur wird neu angefordert
        const uint32_t want = t ? t : m_texture;
        if (c.nodes[0].texture != want) c.nodes[0].texture = want;
    }
}

void Terrain::draw(Renderer& renderer) const {
    for (const auto& kv : m_chunks) {
        const Chunk& c = kv.second;
        if (!c.hasMesh || c.nodes.empty()) continue;
        const glm::dvec3 origin(static_cast<double>(kv.first.x) * m_chunkSize, 0.0, static_cast<double>(kv.first.z) * m_chunkSize);
        renderer.drawModel(c.nodes, glm::translate(glm::dmat4(1.0), origin));
    }
    for (const auto& kv : m_far) {   // Fernsicht
        const Far& f = kv.second;
        if (!f.hasMesh || f.nodes.empty()) continue;
        const glm::dvec3 origin(static_cast<double>(kv.first.x) * m_chunkSize, 0.0, static_cast<double>(kv.first.z) * m_chunkSize);
        renderer.drawModel(f.nodes, glm::translate(glm::dmat4(1.0), origin));
    }
    if (m_waterOn && m_waterMesh != 0) {   // Wasser: eine Flaeche je Chunk, wo das Gelaende darunter liegt
        const double lvl = static_cast<double>(m_waterLevel);
        const std::vector<ModelNode> wn(1, m_waterNode);
        auto drawWater = [&](const ChunkKey& k) {
            const glm::dmat4 m = glm::scale(glm::translate(glm::dmat4(1.0), glm::dvec3(k.x * static_cast<double>(m_chunkSize), lvl, k.z * static_cast<double>(m_chunkSize))),
                                            glm::dvec3(m_chunkSize, 1.0, m_chunkSize));
            renderer.drawModel(wn, m);
        };
        for (const auto& kv : m_chunks) if (kv.second.hasMesh && kv.second.minH < m_waterLevel) drawWater(kv.first);
        for (const auto& kv : m_far) if (kv.second.hasMesh && kv.second.minH < m_waterLevel) drawWater(kv.first);
    }
}