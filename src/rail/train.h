#pragma once
// ============================================================================
// Zug auf Schienen: eindimensionale Physik entlang eines Gleisnetzes (kein Jolt).
//
//  - Zustand: Gleis, Strecke s der Zugspitze, Fahrtrichtung, Geschwindigkeit (m/s, + = vorwaerts)
//  - Kraefte: Zugkraft (Anfahrzugkraft, Leistung/v, Haftreibung), Bremse, Roll-/Luft-/Kurvenwiderstand,
//             Hangabtrieb. Steigung und Kurvenradius werden pro WAGEN (massengewichtet) ausgewertet.
//  - Fahrschalter/Bremse wirken mit Verzoegerung (Zugkraftaufbau, Bremsaufbau/-loesen) -> kein Ruck
//  - Wagen: je zwei Drehgestelle auf der Schiene; Pose aus zwei Punkten auf dem Spline
//  - Gleisnetz: Fahrt ueber Gleisenden, Verbindungen und Weichen (RailWorld::nextTrack)
//  - Darstellung: Posen werden um den Rest des festen Physikschritts extrapoliert (kein Mikroruckeln)
// ============================================================================

#include <string>
#include <unordered_map>
#include <vector>

#include <glm/glm.hpp>

#include "rail/track.h"
#include "renderer/renderer.h"

class Train {
public:
    struct CarPose {
        glm::dmat4  matrix = glm::dmat4(1.0);   // Weltmatrix des Wagens (Mitte, Front = +Z)
        glm::dvec3  a = glm::dvec3(0.0);        // vorderes Drehgestell (fuer die Editor-Anzeige)
        glm::dvec3  b = glm::dvec3(0.0);        // hinteres Drehgestell
        std::string model;
    };

    // Stellt den Zug auf das Startgleis / die Startposition aus der RailWorld, Geschwindigkeit 0
    void reset(const RailWorld& world);

    // throttle -1..1 (negativ = rueckwaerts), brake 0..1 (Sollwerte; die Wirkung baut sich zeitlich auf)
    void setInput(float throttle, float brake);

    // Pro Frame. Rechnet intern in festen Schritten (stabil bei schwankender Framerate).
    void update(const RailWorld& world, float dt);

    // Laedt fehlende Wagenmodelle. Vor Renderer::beginFrame() aufrufen.
    void ensureModels(Renderer& renderer, const RailWorld& world, const std::string& baseDir);
    void draw(Renderer& renderer) const;

    bool   valid() const { return m_valid; }
    int    trackIndex() const { return m_track; }
    double speed() const { return m_speed; }       // m/s
    double position() const { return m_s; }        // Strecke der Zugspitze auf dem aktuellen Gleis (trackIndex())
    double length() const { return m_length; }
    double mass() const { return m_mass; }
    float  throttle() const { return m_throttle; }
    float  brake() const { return m_brake; }

    // Anzeige (Fahrpult): Fahrtrichtung und Kraefte der letzten Rechnung
    double tractiveForce() const { return m_driveForce; }   // N, + = in Fahrtrichtung (vorne)
    double gradient() const { return m_gradient; }          // massengewichtete Steigung unter dem Zug, 0.01 = 1 % (bergauf +)
    double curveResistance() const { return m_curveForce; } // N, zusaetzlicher Widerstand durch Kurven
    // Empfohlene Hoechstgeschwindigkeit (m/s) aus Kurvenradius und Ueberhoehung unter dem Zug (1e9 = unbegrenzt)
    double curveLimit() const { return m_curveLimit; }
    // Kleinste empfohlene Kurvengeschwindigkeit (m/s) auf den naechsten `dist` Metern voraus und die Entfernung dorthin.
    // 1e9 = keine Kurve in Sicht. Folgt Weichen entsprechend ihrer Stellung.
    double curveLimitAhead(const RailWorld& world, double dist, double* atDistance = nullptr) const;

    // Fuehrerstand: Zugspitze, Augenhoehe ueber der Schiene, Blickrichtung
    bool frontPose(glm::dvec3& pos, glm::dvec3& fwd) const;

    const std::vector<CarPose>& cars() const { return m_poses; }

    // Fahrtrichtung auf dem aktuellen Gleis: +1 = Fahrt entspricht wachsendem s, -1 = fallendem s
    int direction() const { return m_dir; }

    // Teilstueck des Weges voraus (folgt Verbindungen und Weichen): Gleis, Strecke s0 -> s1 in Laufrichtung w,
    // d0 = Abstand des Stueckanfangs von der Zugspitze (m).
    struct PathSeg { int track = -1; double s0 = 0.0, s1 = 0.0; int w = 1; double d0 = 0.0; };
    void pathAhead(const RailWorld& world, double dist, std::vector<PathSeg>& out) const;

    // Physik-Teile des Wagenmodells (COL_, HULL_, BOGIE_, WHEEL_, PANTO_ ...). nullptr = Modell unbekannt oder leer.
    const ModelPhysics* modelPhysics(const std::string& model) const;
    // Wirksamer Drehgestellabstand: aus den BOGIE_-Teilen des Modells, sonst aus der Konfiguration
    double bogieSpacingFor(const CarConfig& car) const;

private:
    // Ort auf dem Gleisnetz: Gleis, Strecke s, Laufrichtung w (+1 = wachsendes s, -1 = fallendes s)
    struct TrackPos {
        int track = -1; double s = 0.0; int w = 1;
        TrackPos() = default;
        TrackPos(int t, double s_, int w_) : track(t), s(s_), w(w_) {}
    };
    // Von p aus dist Meter in Laufrichtung p.w ueber Gleisenden/Weichen weiterlaufen. false = Prellbock erreicht (out liegt dann am Ende).
    // `out` darf dieselbe Variable wie `p` sein (p wird als Kopie uebergeben).
    static bool walk(const RailWorld& world, TrackPos p, double dist, TrackPos& out);
    static double spacingOf(const CarConfig& car, const ModelPhysics* mp);

    bool updateConfig(const RailWorld& world);                              // Laenge, Masse, gueltig? (ohne Posen)
    void evaluate(const RailWorld& world);                                  // Steigung, Kurvenwiderstand, Kurventempo unter dem Zug
    void buildPoses(const RailWorld& world, const TrackPos& front, int dir); // Wagenposen aus Spitze + Fahrtrichtung
    void refreshView(const RailWorld& world, double extrapolate);           // Posen um extrapolate Sekunden vorausgerechnet
    void step(const RailWorld& world, double h);

    bool   m_valid = false;
    int    m_track = -1;
    double m_s = 0.0;
    int    m_dir = 1;          // +1: Fahrtrichtung (vorne) entspricht wachsendem s auf m_track, -1: fallendem s
    double m_speed = 0.0;
    float  m_throttle = 0.0f;  // Sollwert
    float  m_brake = 0.0f;     // Sollwert
    double m_throttleEff = 0.0;   // wirksame Fahrstufe (mit Zugkraftaufbau)
    double m_brakeEff = 0.0;      // wirksamer Bremsdruck (mit Aufbau-/Loesezeit)
    double m_acc = 0.0;
    double m_evalTravel = 0.0;    // Fahrweg seit der letzten Gleisauswertung
    double m_driveForce = 0.0, m_curveForce = 0.0, m_gradient = 0.0, m_curveLimit = 1.0e9;
    double m_length = 0.0;
    double m_mass = 1.0;
    double m_poweredMass = 0.0;
    glm::dvec3 m_frontPos = glm::dvec3(0.0);
    glm::dvec3 m_frontFwd = glm::dvec3(0.0, 0.0, 1.0);

    std::vector<CarPose> m_poses;
    std::unordered_map<std::string, std::vector<ModelNode>> m_models;
    std::unordered_map<std::string, ModelPhysics> m_physics;
};