#pragma once
// ============================================================================
// TSC Engine - Jolt Debug-Renderer (Linien-basiert, OpenGL)
//
// Zeichnet Collider (Chassis-Box, Boden), Constraints (Wheel-Collider/Federung),
// optional Bounding-Boxen und Geschwindigkeiten. Benoetigt Jolt mit
// JPH_DEBUG_RENDERER (CMake: DEBUG_RENDERER_IN_DEBUG_AND_RELEASE=ON). Ohne diese
// Option baut alles trotzdem, available() liefert dann false.
// ============================================================================

#include <Jolt/Jolt.h>
#include <Jolt/Physics/PhysicsSystem.h>
#include <glm/glm.hpp>
#include <memory>

class PhysicsDebugDraw {
public:
    struct Settings {
        bool enabled     = false;
        bool bodies      = true;    // Kollisionsformen als Drahtgitter
        bool constraints = true;    // Wheel-Collider, Federung, Constraints
        bool boundingBox = false;   // AABBs der Bodies
        bool comAxes     = false;   // Schwerpunkt-Achsen
        bool velocity    = false;   // Geschwindigkeitsvektoren
        bool depthTest   = false;   // false = Linien immer sichtbar (auch durch Geometrie)
        bool  customColor = true;   // true = alle Linien in "color"; false = Farben von Jolt (je nach Bewegungsart)
        float color[3]    = { 1.0f, 0.85f, 0.1f };   // RGB 0..1 (Standard: Gelb, auf Gruen, Himmel und Schwarz gut sichtbar)
    };
    Settings settings;

    PhysicsDebugDraw();
    ~PhysicsDebugDraw();

    bool init();        // GL-Kontext muss aktuell sein
    void shutdown();    // vor dem Zerstoeren des GL-Kontexts aufrufen
    bool available() const { return m_impl != nullptr; }

    // Pro Frame nach dem Physik-Update: sammelt die Linien (kamera-relativ, cameraPos in Weltkoordinaten).
    void collect(JPH::PhysicsSystem& system, const glm::dvec3& cameraPos);
    // Zwischen renderer.beginFrame() und renderer.endFrame() aufrufen.
    void render(const glm::mat4& viewProj);

private:
    struct Impl;
    std::unique_ptr<Impl> m_impl;
};