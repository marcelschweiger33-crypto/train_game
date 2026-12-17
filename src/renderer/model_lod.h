#pragma once
// ============================================================================
// TSC Engine - Automatisches LOD ueber Namen im 3D-Modell
//
// Namensmuster (Gross-/Kleinschreibung egal):   [Name]_LOD_0   und   [Name]_LOD_1
//   three_LOD_0  = volles Modell      (wird NAH gezeichnet)
//   three_LOD_1  = stark vereinfacht  (wird FERN gezeichnet)
//
// Erkannt wird der Name des Nodes, sonst der des Meshes, sonst der des naechsten benannten Vorfahren
// (ein LOD-Node mit Kindern uebertraegt seine Stufe auf alle Kinder). Toleriert werden die Trenner _ - . und Leerzeichen,
// "LOD0" statt "LOD_0" sowie das Blender-Duplikat ".001" am Ende.
//
// Regeln:
//  * Beide Stufen einer Gruppe (gleicher [Name]) teilen sich EINE Kugel (Mitte + Radius). Die Entscheidung "nah oder fern"
//    wird nur aus dieser Kugel getroffen -> es wird immer genau eine der beiden Stufen gezeichnet, nie beide, nie keine.
//  * Hat eine Gruppe nur LOD_0 oder nur LOD_1, wird sie wie ein normaler Node behandelt (immer gezeichnet).
//  * lodDistance <= 0 schaltet das LOD aus: es wird immer LOD_0 gezeichnet.
// ============================================================================

#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

struct LodTag {
    bool        valid = false;
    int         level = 0;      // 0 = voll (nah), 1 = vereinfacht (fern)
    std::string base;           // [Name] in Kleinbuchstaben = Gruppenschluessel
};

inline LodTag parseLodName(const char* name) {
    LodTag t;
    if (!name || !*name) return t;

    std::string s(name);
    for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    while (!s.empty() && s.back() == ' ') s.pop_back();

    auto isSep = [](char c) { return c == '_' || c == '-' || c == '.' || c == ' '; };
    auto isDigit = [](char c) { return c >= '0' && c <= '9'; };

    // Blender-Duplikat ".001" (mindestens 3 Ziffern) am Ende entfernen
    {
        size_t i = s.size();
        while (i > 0 && isDigit(s[i - 1])) --i;
        if (s.size() - i >= 3 && i > 0 && s[i - 1] == '.') s.erase(i - 1);
    }

    if (s.size() < 4) return t;                        // kuerzester gueltiger Name: "lod0"
    const char d = s.back();
    if (d != '0' && d != '1') return t;                // nur zwei Stufen

    size_t p = s.size() - 1;                           // Index der Ziffer
    if (p > 0 && isSep(s[p - 1])) --p;                 // optionaler Trenner zwischen "lod" und Ziffer
    if (p < 3 || s.compare(p - 3, 3, "lod") != 0) return t;

    size_t b = p - 3;                                  // Beginn von "lod"
    if (b > 0) {                                       // steht ein Name davor, muss ein Trenner dazwischen stehen ("pollod0" ist kein LOD)
        if (!isSep(s[b - 1])) return t;
        --b;
    }
    t.valid = true;
    t.level = (d == '1') ? 1 : 0;
    t.base  = s.substr(0, b);
    return t;
}

// Die EINE Stelle, an der "nah (LOD_0) oder fern (LOD_1)" entschieden wird. dist = Abstand der Kamera zur Mitte der Gruppe,
// radius = Radius der Gruppe (beides in Metern, gleiche Skalierung). LOD_0 bleibt, solange irgendein Teil der Gruppe
// innerhalb von lodDistance liegt.
inline bool lodUseNear(float dist, float radius, float lodDistance) {
    if (!(lodDistance > 0.0f)) return true;            // aus (auch bei NaN): immer volles Modell
    return dist - radius <= lodDistance;
}

// true = diese Stufe wird bei der gegebenen Entscheidung NICHT gezeichnet
inline bool lodLevelHidden(int level, bool useNear) { return useNear != (level == 0); }

// Gruppen eines Modells (waehrend des Ladens)
struct LodGroup {
    std::string base;
    bool        has[2]  = { false, false };
    glm::vec3   bmin    = glm::vec3(1e30f);
    glm::vec3   bmax    = glm::vec3(-1e30f);
    glm::vec2   facingSum = glm::vec2(0.0f);   // Summe der Normalen (XZ) der LOD_1-Teile = Blickrichtung der Flaeche
    bool        complete() const { return has[0] && has[1] && bmin.x <= bmax.x; }
    glm::vec3   center() const { return (bmin + bmax) * 0.5f; }
    float       baseY() const { return bmin.y; }   // Unterkante der Gruppe (Drehpunkt beim vollen Billboard)
    float       radius() const { return glm::length(bmax - bmin) * 0.5f; }
    // Richtung (XZ, Modellraum), in die die LOD_1-Flaeche schaut; ohne eindeutige Richtung (z.B. Kreuz aus Karten) +Z
    glm::vec2   facing() const {
        const float l = glm::length(facingSum);
        return l > 1e-3f ? facingSum / l : glm::vec2(0.0f, 1.0f);
    }
};

class LodGroupTable {
public:
    // Index der Gruppe (wird bei Bedarf angelegt)
    int findOrAdd(const std::string& base) {
        auto it = m_index.find(base);
        if (it != m_index.end()) return it->second;
        const int idx = static_cast<int>(m_groups.size());
        m_groups.emplace_back();
        m_groups.back().base = base;
        m_index.emplace(base, idx);
        return idx;
    }
    // Ein sichtbares Teil der Gruppe (Welt-/Modellraum-Box)
    void addPart(int idx, int level, const glm::vec3& bmin, const glm::vec3& bmax) {
        LodGroup& g = m_groups[static_cast<size_t>(idx)];
        g.has[level & 1] = true;
        g.bmin = glm::min(g.bmin, bmin);
        g.bmax = glm::max(g.bmax, bmax);
    }
    void addFacing(int idx, const glm::vec2& n) { m_groups[static_cast<size_t>(idx)].facingSum += n; }
    const LodGroup& operator[](int idx) const { return m_groups[static_cast<size_t>(idx)]; }
    size_t size() const { return m_groups.size(); }
    bool complete(int idx) const { return idx >= 0 && m_groups[static_cast<size_t>(idx)].complete(); }
private:
    std::vector<LodGroup> m_groups;
    std::unordered_map<std::string, int> m_index;
};

// ---------------------------------------------------------------------------
// LOD_1 zur Kamera drehen (Billboard um die Hochachse Y des Modells)
// ---------------------------------------------------------------------------

// Winkel um Y, mit dem die LOD_1-Flaeche (Blickrichtung 'facing' in XZ) zur Kamera zeigt. camLocal = Kamera im Modellraum,
// pivot = Drehpunkt (Mitte der Gruppe). Liegt die Kamera genau ueber/unter dem Drehpunkt, bleibt die Drehung 0.
inline float lodBillboardYaw(const glm::vec3& camLocal, const glm::vec3& pivot, const glm::vec2& facing) {
    const float dx = camLocal.x - pivot.x;
    const float dz = camLocal.z - pivot.z;
    if (dx * dx + dz * dz < 1e-8f) return 0.0f;
    return std::atan2(dx, dz) - std::atan2(facing.x, facing.y);
}

// Drehung um die senkrechte Achse durch pivot (Modellraum); wird zwischen Modell- und Node-Matrix eingesetzt
inline glm::mat4 lodBillboardMatrix(const glm::vec3& pivot, float yaw) {
    glm::mat4 m = glm::translate(glm::mat4(1.0f), pivot);
    m = glm::rotate(m, yaw, glm::vec3(0.0f, 1.0f, 0.0f));
    return glm::translate(m, -pivot);
}

// Wie sich LOD_1 zur Kamera dreht
//   Off  = gar nicht
//   Yaw  = nur um die Hochachse (Baeume, Schilder: bleiben senkrecht)
//   Full = zusaetzlich nach oben/unten gekippt, die Flaeche schaut von jeder Kameraposition (auch von oben/unten) zur Kamera.
//          Der Kipp-Drehpunkt ist die Unterkante der Gruppe, der Fuss bleibt also am Boden.
enum class LodBillboardMode : uint8_t { Off = 0, Yaw = 1, Full = 2 };

// Komplette Drehung des Billboards im Modellraum (zwischen Modell- und Node-Matrix einsetzen).
// camLocal = Kamera im Modellraum, center = Mitte der Gruppe, baseY = Unterkante der Gruppe, facing = Blickrichtung der Flaeche (XZ).
inline glm::mat4 lodBillboardTransform(LodBillboardMode mode, const glm::vec3& camLocal, const glm::vec3& center,
                                       float baseY, const glm::vec2& facing) {
    if (mode == LodBillboardMode::Off) return glm::mat4(1.0f);
    const float yaw = lodBillboardYaw(camLocal, center, facing);
    if (mode == LodBillboardMode::Yaw) return lodBillboardMatrix(center, yaw);

    const glm::vec3 pivot(center.x, baseY, center.z);
    const float dx = camLocal.x - center.x;
    const float dz = camLocal.z - center.z;
    const float hd = std::sqrt(dx * dx + dz * dz);                       // waagerechter Abstand zur Kamera
    glm::vec3 dirH;                                                      // waagerechte Richtung zur Kamera
    if (hd > 1e-4f) {
        dirH = glm::vec3(dx / hd, 0.0f, dz / hd);
    } else {                                                             // Kamera genau ueber/unter dem Drehpunkt: Richtung der Flaeche behalten
        const float fl = glm::length(facing);
        dirH = fl > 1e-6f ? glm::vec3(facing.x / fl, 0.0f, facing.y / fl) : glm::vec3(0.0f, 0.0f, 1.0f);
    }
    const float elev = std::atan2(camLocal.y - center.y, hd);            // Hoehenwinkel zur Kamera (+ = Kamera oberhalb)
    const glm::vec3 axis = glm::cross(dirH, glm::vec3(0.0f, 1.0f, 0.0f));   // waagerechte Kippachse; + Winkel kippt dirH nach oben

    glm::mat4 m = glm::translate(glm::mat4(1.0f), pivot);
    m = glm::rotate(m, elev, axis);
    m = glm::rotate(m, yaw, glm::vec3(0.0f, 1.0f, 0.0f));
    return glm::translate(m, -pivot);
}