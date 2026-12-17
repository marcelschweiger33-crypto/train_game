#pragma once
// ============================================================================
// TSC Engine - Physik-Welt (Jolt) fuer die Physik-Anzeige
//
// Der Zug faehrt weiterhin mit der eigenen Schienenphysik (rail/train.cpp). Diese Klasse spiegelt
// Gleise und Wagen als Jolt-Collider, damit PhysicsDebugDraw etwas zum Zeichnen hat:
//
//   - Gleise : Spline-Collider = je Abschnitt ein statisches Dreiecksnetz, das exakt dem Gleis-Spline folgt (Kurven, Steigung,
//              Ueberhoehung); nur im Umkreis um die Kamera, wird bei Bedarf neu gebaut
//   - Wagen  : kinematische Bodies pro Wagen. Enthaelt das Wagenmodell Teile mit Namens-Kuerzel
//              (COL_ Box, HULL_ konvexe Huelle, BOGIE_, WHEEL_ Zylinder, PANTO_ Box; siehe renderer/model_physics.h),
//              werden genau diese Teile als Collider gebaut. Fehlt etwas, gilt der alte Standard:
//              ein Wagenkasten (Box) und je eine Kugel pro Drehgestell.
//
// Alle Jolt-Koordinaten sind relativ zu origin() (Welt - origin), damit auch weit vom Ursprung entfernt
// nichts zittert, egal ob Jolt mit float oder double gebaut wurde. Fuer den Debug-Draw also
// (Kameraposition - origin()) uebergeben.
//
// Die Object-Layer (Layers::NON_MOVING / MOVING) passen zu VehiclePhysicsConfig in vehicle_physics.h.
// ============================================================================

#include <Jolt/Jolt.h>
#include <Jolt/Physics/PhysicsSystem.h>
#include <Jolt/Physics/Body/BodyID.h>

#include <glm/glm.hpp>

#include <cstdint>
#include <memory>
#include <vector>

#include "rail/track.h"
#include "rail/train.h"

namespace Layers {
    static constexpr JPH::ObjectLayer NON_MOVING = 0;
    static constexpr JPH::ObjectLayer MOVING     = 1;
    static constexpr JPH::ObjectLayer NUM_LAYERS = 2;
}

class PhysicsWorld {
public:
    PhysicsWorld();
    ~PhysicsWorld();
    PhysicsWorld(const PhysicsWorld&) = delete;
    PhysicsWorld& operator=(const PhysicsWorld&) = delete;

    bool init();        // false = Jolt-Start fehlgeschlagen (alles andere ist dann ein No-Op)
    void shutdown();    // vor dem Beenden aufrufen
    bool ready() const { return m_impl != nullptr; }

    // Pro Frame: Gleis-Collider um die Kamera und Wagen-Collider auf den Stand der Schienenphysik bringen
    // und einen Physik-Schritt ausfuehren.
    void update(const RailWorld& rail, const Train& train, const glm::dvec3& cameraPos, float dt);

    // Gleis-Collider beim naechsten update() neu bauen (z.B. nach Map-Wechsel)
    void invalidateTracks() { m_trackRev = 0; m_trackBuilt = false; }

    // Wird gebraucht fuer PhysicsDebugDraw::collect()
    JPH::PhysicsSystem& system();
    glm::dvec3 origin() const { return m_origin; }

    int trackBodyCount() const { return static_cast<int>(m_trackBodies.size()); }
    int carBodyCount() const { return static_cast<int>(m_carBodies.size()); }

    // Einstellungen (zur Laufzeit aenderbar)
    float trackRadius   = 250.0f;   // Gleis-Collider nur im Umkreis um die Kamera (m)
    float segmentLength = 32.0f;    // Laenge eines Spline-Collider-Abschnitts (m); kleiner = mehr Bodies, aber feiner zu bauen
    float gauge         = 1.435f;   // Spurweite (Breite des Colliders = Spurweite + Schienenkopf)
    bool  showTracks    = true;
    bool  showCars      = true;

private:
    struct Impl;
    std::unique_ptr<Impl> m_impl;

    std::vector<JPH::BodyID> m_trackBodies;
    // Ein Eintrag pro Collider-Teil eines Wagens. m_carBodies und m_carParts sind gleich indiziert.
    struct CarPart {
        size_t     car = 0;                       // Index des Wagens
        glm::dvec3 localPos = glm::dvec3(0.0);    // Lage im Wagen-/Modellraum
        JPH::Quat  localRot = JPH::Quat::sIdentity();
    };
    std::vector<JPH::BodyID> m_carBodies;     // alle Wagen-Collider
    std::vector<CarPart>     m_carParts;
    std::vector<size_t>      m_carSig;        // pro Wagen: Modell, Teile, Drehgestellabstand, Laenge (aendert sich -> neu bauen)
    uint32_t   m_trackRev = 0;
    bool       m_trackBuilt = false;
    bool       m_hadTracks = false;
    glm::dvec3 m_origin = glm::dvec3(0.0);
    glm::dvec3 m_trackCenter = glm::dvec3(0.0);
    float      m_builtRadius = 0.0f;
    float      m_sinceBuild = 0.0f;   // Sekunden seit dem letzten Aufbau der Gleis-Collider (Bremse beim Ziehen im Editor)

    void clearTracks();
    void clearCars();
    void buildTracks(const RailWorld& rail, const glm::dvec3& cam);
    void buildCars(const RailWorld& rail, const Train& train);
    void moveCars(const RailWorld& rail, const Train& train);
};