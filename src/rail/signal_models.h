#pragma once
// ============================================================================
// 3D-Modelle fuer Signale, Tempotafeln und Bahnhofsschilder. Werden aus einfachen Quadern erzeugt (keine Dateien noetig).
// Das Signal leuchtet je nach Zustand rot oder gruen (Emissive, nachts gut sichtbar). Gezeichnet zwischen beginFrame und endScene.
// Stehen rechts neben dem Gleis in Fahrtrichtung, die Vorderseite zeigt dem herannahenden Zug entgegen.
// ============================================================================
#include <cmath>
#include <vector>

#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>

#include "rail/operations.h"
#include "renderer/renderer.h"

class SignalModels {
public:
    // Einmal nach der Renderer-Initialisierung (laedt Meshes in den Grafikspeicher)
    void init(Renderer& r) {
        if (m_ready) return;
        const uint32_t mast   = box(r, { 0.0f, 2.5f, 0.0f },  { 0.08f, 2.5f, 0.08f });
        const uint32_t head   = box(r, { 0.0f, 5.2f, 0.1f },  { 0.28f, 0.7f, 0.12f });
        const uint32_t lampT  = box(r, { 0.0f, 5.55f, 0.23f }, { 0.17f, 0.17f, 0.03f });
        const uint32_t lampB  = box(r, { 0.0f, 4.9f, 0.23f }, { 0.17f, 0.17f, 0.03f });
        const uint32_t pole   = box(r, { 0.0f, 1.5f, 0.0f },  { 0.05f, 1.5f, 0.05f });
        const uint32_t outer  = box(r, { 0.0f, 3.3f, 0.06f }, { 0.45f, 0.45f, 0.03f });
        const uint32_t inner  = box(r, { 0.0f, 3.3f, 0.10f }, { 0.32f, 0.32f, 0.03f });
        const uint32_t sign   = box(r, { 0.0f, 3.2f, 0.06f }, { 0.70f, 0.30f, 0.03f });
        const glm::vec4 grey(0.45f, 0.45f, 0.47f, 1), dark(0.08f, 0.08f, 0.09f, 1);

        auto set = [&](bool halt) {
            std::vector<ModelNode> n;
            n.push_back(node(mast, grey, {}, 0.16f, 5.0f));
            n.push_back(node(head, dark, {}, 0.28f, 5.9f));
            n.push_back(node(lampT, halt ? glm::vec4(1.0f, 0.1f, 0.08f, 1) : glm::vec4(0.25f, 0.03f, 0.03f, 1), halt ? glm::vec3(3.0f, 0.2f, 0.15f) : glm::vec3(0.0f), 0.17f, 5.7f));
            n.push_back(node(lampB, halt ? glm::vec4(0.03f, 0.2f, 0.05f, 1) : glm::vec4(0.1f, 1.0f, 0.3f, 1), halt ? glm::vec3(0.0f) : glm::vec3(0.2f, 3.0f, 0.5f), 0.17f, 5.1f));
            return n;
        };
        m_halt = set(true);
        m_free = set(false);
        m_limit = { node(pole, grey, {}, 0.05f, 3.0f), node(outer, glm::vec4(0.8f, 0.08f, 0.08f, 1), {}, 0.45f, 3.8f), node(inner, glm::vec4(0.95f, 0.95f, 0.95f, 1), {}, 0.32f, 3.7f) };
        m_station = { node(pole, grey, {}, 0.05f, 3.0f), node(sign, glm::vec4(0.1f, 0.35f, 0.85f, 1), glm::vec3(0.0f, 0.03f, 0.12f), 0.7f, 3.5f) };
        m_ready = true;
    }

    // maxDist: nur Objekte in dieser Naehe zeichnen (spart Zeichenaufrufe)
    void draw(Renderer& r, const ops::Data& d, const RailWorld& w, double clock, const glm::dvec3& cam, double maxDist = 1200.0) const {
        if (!m_ready) return;
        for (const ops::Signal& s : d.signals)
            if (place(w, s.track, s.s, s.dir, cam, maxDist, m_tmp)) r.drawModel(ops::signalIsHalt(s, clock) ? m_halt : m_free, m_tmp);
        for (const ops::SpeedLimit& l : d.limits)
            if (place(w, l.track, l.s, l.dir, cam, maxDist, m_tmp)) r.drawModel(m_limit, m_tmp);
        for (const ops::Station& st : d.stations)
            if (place(w, st.track, st.s, st.dir, cam, maxDist, m_tmp)) r.drawModel(m_station, m_tmp);
    }

    // Matrix fuer ein Objekt neben dem Gleis (oeffentlich fuer Tests). false = nicht auf dem Gleis oder zu weit weg
    static bool place(const RailWorld& w, int track, double s, int dir, const glm::dvec3& cam, double maxDist, glm::dmat4& out) {
        if (track < 0 || track >= static_cast<int>(w.tracks.size()) || !w.tracks[track].valid()) return false;
        const Track& t = w.tracks[track];
        glm::dvec3 p, f;
        t.sample(std::clamp(s, 0.0, t.length()), p, f);
        if (glm::length(p - cam) > maxDist) return false;
        glm::dvec3 trav = f * static_cast<double>(dir >= 0 ? 1 : -1);
        trav.y = 0.0;
        if (glm::length(trav) < 1e-6) return false;
        trav = glm::normalize(trav);
        const glm::dvec3 up(0.0, 1.0, 0.0);
        const glm::dvec3 right = glm::normalize(glm::cross(trav, up));   // rechts in Fahrtrichtung
        const glm::dvec3 z = -trav;                                      // Vorderseite zeigt dem Zug entgegen
        const glm::dvec3 x = glm::normalize(glm::cross(up, z));
        const glm::dvec3 y = glm::cross(z, x);
        out = glm::dmat4(1.0);
        out[0] = glm::dvec4(x, 0.0); out[1] = glm::dvec4(y, 0.0); out[2] = glm::dvec4(z, 0.0);
        out[3] = glm::dvec4(p + right * 2.5 - glm::dvec3(0.0, 0.3, 0.0), 1.0);   // Gleisachse + Abstand, etwas unter Schienenoberkante
        return true;
    }

private:
    // Quader mit Flaechennormalen (24 Eckpunkte)
    static uint32_t box(Renderer& r, glm::vec3 c, glm::vec3 h) {
        std::vector<Vertex> v;
        std::vector<uint32_t> idx;
        const glm::vec3 n[6] = { { 1, 0, 0 }, { -1, 0, 0 }, { 0, 1, 0 }, { 0, -1, 0 }, { 0, 0, 1 }, { 0, 0, -1 } };
        for (int f = 0; f < 6; ++f) {
            const glm::vec3 nn = n[f];
            const glm::vec3 a = std::abs(nn.y) > 0.5f ? glm::vec3(1, 0, 0) : glm::vec3(0, 1, 0);
            const glm::vec3 u = glm::normalize(glm::cross(a, nn)), vv = glm::cross(nn, u);
            const uint32_t base = static_cast<uint32_t>(v.size());
            const glm::vec2 uv[4] = { { 0, 0 }, { 1, 0 }, { 1, 1 }, { 0, 1 } };
            const glm::vec2 sg[4] = { { -1, -1 }, { 1, -1 }, { 1, 1 }, { -1, 1 } };
            for (int i = 0; i < 4; ++i) {
                const glm::vec3 off = nn * glm::dot(h, glm::abs(nn)) + u * (sg[i].x * glm::dot(h, glm::abs(u))) + vv * (sg[i].y * glm::dot(h, glm::abs(vv)));
                v.push_back({ c + off, nn, uv[i] });
            }
            idx.insert(idx.end(), { base, base + 1, base + 2, base, base + 2, base + 3 });
        }
        return r.uploadMesh(v, idx);
    }
    static ModelNode node(uint32_t mesh, glm::vec4 color, glm::vec3 emissive, float halfXZ, float topY) {
        ModelNode n;
        n.meshId = mesh;
        n.baseColor = color;
        n.emissive = emissive;
        n.doubleSided = true;   // sicher gegen die Windungsrichtung der Quaderflaechen
        n.name = "signal_part";
        n.localMin = glm::vec3(-halfXZ - 0.1f, 0.0f, -halfXZ - 0.1f);
        n.localMax = glm::vec3(halfXZ + 0.1f, topY + 0.2f, halfXZ + 0.3f);
        n.setTransform(glm::mat4(1.0f));
        return n;
    }

    bool m_ready = false;
    std::vector<ModelNode> m_halt, m_free, m_limit, m_station;
    mutable glm::dmat4 m_tmp = glm::dmat4(1.0);
};
