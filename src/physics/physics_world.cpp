#include "physics/physics_world.h"

#include <Jolt/RegisterTypes.h>
#include <Jolt/Core/Factory.h>
#include <Jolt/Core/TempAllocator.h>
#include <Jolt/Core/JobSystemThreadPool.h>
#include <Jolt/Physics/Collision/Shape/BoxShape.h>
#include <Jolt/Physics/Collision/Shape/SphereShape.h>
#include <Jolt/Physics/Collision/Shape/CylinderShape.h>
#include <Jolt/Physics/Collision/Shape/ConvexHullShape.h>
#include <Jolt/Physics/Collision/Shape/MeshShape.h>
#include <Jolt/Physics/Collision/BroadPhase/BroadPhaseLayer.h>
#include <Jolt/Physics/Collision/ObjectLayer.h>
#include <Jolt/Physics/Body/BodyCreationSettings.h>

#include <algorithm>
#include <cmath>
#include <functional>
#include <iostream>
#include <string>

namespace {

// ---------------------------------------------------------------------------
// Layer: ein Broadphase-Layer pro Object-Layer (NON_MOVING / MOVING)
// ---------------------------------------------------------------------------
namespace BPLayers {
    static constexpr JPH::BroadPhaseLayer NON_MOVING(0);
    static constexpr JPH::BroadPhaseLayer MOVING(1);
    static constexpr JPH::uint NUM_LAYERS = 2;
}

class BPLayerInterfaceImpl final : public JPH::BroadPhaseLayerInterface {
public:
    JPH::uint GetNumBroadPhaseLayers() const override { return BPLayers::NUM_LAYERS; }
    JPH::BroadPhaseLayer GetBroadPhaseLayer(JPH::ObjectLayer layer) const override {
        return layer == Layers::NON_MOVING ? BPLayers::NON_MOVING : BPLayers::MOVING;
    }
#if defined(JPH_EXTERNAL_PROFILE) || defined(JPH_PROFILE_ENABLED)
    const char* GetBroadPhaseLayerName(JPH::BroadPhaseLayer layer) const override {
        return layer == BPLayers::NON_MOVING ? "NON_MOVING" : "MOVING";
    }
#endif
};

class ObjectVsBroadPhaseLayerFilterImpl final : public JPH::ObjectVsBroadPhaseLayerFilter {
public:
    bool ShouldCollide(JPH::ObjectLayer layer1, JPH::BroadPhaseLayer layer2) const override {
        if (layer1 == Layers::NON_MOVING) return layer2 == BPLayers::MOVING;
        return true;
    }
};

class ObjectLayerPairFilterImpl final : public JPH::ObjectLayerPairFilter {
public:
    bool ShouldCollide(JPH::ObjectLayer a, JPH::ObjectLayer b) const override {
        if (a == Layers::NON_MOVING) return b == Layers::MOVING;
        return true;
    }
};

// Jolt-Globals (Allocator, Factory, Typen) nur einmal pro Prozess
int s_joltRefs = 0;

void joltAcquire() {
    if (s_joltRefs++ == 0) {
        JPH::RegisterDefaultAllocator();
        JPH::Factory::sInstance = new JPH::Factory();
        JPH::RegisterTypes();
    }
}

void joltRelease() {
    if (--s_joltRefs == 0) {
        JPH::UnregisterTypes();
        delete JPH::Factory::sInstance;
        JPH::Factory::sInstance = nullptr;
    }
}

inline JPH::RVec3 toR(const glm::dvec3& v) { return JPH::RVec3(v.x, v.y, v.z); }

// Drehung aus Achsen (rechts, oben, vorne); alle drei muessen ein Rechtssystem bilden
JPH::Quat quatFromAxes(const glm::dvec3& r, const glm::dvec3& u, const glm::dvec3& f) {
    const JPH::Mat44 m(JPH::Vec4(float(r.x), float(r.y), float(r.z), 0.0f),
                       JPH::Vec4(float(u.x), float(u.y), float(u.z), 0.0f),
                       JPH::Vec4(float(f.x), float(f.y), float(f.z), 0.0f),
                       JPH::Vec4(0.0f, 0.0f, 0.0f, 1.0f));
    return m.GetQuaternion().Normalized();
}

glm::dvec3 col3(const glm::dmat4& m, int c) { return glm::dvec3(m[c]); }

constexpr size_t kMaxTrackBodies = 6000;
constexpr size_t kMaxCarBodies = 4000;
constexpr JPH::uint kMaxBodies = 12000;

inline JPH::Quat toQ(const glm::quat& q) { return JPH::Quat(q.x, q.y, q.z, q.w).Normalized(); }

// Kuerzeste Drehung von +Y auf die Richtung a (normiert): Jolt-Zylinder haben ihre Achse in Y
JPH::Quat quatYTo(const glm::vec3& a) {
    const glm::vec3 c = glm::cross(glm::vec3(0.0f, 1.0f, 0.0f), a);
    const float w = 1.0f + a.y;
    if (w < 1e-5f) return JPH::Quat(1.0f, 0.0f, 0.0f, 0.0f);   // genau -Y: 180 Grad um X
    return JPH::Quat(c.x, c.y, c.z, w).Normalized();
}

// Form und Lage (im Modellraum) eines benannten Modellteils
struct PartShape {
    JPH::ShapeRefC shape;
    glm::dvec3     pos = glm::dvec3(0.0);
    JPH::Quat      rot = JPH::Quat::sIdentity();
};

bool shapeFromPart(const PhysicsPart& p, PartShape& out) {
    out.pos = glm::dvec3(p.center);
    out.rot = toQ(p.rotation);

    if (p.kind == PartKind::Hull && p.points.size() >= 4) {
        std::vector<JPH::Vec3> pts;
        pts.reserve(p.points.size());
        for (const glm::vec3& v : p.points) pts.push_back(JPH::Vec3(v.x, v.y, v.z));
        JPH::ConvexHullShapeSettings settings(pts.data(), static_cast<int>(pts.size()), 0.02f);
        const JPH::ShapeSettings::ShapeResult r = settings.Create();
        if (!r.HasError()) {            // Punkte liegen schon im Modellraum -> Body-Ursprung = Modellursprung
            out.shape = r.Get();
            out.pos = glm::dvec3(0.0);
            out.rot = JPH::Quat::sIdentity();
            return true;
        }
        std::cerr << "[Physik] HULL_ '" << p.name << "': Huelle fehlgeschlagen, nehme die Box." << std::endl;
    }

    if (p.kind == PartKind::Wheel && p.radius > 0.0f) {
        const float halfH = std::max(p.width * 0.5f, 0.01f);
        const float radius = std::max(p.radius, 0.02f);
        const float cr = std::min({ 0.02f, halfH * 0.5f, radius * 0.5f });
        out.shape = new JPH::CylinderShape(halfH, radius, cr);
        out.rot = quatYTo(p.axis);
        return true;
    }

    const glm::vec3 h = glm::max(p.halfExtents, glm::vec3(0.01f));
    const float cr = std::min(0.02f, std::min({ h.x, h.y, h.z }) * 0.5f);
    out.shape = new JPH::BoxShape(JPH::Vec3(h.x, h.y, h.z), cr);
    return true;
}

// Aendert sich dieser Wert, muessen die Collider des Wagens neu gebaut werden
size_t carSignature(const RailWorld& rail, const Train& train, size_t i) {
    const CarConfig& c = rail.train.cars[i];
    const ModelPhysics* mp = train.modelPhysics(c.model);
    size_t h = std::hash<std::string>{}(c.model);
    h = h * 31u + (mp ? mp->parts.size() : 0u);
    h = h * 31u + static_cast<size_t>(std::llround(train.bogieSpacingFor(c) * 1000.0));
    h = h * 31u + static_cast<size_t>(std::llround(std::max(c.length, 1.0f) * 1000.0));
    return h;
}

} // namespace

struct PhysicsWorld::Impl {
    BPLayerInterfaceImpl bpInterface;
    ObjectVsBroadPhaseLayerFilterImpl objVsBp;
    ObjectLayerPairFilterImpl objPair;
    JPH::TempAllocatorImpl temp{ 4 * 1024 * 1024 };
    JPH::JobSystemThreadPool jobs{ JPH::cMaxPhysicsJobs, JPH::cMaxPhysicsBarriers, 1 };
    JPH::PhysicsSystem system;
};

PhysicsWorld::PhysicsWorld() = default;
PhysicsWorld::~PhysicsWorld() { shutdown(); }

bool PhysicsWorld::init() {
    if (m_impl) return true;
    joltAcquire();
    m_impl = std::make_unique<Impl>();
    m_impl->system.Init(kMaxBodies, 0, kMaxBodies, 4096, m_impl->bpInterface, m_impl->objVsBp, m_impl->objPair);
    m_impl->system.SetGravity(JPH::Vec3(0.0f, -9.81f, 0.0f));
    m_trackBuilt = false;
    m_trackRev = 0;
    std::cout << "[Physik] Jolt-Welt bereit." << std::endl;
    return true;
}

void PhysicsWorld::shutdown() {
    if (!m_impl) return;
    clearTracks();
    clearCars();
    m_impl.reset();
    joltRelease();
}

JPH::PhysicsSystem& PhysicsWorld::system() {
    return m_impl->system;   // nur nach init() aufrufen (ready())
}

// ---------------------------------------------------------------------------
void PhysicsWorld::clearTracks() {
    if (!m_impl || m_trackBodies.empty()) { m_trackBodies.clear(); return; }
    JPH::BodyInterface& bi = m_impl->system.GetBodyInterface();
    bi.RemoveBodies(m_trackBodies.data(), static_cast<int>(m_trackBodies.size()));
    bi.DestroyBodies(m_trackBodies.data(), static_cast<int>(m_trackBodies.size()));
    m_trackBodies.clear();
}

void PhysicsWorld::clearCars() {
    if (!m_impl || m_carBodies.empty()) { m_carBodies.clear(); m_carParts.clear(); m_carSig.clear(); return; }
    JPH::BodyInterface& bi = m_impl->system.GetBodyInterface();
    bi.RemoveBodies(m_carBodies.data(), static_cast<int>(m_carBodies.size()));
    bi.DestroyBodies(m_carBodies.data(), static_cast<int>(m_carBodies.size()));
    m_carBodies.clear();
    m_carParts.clear();
    m_carSig.clear();
}

// Spline-Collider: pro Abschnitt (segmentLength) EIN Dreiecksnetz, das dem Gleis-Spline folgt. Querschnitt = geschlossenes Rechteck
// (Spurweite + Schienenkopf breit, 0,16 m dick, Oberkante = Schienenoberkante), alle 2 m ein Querschnitt. Nur Abschnitte im Umkreis.
void PhysicsWorld::buildTracks(const RailWorld& rail, const glm::dvec3& cam) {
    clearTracks();

    // Ursprung neu setzen (auf 1 km gerundet): alle Jolt-Koordinaten bleiben klein
    m_origin = glm::dvec3(std::round(cam.x / 1000.0) * 1000.0, 0.0, std::round(cam.z / 1000.0) * 1000.0);
    m_trackCenter = cam;
    m_builtRadius = trackRadius;
    m_trackRev = rail.revision;
    m_trackBuilt = true;

    JPH::BodyInterface& bi = m_impl->system.GetBodyInterface();
    const double chunkLen = std::max(static_cast<double>(segmentLength), 4.0);
    constexpr double kStep = 2.0;                                   // Abstand der Querschnitte entlang des Splines (m)
    const double halfW = static_cast<double>(gauge) * 0.5 + 0.12;
    constexpr double kThick = 0.16;
    bool warned = false;

    struct Sec { glm::dvec3 p, r, u, f; };

    for (const Track& tr : rail.tracks) {
        if (!tr.valid()) continue;
        const double len = tr.length();
        const int n = std::max(1, static_cast<int>(std::lround(len / chunkLen)));
        const double d = len / n;

        // Nur Abschnitte im Umkreis bearbeiten: grob ueber die Polylinie vorab markieren (statt fuer JEDEN Abschnitt des
        // ganzen Gleises zu samplen, das waere bei langen Strecken sehr teuer)
        std::vector<char> nearSeg(static_cast<size_t>(n), 0);
        {
            const std::vector<glm::dvec3>& poly = tr.polyline();
            const double rr = static_cast<double>(trackRadius) + d;
            double sAcc = 0.0;
            for (size_t i = 0; i < poly.size(); ++i) {
                if (i > 0) sAcc += glm::length(poly[i] - poly[i - 1]);
                if (glm::length(glm::dvec2(poly[i].x - cam.x, poly[i].z - cam.z)) > rr) continue;
                const int k0 = static_cast<int>(sAcc / d);
                for (int kk = std::max(0, k0 - 1); kk <= std::min(n - 1, k0 + 1); ++kk) nearSeg[static_cast<size_t>(kk)] = 1;
            }
        }

        std::vector<Sec> secs;
        for (int k = 0; k < n; ++k) {
            if (m_trackBodies.size() >= kMaxTrackBodies) break;
            if (!nearSeg[static_cast<size_t>(k)]) continue;

            const double s0 = k * d, s1 = (k + 1) * d;
            const int m = std::max(1, static_cast<int>(std::ceil(d / kStep)));
            secs.clear();
            for (int i = 0; i <= m; ++i) {
                const double s = s0 + (s1 - s0) * i / m;
                glm::dvec3 p, f, up;
                tr.sample(s, p, f, &up);
                const double fl = glm::length(f);
                f = fl > 1e-9 ? f / fl : glm::dvec3(0.0, 0.0, 1.0);
                if (std::abs(glm::dot(up, f)) > 0.999) up = glm::dvec3(1.0, 0.0, 0.0);
                const glm::dvec3 r = glm::normalize(glm::cross(up, f));
                const glm::dvec3 u = glm::cross(f, r);
                if (!secs.empty() && glm::length(p - secs.back().p) < 0.05) continue;   // doppelte Punkte (Gleisende) auslassen
                secs.push_back({ p, r, u, f });
            }
            if (secs.size() < 2) continue;
            const Sec& mid = secs[secs.size() / 2];
            if (glm::length(glm::dvec2(mid.p.x - cam.x, mid.p.z - cam.z)) > static_cast<double>(trackRadius) + d) continue;

            // Eckpunkte relativ zum ersten Querschnitt (kleine Zahlen); Koerperlage = erster Querschnitt
            const glm::dvec3 ref = secs.front().p;
            std::vector<glm::dvec3> pos;
            pos.reserve(secs.size() * 4);
            JPH::VertexList verts;
            verts.reserve(secs.size() * 4);
            for (const Sec& c : secs) {
                const glm::dvec3 A = c.p - c.r * halfW;           // oben links
                const glm::dvec3 B = c.p + c.r * halfW;           // oben rechts
                const glm::dvec3 C = B - c.u * kThick;            // unten rechts
                const glm::dvec3 D = A - c.u * kThick;            // unten links
                for (const glm::dvec3& v : { A, B, C, D }) {
                    const glm::dvec3 l = v - ref;
                    pos.push_back(l);
                    verts.push_back(JPH::Float3(static_cast<float>(l.x), static_cast<float>(l.y), static_cast<float>(l.z)));
                }
            }

            JPH::IndexedTriangleList tris;
            tris.reserve(secs.size() * 8 + 4);
            // Dreieck so drehen, dass seine Vorderseite in Richtung "hint" (nach aussen) zeigt
            auto addTri = [&](uint32_t a, uint32_t b, uint32_t c, const glm::dvec3& hint) {
                if (glm::dot(glm::cross(pos[b] - pos[a], pos[c] - pos[a]), hint) < 0.0) std::swap(b, c);
                tris.push_back(JPH::IndexedTriangle(a, b, c));
            };
            auto addQuad = [&](uint32_t a, uint32_t b, uint32_t c, uint32_t e, const glm::dvec3& hint) {
                addTri(a, b, c, hint);
                addTri(a, c, e, hint);
            };
            for (size_t j = 0; j + 1 < secs.size(); ++j) {
                const uint32_t i0 = static_cast<uint32_t>(j * 4), i1 = i0 + 4;
                const Sec& c = secs[j];
                addQuad(i0 + 0, i0 + 1, i1 + 1, i1 + 0, c.u);     // Oberseite
                addQuad(i0 + 1, i0 + 2, i1 + 2, i1 + 1, c.r);     // rechts
                addQuad(i0 + 2, i0 + 3, i1 + 3, i1 + 2, -c.u);    // Unterseite
                addQuad(i0 + 3, i0 + 0, i1 + 0, i1 + 3, -c.r);    // links
            }
            const uint32_t last = static_cast<uint32_t>((secs.size() - 1) * 4);
            addQuad(0, 1, 2, 3, -secs.front().f);                 // Endkappen
            addQuad(last + 0, last + 1, last + 2, last + 3, secs.back().f);

            JPH::MeshShapeSettings ms(verts, tris);
            const JPH::ShapeSettings::ShapeResult res = ms.Create();
            if (res.HasError()) {
                if (!warned) { std::cerr << "[Physik] Spline-Collider konnte nicht gebaut werden: " << res.GetError() << std::endl; warned = true; }
                continue;
            }
            JPH::BodyCreationSettings bcs(res.Get().GetPtr(), toR(ref - m_origin), JPH::Quat::sIdentity(),
                                          JPH::EMotionType::Static, Layers::NON_MOVING);
            const JPH::BodyID id = bi.CreateAndAddBody(bcs, JPH::EActivation::DontActivate);
            if (!id.IsInvalid()) m_trackBodies.push_back(id);
        }
    }
    m_impl->system.OptimizeBroadPhase();
}

// Pro Wagen: die benannten Modellteile (COL_/HULL_/BOGIE_/WHEEL_/PANTO_) als kinematische Bodies.
// Fehlen Kasten- oder Drehgestell-Teile im Modell, gelten die alten Standardformen (Box bzw. zwei Kugeln).
void PhysicsWorld::buildCars(const RailWorld& rail, const Train& train) {
    clearCars();
    if (!train.valid()) return;

    JPH::BodyInterface& bi = m_impl->system.GetBodyInterface();
    const auto& poses = train.cars();
    const size_t n = std::min(poses.size(), rail.train.cars.size());
    for (size_t i = 0; i < n; ++i) {
        const CarConfig& cc = rail.train.cars[i];
        const float len = std::max(cc.length, 1.0f);
        m_carSig.push_back(carSignature(rail, train, i));
        const ModelPhysics* mp = train.modelPhysics(cc.model);

        auto addBody = [&](const JPH::Shape* shape, const glm::dvec3& lp, const JPH::Quat& lr) {
            if (m_carBodies.size() >= kMaxCarBodies) return;
            JPH::BodyCreationSettings bcs(shape, JPH::RVec3(0, 0, 0), JPH::Quat::sIdentity(),
                                          JPH::EMotionType::Kinematic, Layers::MOVING);
            const JPH::BodyID id = bi.CreateAndAddBody(bcs, JPH::EActivation::DontActivate);
            if (id.IsInvalid()) return;
            m_carBodies.push_back(id);
            CarPart cp;
            cp.car = i;
            cp.localPos = lp;
            cp.localRot = lr;
            m_carParts.push_back(cp);
        };

        bool modelBody = false, modelBogie = false;
        if (mp) {
            for (const PhysicsPart& part : mp->parts) {
                if (part.kind == PartKind::Box || part.kind == PartKind::Hull) modelBody = true;
                if (part.kind == PartKind::Bogie) modelBogie = true;
                PartShape ps;
                if (shapeFromPart(part, ps)) addBody(ps.shape.GetPtr(), ps.pos, ps.rot);
            }
        }

        if (!modelBody) {   // Standard-Wagenkasten
            const JPH::ShapeRefC box = new JPH::BoxShape(JPH::Vec3(1.45f, 1.6f, len * 0.5f), 0.05f);
            addBody(box.GetPtr(), glm::dvec3(0.0, 1.8, 0.0), JPH::Quat::sIdentity());
        }
        if (!modelBogie) {  // Standard-Drehgestelle: Kugeln an den Drehgestellpositionen
            const double half = train.bogieSpacingFor(cc) * 0.5;
            const JPH::ShapeRefC ball = new JPH::SphereShape(0.45f);
            addBody(ball.GetPtr(), glm::dvec3(0.0, 0.45, half), JPH::Quat::sIdentity());
            addBody(ball.GetPtr(), glm::dvec3(0.0, 0.45, -half), JPH::Quat::sIdentity());
        }
    }
    m_impl->system.OptimizeBroadPhase();
}

void PhysicsWorld::moveCars(const RailWorld& rail, const Train& train) {
    (void)rail;
    JPH::BodyInterface& bi = m_impl->system.GetBodyInterface();
    const auto& poses = train.cars();

    size_t lastCar = static_cast<size_t>(-1);
    JPH::Quat q = JPH::Quat::sIdentity();
    for (size_t k = 0; k < m_carBodies.size() && k < m_carParts.size(); ++k) {
        const CarPart& cp = m_carParts[k];
        if (cp.car >= poses.size() || m_carBodies[k].IsInvalid()) continue;
        const Train::CarPose& p = poses[cp.car];
        if (cp.car != lastCar) {
            q = quatFromAxes(col3(p.matrix, 0), col3(p.matrix, 1), col3(p.matrix, 2));
            lastCar = cp.car;
        }
        const glm::dvec3 wp = glm::dvec3(p.matrix * glm::dvec4(cp.localPos, 1.0));
        bi.SetPositionAndRotation(m_carBodies[k], toR(wp - m_origin), q * cp.localRot, JPH::EActivation::DontActivate);
    }
}

// ---------------------------------------------------------------------------
void PhysicsWorld::update(const RailWorld& rail, const Train& train, const glm::dvec3& cam, float dt) {
    if (!m_impl) return;

    // Gleise: neu bauen bei Aenderung, bei weitem Wandern der Kamera oder geaendertem Radius
    if (!showTracks) {
        if (!m_trackBodies.empty()) clearTracks();
        m_trackBuilt = false;
    } else {
        const bool moved = glm::length(glm::dvec2(cam.x - m_trackCenter.x, cam.z - m_trackCenter.z)) > trackRadius * 0.3;
        m_sinceBuild += dt;
        // Aenderungen am Gleis (revision) hoechstens 4x pro Sekunde einarbeiten: beim Ziehen im Editor aendert sie sich
        // jedes Bild, und der komplette Neuaufbau (bis 6000 Bodies + BroadPhase) waere sonst jedes Bild faellig.
        const bool revChanged = m_trackRev != rail.revision && m_sinceBuild >= 0.25f;
        if (!m_trackBuilt || revChanged || moved || std::abs(m_builtRadius - trackRadius) > 0.5f) {
            m_sinceBuild = 0.0f;
            const glm::dvec3 oldOrigin = m_origin;
            buildTracks(rail, cam);
            (void)oldOrigin;   // Wagen werden unten mit dem (evtl. neuen) Ursprung sowieso neu positioniert
        }
    }

    // Wagen
    if (!showCars || !train.valid()) {
        if (!m_carBodies.empty()) clearCars();
    } else {
        const size_t carCount = std::min(train.cars().size(), rail.train.cars.size());
        bool rebuild = (m_carSig.size() != carCount);
        if (!rebuild) {
            for (size_t i = 0; i < carCount; ++i)
                if (m_carSig[i] != carSignature(rail, train, i)) { rebuild = true; break; }
        }
        if (rebuild) buildCars(rail, train);
        moveCars(rail, train);
    }

    m_impl->system.Update(std::min(dt, 1.0f / 30.0f), 1, &m_impl->temp, &m_impl->jobs);
}