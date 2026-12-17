#pragma once
// ============================================================================
// TSC Engine - Physik-Teile aus 3D-Modellen (Namens-Kuerzel im GLB)
//
// Beim Laden eines GLB (Renderer::loadGlbModel mit physicsOut) wird jeder Node anhand
// seines NAMENS (= Objektname in Blender) geprueft. Der Name muss mit einem Kuerzel BEGINNEN
// (Gross-/Kleinschreibung egal), danach folgt _ - . oder Leerzeichen:
//
//   COL_...    unsichtbare Kollisionsbox (OBB aus den Bounds des Nodes; wird NICHT gezeichnet)
//   HULL_...   unsichtbare konvexe Huelle aus den Vertices (wird NICHT gezeichnet)
//   BOGIE_...  Drehgestell (sichtbar). Mesh -> Box-Collider; auch ein leerer Node (Empty) als Punktmarke moeglich.
//              Mit >= 2 Drehgestellen ergibt sich der Drehgestellabstand aus dem Modell (Z-Abstand, Front = +Z).
//   WHEEL_...  Rad (sichtbar). Zylinder-Collider: Achse = duennste Ausdehnung, Radius aus dem Mesh.
//   PANTO_...  Stromabnehmer (sichtbar). Box-Collider.
//   NOCOL_...  nur Anzeige, keine Physik (explizit; Teile ohne Kuerzel sind ebenfalls nur Anzeige)
//
// Alle Werte liegen im MODELLRAUM (Z = vorne, Y = oben, Ursprung = Mitte zwischen den Drehgestellen).
// Das Kuerzel gilt nur fuer den Node selbst, nicht fuer Kinder.
// ============================================================================

#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <string>
#include <vector>

enum class PartKind : uint8_t { None = 0, Box, Hull, Bogie, Wheel, Panto, NoCol };

inline const char* partKindName(PartKind k) {
    switch (k) {
        case PartKind::Box:   return "COL";
        case PartKind::Hull:  return "HULL";
        case PartKind::Bogie: return "BOGIE";
        case PartKind::Wheel: return "WHEEL";
        case PartKind::Panto: return "PANTO";
        case PartKind::NoCol: return "NOCOL";
        default:              return "-";
    }
}

// Erkennt das Kuerzel am Namensanfang (z.B. "COL_body", "wheel-1", "Bogie.front")
inline PartKind partKindFromName(const char* name) {
    if (!name) return PartKind::None;
    std::string s(name);
    for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    auto has = [&](const char* tag) {
        const std::string t(tag);
        if (s.size() <= t.size() || s.compare(0, t.size(), t) != 0) return false;
        const char c = s[t.size()];
        return c == '_' || c == '-' || c == '.' || c == ' ';
    };
    if (has("col"))    return PartKind::Box;
    if (has("hull"))   return PartKind::Hull;
    if (has("bogie"))  return PartKind::Bogie;
    if (has("wheel"))  return PartKind::Wheel;
    if (has("panto"))  return PartKind::Panto;
    if (has("nocol"))  return PartKind::NoCol;
    return PartKind::None;
}

// COL_ und HULL_ sind reine Kollisionsformen und werden nicht gerendert
inline bool partIsInvisible(PartKind k) { return k == PartKind::Box || k == PartKind::Hull; }

struct PhysicsPart {
    PartKind    kind = PartKind::None;
    std::string name;
    glm::vec3   center      = glm::vec3(0.0f);   // Mitte der Box (Modellraum)
    glm::quat   rotation    = glm::quat(1, 0, 0, 0);   // Ausrichtung der Box (Modellraum)
    glm::vec3   halfExtents = glm::vec3(0.1f);   // halbe Kantenlaengen (Skalierung eingerechnet)
    // Rad
    glm::vec3   axis   = glm::vec3(1, 0, 0);     // Drehachse (Modellraum, normiert)
    float       radius = 0.0f;
    float       width  = 0.0f;
    // Huelle: Punkte im Modellraum (reduziert)
    std::vector<glm::vec3> points;
};

struct ModelPhysics {
    std::vector<PhysicsPart> parts;
    bool  hasBogies = false;       // >= 2 Drehgestelle gefunden
    float bogieSpacing = 0.0f;     // Z-Abstand vorderstes/hinterstes Drehgestell (m)

    bool empty() const { return parts.empty(); }
    size_t count(PartKind k) const {
        size_t n = 0;
        for (const PhysicsPart& p : parts) if (p.kind == k) ++n;
        return n;
    }

    // Nach dem Laden aufrufen: leitet den Drehgestellabstand ab
    void finalize() {
        hasBogies = false;
        bogieSpacing = 0.0f;
        float zMin = 1e30f, zMax = -1e30f;
        int n = 0;
        for (const PhysicsPart& p : parts) {
            if (p.kind != PartKind::Bogie) continue;
            zMin = std::min(zMin, p.center.z);
            zMax = std::max(zMax, p.center.z);
            ++n;
        }
        if (n >= 2 && zMax - zMin > 0.1f) { hasBogies = true; bogieSpacing = zMax - zMin; }
    }
};
