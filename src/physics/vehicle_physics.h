#pragma once
// ============================================================================
// TSC Engine - automatisches Fahrzeug-Physik-Setup anhand von Node-Namen
//
//   "rad"     -> Wheel Collider  (Jolt WheeledVehicle, Rad dreht + federt)
//   "rahmen"  -> Box Collider    (Chassis / Haupt-Kollisionskoerper)
//   "buegel"  -> Anker fuer die Stromabnehmer-(Pantograph-)Animation
//
// Die Suche ist case-insensitive und arbeitet auf dem Node-Pfad
// ("Zug/Drehgestell/Rad_VL"): der naechstliegende Node (vom Blatt Richtung
// Wurzel) mit passendem Namen bestimmt, zu welchem Teil ein Mesh gehoert.
// ============================================================================

#include "renderer/renderer.h"

#include <Jolt/Jolt.h>
#include <Jolt/Physics/PhysicsSystem.h>
#include <Jolt/Physics/Body/BodyID.h>
#include <Jolt/Physics/Vehicle/VehicleConstraint.h>

#include <glm/glm.hpp>
#include <cstdint>
#include <string>
#include <vector>

enum class PartRole { None, Wheel, Chassis, Pantograph };

// Ordnet einen einzelnen Node-Namen einer Rolle zu (Prioritaet: rad > rahmen > buegel).
// strictWordStart = true: Suchbegriff muss am Namensanfang oder nach einem Nicht-Buchstaben
// stehen ("Rad_01", "Zug.Rad" ja - "Grad", "Fensterrahmen" nein).
PartRole classifyNodeName(const std::string& name, bool strictWordStart = true);

enum class PantographPivotMode {
    BoundsBottom,   // Mitte der Unterkante der Bounding-Box (robust, Standard)
    NodeOrigin      // Ursprung des "buegel"-Nodes selbst (wenn im Modell sauber gesetzt)
};

struct VehiclePhysicsConfig {
    // Object-Layer aus main.cpp (Layers::MOVING / Layers::NON_MOVING)
    JPH::ObjectLayer movingLayer    = 1;
    JPH::ObjectLayer nonMovingLayer = 0;

    bool  strictWordStart = true;

    // Chassis
    float chassisMass = 40000.0f;      // kg
    bool  clampChassisAboveWheelAxis = true; // Box-Unterkante nicht unter die Radachse ziehen
    bool  otherNodesFollowChassis    = false; // nicht klassifizierte Meshes fahren mit

    // Raeder / Federung
    float wheelMass            = 400.0f;  // kg (nur fuer Traegheitsmoment)
    float suspensionTravel     = 0.12f;   // m Federweg
    float suspensionFrequency  = 2.0f;    // Hz
    float suspensionDamping    = 0.6f;
    float maxEngineTorque      = 12000.0f; // Nm
    float maxBrakeTorque       = 15000.0f; // Nm je Rad
    float maxHandBrakeTorque   = 20000.0f; // Nm je Rad

    // Stromabnehmer
    float pantographRaiseAngleDeg = 35.0f; // Vorzeichen aendern, falls er in die falsche Richtung klappt
    float pantographSpeed         = 0.5f;  // 1/s  (0.5 = 2 s bis oben)
    PantographPivotMode pantographPivot = PantographPivotMode::BoundsBottom;

    // Provisorischer Boden (Oberkante = Unterkante der Raeder). Durch echten Gleis-Collider ersetzen!
    bool  createGround = true;
};

class TrainVehiclePhysics {
public:
    // Durchsucht die Nodes, legt Body/Vehicle/Boden an. Gibt true zurueck, wenn ein Chassis
    // (Physik) oder mindestens ein Stromabnehmer (nur Animation) gefunden wurde.
    bool setup(JPH::PhysicsSystem& system, const std::vector<ModelNode>& nodes,
               const VehiclePhysicsConfig& cfg = VehiclePhysicsConfig());
    void shutdown();   // vor JPH::UnregisterTypes() aufrufen

    // Vor jedem physicsSystem.Update(): throttle -1..1, brake 0..1
    void setDriverInput(float throttle, float brake, float handBrake = 0.0f);

    void setPantographRaised(bool raised) { m_pantoTarget = raised; }
    bool isPantographRaised() const { return m_pantoTarget; }

    // Pro Frame: Pantograph-Animation + Physik-Transforms in die Render-Nodes schreiben.
    void update(std::vector<ModelNode>& nodes, float dt);

    bool  hasBody() const  { return m_hasBody; }
    int   wheelCount() const { return static_cast<int>(m_wheels.size()); }
    int   pantographCount() const { return static_cast<int>(m_pantos.size()); }
    float speed() const;   // m/s entlang der Fahrtrichtung
    glm::vec3 position() const;   // aktuelle Chassis-Mitte (Weltkoordinaten), (0,0,0) ohne Body

private:
    struct Entry   { PartRole role = PartRole::None; int group = -1; glm::mat4 rest = glm::mat4(1.0f); };
    struct Wheel   { glm::vec3 restLocal = glm::vec3(0.0f); float radius = 0.5f; float width = 0.2f; };
    struct Panto   { glm::vec3 pivot = glm::vec3(0.0f); };

    JPH::PhysicsSystem* m_system = nullptr;
    VehiclePhysicsConfig m_cfg;

    std::vector<Entry> m_entries;   // 1:1 zu den ModelNodes
    std::vector<Wheel> m_wheels;    // Reihenfolge = Wheel-Index im Jolt-Constraint
    std::vector<Panto> m_pantos;

    JPH::BodyID m_bodyId;
    JPH::BodyID m_groundId;
    JPH::Ref<JPH::VehicleConstraint> m_constraint;
    bool m_hasBody = false;

    glm::vec3 m_bodyCenter = glm::vec3(0.0f);
    glm::vec3 m_forward = glm::vec3(0, 0, 1);
    glm::vec3 m_up      = glm::vec3(0, 1, 0);
    glm::vec3 m_right   = glm::vec3(1, 0, 0);   // = cross(up, forward)

    bool  m_pantoTarget   = false;
    float m_pantoProgress = 0.0f;
};