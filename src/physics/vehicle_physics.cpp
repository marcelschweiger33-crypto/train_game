#include "physics/vehicle_physics.h"

#include <Jolt/Physics/Collision/Shape/BoxShape.h>
#include <Jolt/Physics/Body/BodyCreationSettings.h>
#include <Jolt/Physics/Vehicle/WheeledVehicleController.h>
#include <Jolt/Physics/Vehicle/VehicleCollisionTester.h>

#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstring>
#include <iostream>
#include <numeric>
#include <unordered_map>

namespace {

// ---------------------------------------------------------------------------
// Namenserkennung
// ---------------------------------------------------------------------------
std::string toLowerAscii(std::string s) {
    for (char& c : s) if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    return s;
}

bool isLetterByte(char c) {
    const unsigned char u = static_cast<unsigned char>(c);
    return u >= 0x80 || std::isalpha(u) != 0;   // UTF-8-Folgebytes (ae/ue/...) zaehlen als Buchstabe
}

bool containsKeyword(const std::string& lower, const char* kw, bool strict) {
    size_t pos = 0;
    while ((pos = lower.find(kw, pos)) != std::string::npos) {
        if (!strict || pos == 0 || !isLetterByte(lower[pos - 1])) return true;
        ++pos;
    }
    return false;
}

// "buegel", "bügel" (UTF-8, auch Ü-Mischform nach ASCII-Lowercase), "bugel"
const char* const kPantographKeywords[] = { "buegel", "b\xC3\xBCgel", "b\xC3\x9Cgel", "bugel" };

std::vector<std::string> splitPath(const std::string& path) {
    std::vector<std::string> parts;
    size_t start = 0;
    while (true) {
        size_t p = path.find('/', start);
        parts.push_back(path.substr(start, p == std::string::npos ? std::string::npos : p - start));
        if (p == std::string::npos) break;
        start = p + 1;
    }
    return parts;
}

// Naechstliegender passender Node vom Blatt zur Wurzel; key = Pfad bis einschliesslich dieses Nodes.
PartRole resolveRole(const std::string& path, bool strict, std::string& outKey) {
    const std::vector<std::string> parts = splitPath(path);
    for (int i = static_cast<int>(parts.size()) - 1; i >= 0; --i) {
        PartRole r = classifyNodeName(parts[i], strict);
        if (r == PartRole::None) continue;
        outKey.clear();
        for (int k = 0; k <= i; ++k) { if (k) outKey += '/'; outKey += parts[k]; }
        return r;
    }
    return PartRole::None;
}

// ---------------------------------------------------------------------------
// Geometrie-Helfer
// ---------------------------------------------------------------------------
struct Aabb {
    glm::vec3 mn{1e30f};
    glm::vec3 mx{-1e30f};
    bool valid() const { return mn.x <= mx.x; }
    void add(const glm::vec3& p) { mn = glm::min(mn, p); mx = glm::max(mx, p); }
    void merge(const Aabb& o) { if (o.valid()) { add(o.mn); add(o.mx); } }
    glm::vec3 center() const { return (mn + mx) * 0.5f; }
    glm::vec3 size() const { return mx - mn; }
};

Aabb nodeWorldAabb(const ModelNode& n) {
    Aabb box;
    for (int c = 0; c < 8; ++c) {
        glm::vec3 corner((c & 1) ? n.localMax.x : n.localMin.x,
                         (c & 2) ? n.localMax.y : n.localMin.y,
                         (c & 4) ? n.localMax.z : n.localMin.z);
        box.add(glm::vec3(n.transform * glm::vec4(corner, 1.0f)));
    }
    return box;
}

struct Group {
    PartRole role = PartRole::None;
    std::string key;
    std::vector<uint32_t> nodes;
    Aabb box;
};

inline JPH::Vec3 toJolt(const glm::vec3& v) { return JPH::Vec3(v.x, v.y, v.z); }

glm::mat4 toGlm(JPH::Mat44Arg m) {
    glm::mat4 r;
    for (int c = 0; c < 4; ++c) {
        JPH::Vec4 col = m.GetColumn4(c);
        r[c] = glm::vec4(col.GetX(), col.GetY(), col.GetZ(), col.GetW());
    }
    return r;
}

} // namespace

PartRole classifyNodeName(const std::string& name, bool strictWordStart) {
    const std::string lower = toLowerAscii(name);
    if (containsKeyword(lower, "rad", strictWordStart))    return PartRole::Wheel;
    if (containsKeyword(lower, "rahmen", strictWordStart)) return PartRole::Chassis;
    for (const char* kw : kPantographKeywords)
        if (containsKeyword(lower, kw, strictWordStart))   return PartRole::Pantograph;
    return PartRole::None;
}

// ===========================================================================
// Setup
// ===========================================================================
bool TrainVehiclePhysics::setup(JPH::PhysicsSystem& system, const std::vector<ModelNode>& nodes,
                                const VehiclePhysicsConfig& cfg) {
    if (m_system) shutdown();
    m_system = &system;
    m_cfg = cfg;
    m_entries.assign(nodes.size(), Entry());
    m_wheels.clear();
    m_pantos.clear();
    m_hasBody = false;
    m_pantoProgress = 0.0f;

    // ---- 1. Nodes nach Namen in Gruppen einsortieren -----------------------
    std::vector<Group> groups;
    std::unordered_map<std::string, size_t> groupIndex;

    for (uint32_t i = 0; i < nodes.size(); ++i) {
        const ModelNode& n = nodes[i];
        m_entries[i].rest = n.transform;

        std::string key;
        PartRole role = resolveRole(n.path.empty() ? n.name : n.path, cfg.strictWordStart, key);
        if (role == PartRole::None) continue;

        auto it = groupIndex.find(key);
        if (it == groupIndex.end()) {
            it = groupIndex.emplace(key, groups.size()).first;
            Group g; g.role = role; g.key = key;
            groups.push_back(g);
        }
        Group& g = groups[it->second];
        g.nodes.push_back(i);
        g.box.merge(nodeWorldAabb(n));
    }

    Aabb chassisBox, wheelBox;
    int chassisGroups = 0;
    for (const Group& g : groups) {
        if (g.role == PartRole::Chassis) { chassisBox.merge(g.box); ++chassisGroups; }
        if (g.role == PartRole::Wheel)   wheelBox.merge(g.box);
    }
    std::cout << "[Physik] Erkannt: " << chassisGroups << " Rahmen-Gruppe(n), ";
    {
        int w = 0, p = 0;
        for (const Group& g : groups) { if (g.role == PartRole::Wheel) ++w; if (g.role == PartRole::Pantograph) ++p; }
        std::cout << w << " Rad/Raeder, " << p << " Buegel" << std::endl;
    }

    // ---- 2. Fahrtrichtung aus der laengsten horizontalen Chassis-Achse ------
    m_up = glm::vec3(0, 1, 0);
    m_forward = glm::vec3(0, 0, 1);
    if (chassisBox.valid()) {
        glm::vec3 s = chassisBox.size();
        if (s.x > s.z) m_forward = glm::vec3(1, 0, 0);
    }
    m_right = glm::cross(m_up, m_forward);
    const bool fwdIsX = std::abs(m_forward.x) > 0.5f;

    // ---- 3. Stromabnehmer-Anker (unabhaengig von der Physik) ---------------
    for (const Group& g : groups) {
        if (g.role != PartRole::Pantograph) continue;
        Panto p;
        p.pivot = glm::vec3(g.box.center().x, g.box.mn.y, g.box.center().z);
        if (cfg.pantographPivot == PantographPivotMode::NodeOrigin) {
            for (uint32_t ni : g.nodes) {
                if (nodes[ni].path == g.key) {           // der "buegel"-Node selbst hat ein Mesh
                    p.pivot = glm::vec3(nodes[ni].transform[3]);
                    break;
                }
            }
        }
        const int idx = static_cast<int>(m_pantos.size());
        m_pantos.push_back(p);
        for (uint32_t ni : g.nodes) { m_entries[ni].role = PartRole::Pantograph; m_entries[ni].group = idx; }
    }

    // ---- 4. Chassis: Box-Collider + dynamischer Body -----------------------
    if (!chassisBox.valid()) {
        if (wheelBox.valid())
            std::cerr << "[Physik] WARNUNG: Raeder gefunden, aber kein 'rahmen'-Node -> kein Fahrzeug-Setup." << std::endl;
        return !m_pantos.empty();
    }

    // Raeder zuerst vermessen (wird fuer Clamp und Boden gebraucht)
    for (const Group& g : groups) {
        if (g.role != PartRole::Wheel) continue;
        glm::vec3 c = g.box.center(), e = g.box.size();
        Wheel w;
        w.radius = std::max(0.5f * e.y, 0.05f);
        w.width  = std::max(fwdIsX ? e.z : e.x, 0.02f);
        w.restLocal = c;                       // wird unten relativ zum Body gemacht
        const int idx = static_cast<int>(m_wheels.size());
        m_wheels.push_back(w);
        for (uint32_t ni : g.nodes) { m_entries[ni].role = PartRole::Wheel; m_entries[ni].group = idx; }
    }

    // FIX: Chassis-Nodes mussten ihre Rolle bekommen - vorher blieben sie PartRole::None
    // und bewegten sich nie mit dem Physik-Body mit.
    for (const Group& g : groups) {
        if (g.role != PartRole::Chassis) continue;
        for (uint32_t ni : g.nodes) { m_entries[ni].role = PartRole::Chassis; m_entries[ni].group = 0; }
    }

    if (cfg.clampChassisAboveWheelAxis && !m_wheels.empty()) {
        float axisY = 0.0f;
        for (const Wheel& w : m_wheels) axisY += w.restLocal.y;
        axisY /= static_cast<float>(m_wheels.size());
        if (axisY < chassisBox.mx.y - 0.1f) chassisBox.mn.y = std::max(chassisBox.mn.y, axisY);
    }

    m_bodyCenter = chassisBox.center();
    glm::vec3 he = glm::max(chassisBox.size() * 0.5f, glm::vec3(0.05f));
    for (Wheel& w : m_wheels) w.restLocal -= m_bodyCenter;

    JPH::BodyInterface& bi = system.GetBodyInterface();

    const float minHe = std::min(he.x, std::min(he.y, he.z));
    JPH::BodyCreationSettings bcs(new JPH::BoxShape(toJolt(he), std::min(0.05f, minHe * 0.5f)),
                                  JPH::RVec3(m_bodyCenter.x, m_bodyCenter.y, m_bodyCenter.z),
                                  JPH::Quat::sIdentity(), JPH::EMotionType::Dynamic, cfg.movingLayer);
    bcs.mOverrideMassProperties = JPH::EOverrideMassProperties::CalculateInertia;
    bcs.mMassPropertiesOverride.mMass = cfg.chassisMass;
    bcs.mAllowSleeping = false;

    JPH::Body* body = bi.CreateBody(bcs);
    if (!body) { std::cerr << "[Physik] FEHLER: Chassis-Body konnte nicht erzeugt werden (Body-Limit?)." << std::endl; return !m_pantos.empty(); }
    m_bodyId = body->GetID();
    bi.AddBody(m_bodyId, JPH::EActivation::Activate);
    m_hasBody = true;

    // ---- 5. Provisorischer Boden -------------------------------------------
    if (cfg.createGround) {
        const float top = wheelBox.valid() ? wheelBox.mn.y : chassisBox.mn.y;
        JPH::BodyCreationSettings gs(new JPH::BoxShape(JPH::Vec3(1000.0f, 1.0f, 1000.0f)),
                                     JPH::RVec3(m_bodyCenter.x, top - 1.0f, m_bodyCenter.z),
                                     JPH::Quat::sIdentity(), JPH::EMotionType::Static, cfg.nonMovingLayer);
        m_groundId = bi.CreateAndAddBody(gs, JPH::EActivation::DontActivate);
    }

    // ---- 6. Wheel Collider (Jolt WheeledVehicle) ---------------------------
    if (!m_wheels.empty()) {
        const JPH::Vec3 up  = toJolt(m_up);
        const JPH::Vec3 fwd = toJolt(m_forward);

        const float minLen  = 0.02f;
        const float maxLen  = minLen + cfg.suspensionTravel;
        const float restLen = 0.5f * (minLen + maxLen);

        JPH::VehicleConstraintSettings vs;
        vs.mUp = up;
        vs.mForward = fwd;

        float avgRadius = 0.0f;
        for (const Wheel& w : m_wheels) {
            JPH::WheelSettingsWV* ws = new JPH::WheelSettingsWV;
            // Mount-Punkt liegt restLen ueber der Radmitte (Aufhaengung zeigt nach unten)
            ws->mPosition = toJolt(w.restLocal + m_up * restLen);
            ws->mSuspensionDirection = -up;
            ws->mSteeringAxis = up;
            ws->mWheelUp = up;
            ws->mWheelForward = fwd;
            ws->mSuspensionMinLength = minLen;
            ws->mSuspensionMaxLength = maxLen;
            ws->mSuspensionSpring.mFrequency = cfg.suspensionFrequency;
            ws->mSuspensionSpring.mDamping = cfg.suspensionDamping;
            ws->mRadius = w.radius;
            ws->mWidth = w.width;
            ws->mInertia = 0.5f * cfg.wheelMass * w.radius * w.radius;
            ws->mMaxSteerAngle = 0.0f;                 // Schienenfahrzeug: keine Lenkung
            ws->mMaxBrakeTorque = cfg.maxBrakeTorque;
            ws->mMaxHandBrakeTorque = cfg.maxHandBrakeTorque;
            vs.mWheels.push_back(ws);
            avgRadius += w.radius;
        }
        avgRadius /= static_cast<float>(m_wheels.size());

        // Achsen bilden: Raeder mit (fast) gleicher Laengsposition = eine Achse, je zwei = ein Differential
        const int n = static_cast<int>(m_wheels.size());
        std::vector<int> order(n);
        std::iota(order.begin(), order.end(), 0);
        auto fwdOf = [&](int i) { return glm::dot(m_wheels[i].restLocal, m_forward); };
        auto latOf = [&](int i) { return glm::dot(m_wheels[i].restLocal, m_right); };
        std::sort(order.begin(), order.end(), [&](int a, int b) { return fwdOf(a) < fwdOf(b); });

        std::vector<JPH::VehicleDifferentialSettings> diffs;
        const float tol = 0.5f * avgRadius;
        for (int i = 0; i < n;) {
            int j = i + 1;
            while (j < n && fwdOf(order[j]) - fwdOf(order[i]) < tol) ++j;
            std::vector<int> axle(order.begin() + i, order.begin() + j);
            std::sort(axle.begin(), axle.end(), [&](int a, int b) { return latOf(a) < latOf(b); });
            for (size_t k = 0; k < axle.size(); k += 2) {
                JPH::VehicleDifferentialSettings d;
                d.mLeftWheel  = axle[k];
                d.mRightWheel = (k + 1 < axle.size()) ? axle[k + 1] : -1;
                diffs.push_back(d);
            }
            i = j;
        }

        JPH::WheeledVehicleControllerSettings* ctrl = new JPH::WheeledVehicleControllerSettings;
        ctrl->mEngine.mMaxTorque = cfg.maxEngineTorque;
        // FIX: Jolt-Defaults (Inertia 0.5, Kupplung 10) sind fuer ~500 Nm ausgelegt. Bei 12000 Nm
        // dreht der Motor sonst sofort hoch und die Kupplung rutscht -> Drehmoment proportional skalieren.
        {
            const float torqueScale = std::max(1.0f, cfg.maxEngineTorque / 500.0f);
            ctrl->mEngine.mInertia *= torqueScale;
            ctrl->mTransmission.mClutchStrength *= torqueScale;
        }
        ctrl->mTransmission.mMode = JPH::ETransmissionMode::Auto;
        ctrl->mDifferentials.resize(diffs.size());
        for (size_t i = 0; i < diffs.size(); ++i) {
            ctrl->mDifferentials[i] = diffs[i];
            ctrl->mDifferentials[i].mEngineTorqueRatio = 1.0f / static_cast<float>(diffs.size());
        }
        vs.mController = ctrl;

        m_constraint = new JPH::VehicleConstraint(*body, vs);
        m_constraint->SetVehicleCollisionTester(new JPH::VehicleCollisionTesterRay(cfg.movingLayer, up));
        system.AddConstraint(m_constraint);
        system.AddStepListener(m_constraint);
    }

    std::cout << "[Physik] Chassis-Box " << he.x * 2 << " x " << he.y * 2 << " x " << he.z * 2
              << " m, " << m_wheels.size() << " Wheel-Collider, Fahrtrichtung "
              << (fwdIsX ? "+X" : "+Z") << std::endl;
    return true;
}

void TrainVehiclePhysics::shutdown() {
    if (!m_system) return;
    JPH::BodyInterface& bi = m_system->GetBodyInterface();
    if (m_constraint) {
        m_system->RemoveStepListener(m_constraint);
        m_system->RemoveConstraint(m_constraint);
        m_constraint = nullptr;
    }
    if (!m_bodyId.IsInvalid())   { bi.RemoveBody(m_bodyId);   bi.DestroyBody(m_bodyId); }
    if (!m_groundId.IsInvalid()) { bi.RemoveBody(m_groundId); bi.DestroyBody(m_groundId); }
    m_bodyId = JPH::BodyID();
    m_groundId = JPH::BodyID();
    m_hasBody = false;
    m_system = nullptr;
}

// ===========================================================================
// Laufzeit
// ===========================================================================
void TrainVehiclePhysics::setDriverInput(float throttle, float brake, float handBrake) {
    if (!m_constraint) return;
    auto* c = static_cast<JPH::WheeledVehicleController*>(m_constraint->GetController());
    c->SetDriverInput(glm::clamp(throttle, -1.0f, 1.0f), 0.0f, glm::clamp(brake, 0.0f, 1.0f), handBrake);
}

float TrainVehiclePhysics::speed() const {
    if (!m_hasBody || !m_system) return 0.0f;
    JPH::Vec3 v = m_system->GetBodyInterface().GetLinearVelocity(m_bodyId);
    return v.GetX() * m_forward.x + v.GetY() * m_forward.y + v.GetZ() * m_forward.z;
}

glm::vec3 TrainVehiclePhysics::position() const {
    if (!m_hasBody || !m_system) return glm::vec3(0.0f);
    JPH::Vec3 p = JPH::Vec3(m_system->GetBodyInterface().GetCenterOfMassPosition(m_bodyId));
    return glm::vec3(p.GetX(), p.GetY(), p.GetZ());
}

void TrainVehiclePhysics::update(std::vector<ModelNode>& nodes, float dt) {
    // Pantograph-Fortschritt (0 = eingeklappt, 1 = ausgefahren), weich eingeblendet
    const float target = m_pantoTarget ? 1.0f : 0.0f;
    const float step = m_cfg.pantographSpeed * dt;
    m_pantoProgress += glm::clamp(target - m_pantoProgress, -step, step);
    const float eased = m_pantoProgress * m_pantoProgress * (3.0f - 2.0f * m_pantoProgress);
    const float panAngle = glm::radians(m_cfg.pantographRaiseAngleDeg) * eased;

    // Aktuelle Body-Transformation (Identitaet, falls keine Physik)
    glm::mat4 B(1.0f);
    glm::mat4 invBodyRest(1.0f);
    if (m_hasBody) {
        JPH::BodyInterface& bi = m_system->GetBodyInterface();
        JPH::Vec3 pos = JPH::Vec3(bi.GetCenterOfMassPosition(m_bodyId));
        JPH::Quat rot = bi.GetRotation(m_bodyId);
        B = toGlm(JPH::Mat44::sRotationTranslation(rot, pos));
        invBodyRest = glm::translate(glm::mat4(1.0f), -m_bodyCenter);
    }

    // Rad-Transforms (relativ zum Body, inkl. Federung + Drehung um die Achse)
    std::vector<glm::mat4> wheelMat(m_wheels.size(), glm::mat4(1.0f));
    if (m_constraint) {
        const JPH::Vec3 right = toJolt(m_right), up = toJolt(m_up);
        for (size_t i = 0; i < m_wheels.size(); ++i) {
            glm::mat4 wl = toGlm(m_constraint->GetWheelLocalTransform(static_cast<JPH::uint>(i), right, up));
            wheelMat[i] = B * wl * glm::translate(glm::mat4(1.0f), -m_wheels[i].restLocal) * invBodyRest;
        }
    }

    const size_t count = std::min(nodes.size(), m_entries.size());
    for (size_t i = 0; i < count; ++i) {
        const Entry& e = m_entries[i];
        // FIX: setTransform() statt direkter Zuweisung (aktualisiert Bounds/Culling/Dirty-Flags)
        switch (e.role) {
            case PartRole::Wheel:
                nodes[i].setTransform(m_constraint ? wheelMat[e.group] * e.rest : B * invBodyRest * e.rest);
                break;
            case PartRole::Chassis:
                nodes[i].setTransform(B * invBodyRest * e.rest);
                break;
            case PartRole::Pantograph: {
                const glm::vec3& pv = m_pantos[e.group].pivot;
                glm::mat4 rot = glm::rotate(glm::mat4(1.0f), panAngle, m_right);   // Klappachse = Querachse
                nodes[i].setTransform(B * glm::translate(glm::mat4(1.0f), pv - m_bodyCenter) * rot *
                                      glm::translate(glm::mat4(1.0f), -pv) * e.rest);
                break;
            }
            case PartRole::None:
                if (m_cfg.otherNodesFollowChassis && m_hasBody) nodes[i].setTransform(B * invBodyRest * e.rest);
                break;
        }
    }
}