#pragma once
// ============================================================================
// Gleis-System: Gleise sind Splines durch Kontrollpunkte (Catmull-Rom).
//
//  Track      ein Gleis (Punkte, Ueberhoehung, Gleismodell, Laengen-Tabelle fuer "Position bei Strecke s")
//  RailWorld  alle Gleise + Gleisnetz (Weichen) + Zug-Konfiguration einer Map, gespeichert in <mapordner>/rail.json
//  RailScene  stellt das Gleismodell als Instancing entlang der Gleise dar (nur um die Kamera)
//
// Gleisnetz: Enden mehrerer Gleise, die (fast) am selben Punkt liegen, bilden automatisch eine Verbindung.
//   2 Enden = einfache Verbindung, 3 oder mehr Enden = Weiche (Stammgleis + Abzweige, umstellbar).
//
// Gleismodell (.glb): Mitte des Stuecks im Ursprung, Laenge entlang +Z (= pieceLength Meter),
// Oben = +Y. Schienen als LOD 0, Schwellen als LOD 1 (siehe Renderer::loadGlbModel).
// ============================================================================

#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

#include <glm/glm.hpp>

#include "renderer/renderer.h"

// Beschreibung eines Gleisbogens: Uebergangsbogen (Klothoide) - Kreisbogen - Uebergangsbogen.
// Die Kruemmung steigt im Uebergangsbogen linear von 0 auf 1/R, die Ueberhoehung wird im gleichen Verlauf
// aufgebaut. Dadurch gibt es keinen Knick in der Kruemmung und keinen Ruck an Bogenanfang/-ende.
struct CurveSpec {
    double radius       = 300.0;   // Kreisbogenradius in m (mind. 10)
    double angleDeg     = 45.0;    // Gesamtwinkel der Richtungsaenderung in Grad
    double transition   = -1.0;    // Laenge je Uebergangsbogen in m: < 0 = automatisch (R/6, 20..120 m), 0 = keiner
    bool   right        = true;    // Rechtskurve (true) oder Linkskurve
    double grade        = 0.0;     // Steigung auf dem Bogen (0.01 = 1 %)
    float  bankDeg      = 0.0f;    // Ueberhoehung im Vollbogen in Grad (0 = keine)
    float  designSpeedKmh = 0.0f;  // > 0: Ueberhoehung automatisch aus Radius und Geschwindigkeit (ueberschreibt bankDeg)
    double spacing      = 5.0;     // Abstand der erzeugten Kontrollpunkte (wird bei kleinen Radien verkleinert)
};

// Ecken abrunden (Kurvenplaner): Eckpunkte (Tangentenpolygon) werden zu Uebergangsbogen - Kreisbogen - Uebergangsbogen.
// Der Bogen beginnt VOR der Ecke und endet HINTER ihr (Tangentenlaenge), die Ecke selbst liegt nicht mehr auf dem Gleis.
// Ist zwischen zwei Ecken nicht genug Platz, wird der Radius so weit verkleinert, wie es noetig ist (Warnung ab minRadius).
struct RoundSpec {
    double radius          = 300.0;   // Wunschradius in m
    double minRadius       = 150.0;   // darunter gilt der Bogen als zu eng (nur Meldung, der Bogen wird trotzdem gebaut)
    double hardMinRadius   = 40.0;    // kleiner wird nie gebaut; passt auch das nicht, bleibt die Ecke eckig (impossible)
    double transition      = -1.0;    // wie CurveSpec::transition (< 0 = R/6, 20..120 m; 0 = keiner)
    float  bankDeg         = 0.0f;    // Ueberhoehung im Vollbogen
    float  designSpeedKmh  = 0.0f;    // > 0: Ueberhoehung automatisch (ueberschreibt bankDeg)
    double spacing         = 5.0;     // Punktabstand auf dem Bogen
    double straightSpacing = 20.0;    // Punktabstand auf den Geraden
    double ignoreBelowDeg  = 1.0;     // Ecken mit kleinerem Knickwinkel bleiben einfache Punkte
    double minStraight     = 0.0;     // Mindestlaenge der Geraden zwischen zwei Boegen in m
};

struct RoundCorner {
    int    vertex        = 0;         // Index der Ecke im Entwurfspolygon
    double deflectionDeg = 0.0;       // Knickwinkel (Richtungsaenderung) in Grad
    double radius        = 0.0;       // tatsaechlich gebauter Radius (0 = Ecke blieb eckig)
    double tangent       = 0.0;       // Tangentenlaenge: so weit vor/hinter der Ecke beginnt/endet der Bogen
    bool   reduced       = false;     // Radius musste verkleinert werden
    bool   tooTight      = false;     // kleiner als RoundSpec::minRadius
    bool   impossible    = false;     // Ecke blieb eckig (zu wenig Platz oder Knick > 170 Grad)
};

struct RoundReport {
    std::vector<RoundCorner> corners; // nur Ecken, die abgerundet werden sollten
    int    rounded = 0;               // Anzahl gebauter Boegen
    int    tight = 0;                 // davon zu eng
    int    impossible = 0;            // Ecken, die eckig blieben
    double minRadius = 1.0e9;         // kleinster gebauter Radius
};

struct Track {
    std::string name        = "Gleis";
    std::string model;                    // ALT: .glb eines Gleisstuecks (starre Stuecke), relativ zum exe-Ordner. Nur genutzt, wenn railModel und sleeperModel leer sind.
    float       pieceLength = 5.0f;       // ALT: Laenge des Modells in Metern

    // NEU: zwei getrennte Modelle. Die gerade Schiene wird entlang des Gleispfads VERBOGEN (Kurven, Steigung, Ueberhoehung),
    // die Schwelle wird in Abstaenden aufgereiht. Beide leer = altes `model`.
    std::string railModel;                // .glb einer geraden Schiene: Laenge entlang +Z, Schienenkopf-Mitte bei x = 0, Oberkante y = 0
    std::string sleeperModel;             // .glb einer Schwelle: Mitte im Ursprung, Laenge quer (X), Oberkante unter dem Schienenfuss
    float       railGauge      = 1.5075f; // Abstand der beiden Schienenmitten (Spurweite 1,435 m + Kopfbreite 0,072 m)
    float       sleeperSpacing = 0.6f;    // Abstand der Schwellen in Metern
    bool        ballast        = true;    // Schotterbett unter dem Gleis (erzeugt aus der Gleisform, braucht kein Modell)
    float       ballastWidth   = 3.6f;    // Breite der Schotterkrone in Metern (Schwelle 2,6 m + je 0,5 m Schulter)
    int         lineType       = 0;       // Linientyp (0 Hauptstrecke, 1 Nebenstrecke, 2 Gueter/Werk, 3 Rangier): bestimmt den Mindestradius der Pruefung

    static constexpr int kLineTypes = 4;
    static const char* lineTypeName(int t) {
        static const char* n[kLineTypes] = { "Hauptstrecke", "Nebenstrecke", "Gueter / Werksbahn", "Rangier / Abstell" };
        return n[t < 0 ? 0 : (t >= kLineTypes ? kLineTypes - 1 : t)];
    }
    // Voreinstellung fuer den Mindestradius je Linientyp in m (im Editor aenderbar)
    static double lineTypeDefaultMinRadius(int t) {
        static const double r[kLineTypes] = { 300.0, 200.0, 100.0, 75.0 };
        return r[t < 0 ? 0 : (t >= kLineTypes ? kLineTypes - 1 : t)];
    }
    std::vector<glm::dvec3> points;       // Kontrollpunkte, der Spline laeuft durch alle
    std::vector<float>      banks;        // Ueberhoehung in Grad je Kontrollpunkt (+ = Rechtskurve: linke Schiene hoeher), fehlt = 0

    // Entwurf: die Eckpunkte, aus denen points durch roundCorners()/setDesign() erzeugt wurden. Er gilt nur, solange points
    // unveraendert sind (Pruefsumme); wurde ein Punkt von Hand bewegt, ist der Entwurf ungueltig und wird ignoriert.
    std::vector<glm::dvec3> design;
    uint64_t                designHash = 0;
    static uint64_t hashPoints(const std::vector<glm::dvec3>& p);
    bool designValid() const { return design.size() >= 2 && designHash == hashPoints(points); }

    // Punkte einfuegen/entfernen und dabei die Ueberhoehungen mitfuehren (statt points direkt zu aendern)
    void insertPoint(int at, const glm::dvec3& p, float bank = 0.0f);
    void erasePoint(int at);
    float bank(int i) const { return (i >= 0 && i < static_cast<int>(banks.size())) ? banks[i] : 0.0f; }

    // Nach jeder Aenderung an points/banks aufrufen (RailWorld::touch() macht das)
    void rebuild();
    // Jeder rebuild() vergibt eine neue, weltweit eindeutige Nummer. Gleiche Nummer = gleicher Inhalt (Kopien erben sie).
    // RailScene baut damit nur Gleise neu, die sich wirklich geaendert haben.
    uint32_t version = 0;

    double length() const { return m_cum.empty() ? 0.0 : m_cum.back(); }
    bool   valid() const { return m_poly.size() >= 2; }

    // Position und Fahrtrichtung (normalisiert) bei Strecke s Metern ab Punkt 0; s wird auf [0, length] begrenzt.
    // up (optional): Oben-Vektor des Gleises mit Ueberhoehung.
    void sample(double s, glm::dvec3& pos, glm::dvec3& fwd, glm::dvec3* up = nullptr) const;

    // Auswertung (nach rebuild): kleinster Kurvenradius in m (1e9 = gerade) und groesste Steigung (Anteil, 0.04 = 4 %)
    double minRadius() const { return m_minRadius; }
    double maxGrade() const { return m_maxGrade; }
    // pro Polylinien-Punkt (fuer die Warn-Anzeige im Editor)
    const std::vector<glm::dvec3>& polyline() const { return m_poly; }
    float bankAt(size_t polyIndex) const { return polyIndex < m_bankPoly.size() ? m_bankPoly[polyIndex] : 0.0f; }   // Ueberhoehung in Grad (+ = Rechtskurve)
    double stationAt(size_t polyIndex) const { return polyIndex < m_cum.size() ? m_cum[polyIndex] : (m_cum.empty() ? 0.0 : m_cum.back()); }
    float radiusAt(size_t polyIndex) const { return polyIndex < m_radius.size() ? m_radius[polyIndex] : 1.0e9f; }
    float gradeAt(size_t polyIndex) const { return polyIndex < m_grade.size() ? m_grade[polyIndex] : 0.0f; }
    // Vorschlag fuer die Ueberhoehung (Grad) je Kontrollpunkt aus Kurvenradius und Entwurfsgeschwindigkeit
    std::vector<float> suggestBanks(float designSpeedKmh, float maxBankDeg) const;

    // Gleisbogen erzeugen. start/dir = Anfangspunkt und Fahrtrichtung (waagerecht). pts/banks bekommen die
    // folgenden Kontrollpunkte (ohne den Startpunkt). Tangentenstetig, ohne Knicke.
    static void buildCurve(const glm::dvec3& start, glm::dvec3 dir, const CurveSpec& spec,
                           std::vector<glm::dvec3>& pts, std::vector<float>& banks);
    // Bogen am Gleisende anhaengen (setzt tangential fort). false = Gleis hat keinen Punkt.
    bool appendCurve(const CurveSpec& spec);
    // Gerade am Gleisende anhaengen (length Meter, mit Steigung grade)
    bool appendStraight(double lengthM, double grade = 0.0, double spacing = 10.0);
    // Ecken abrunden. poly = Eckpunkte (mind. 2). Liefert die Kontrollpunkte des Gleises (Anfang und Ende bleiben genau
    // erhalten, die Hoehe folgt dem Polygon). polyBanks (optional) gilt nur fuer unveraenderte Punkte und die Enden.
    static bool roundPolygon(const std::vector<glm::dvec3>& poly, const std::vector<float>* polyBanks, const RoundSpec& spec,
                             std::vector<glm::dvec3>& outPts, std::vector<float>& outBanks, RoundReport* report = nullptr);
    // Gleis aus einem Eckpunkt-Polygon neu aufbauen (merkt sich das Polygon als Entwurf). false = nichts geaendert.
    bool setDesign(const std::vector<glm::dvec3>& poly, const RoundSpec& spec, RoundReport* report = nullptr);
    // Ecken des Gleises abrunden: gueltiger Entwurf wird mit den neuen Einstellungen neu abgerundet, sonst gelten die
    // aktuellen Punkte als Eckpunkte. false = keine Ecke gefunden / nichts geaendert.
    bool roundCorners(const RoundSpec& spec, RoundReport* report = nullptr);
    // Entwurf verwerfen (die abgerundeten Punkte bleiben) bzw. Punkte auf den Entwurf zuruecksetzen (wieder eckig, zum Bearbeiten)
    void clearDesign() { design.clear(); designHash = 0; }
    bool restoreDesign();

    // Fuer die Zugfahrt: Kurvenradius bei Strecke s (1e9 = gerade) und empfohlene Hoechstgeschwindigkeit dort in m/s
    // (unausgeglichene Querbeschleunigung maxLateralAcc, Ueberhoehung wird angerechnet; 1e9 = unbegrenzt)
    double radiusAtS(double s) const;
    double curveSpeedLimit(double s, double maxLateralAcc = 0.65) const;

    // Gleis bei Strecke s (m) in zwei Gleise teilen: dieses Gleis behaelt den vorderen Teil, `tail` bekommt den hinteren.
    // Beide enden/beginnen genau am Teilungspunkt auf der Kurve (mit je einem Hilfspunkt 4 m davor/dahinter, damit die
    // Tangente erhalten bleibt). s muss mindestens 8 m von den Gleisenden entfernt sein, sonst false.
    bool splitAt(double s, Track& tail);
    // Neues Gleis mit denselben Modell-Einstellungen, das bei p beginnt und als Bogen in Richtung dir (waagerecht) abgeht.
    Track branchFrom(const glm::dvec3& p, const glm::dvec3& dir, const CurveSpec& spec) const;

private:
    std::vector<glm::dvec3> m_poly;    // fein abgetasteter Spline
    std::vector<double>     m_cum;     // Bogenlaenge bis zu jedem Polylinien-Punkt
    std::vector<float>      m_bankPoly;// Ueberhoehung (Grad) je Polylinien-Punkt
    std::vector<float>      m_radius;  // Kurvenradius je Polylinien-Punkt (1e9 = gerade)
    std::vector<float>      m_curv;    // vorzeichenbehaftete Kruemmung (+ = Rechtskurve), 1/m
    std::vector<float>      m_grade;   // Steigung des Segments i -> i+1
    std::vector<int>        m_ctrlPoly;// Polylinien-Index jedes Kontrollpunkts
    double m_minRadius = 1.0e9;
    double m_maxGrade = 0.0;
};

// ---------------------------------------------------------------------------------------------
struct CarConfig {
    std::string model;                 // .glb des Wagens: Ursprung = Wagenmitte, Front = +Z
    float length       = 20.0f;        // Wagenlaenge (Kupplung bis Kupplung) in Metern
    float bogieSpacing = 14.0f;        // Abstand der Drehgestelle in Metern (bestimmt, wie der Wagen durch Kurven laeuft)
    float mass         = 40000.0f;     // kg
    bool  powered      = true;         // treibt mit an
};

struct TrainConfig {
    std::vector<CarConfig> cars;       // vorne zuerst
    float couplingGap       = 1.0f;    // Abstand zwischen den Wagen in Metern
    float maxTractiveForce  = 250000.0f;   // N (Anfahrzugkraft)
    float maxPower          = 3.0e6f;      // W
    float maxBrakeForce     = 300000.0f;   // N
    float maxSpeed          = 44.0f;       // m/s (~160 km/h)
    float adhesion          = 0.30f;       // Haftreibung Rad/Schiene (begrenzt Zug- und Bremskraft)
};

// Ein Gleisende: Gleis `track`, Anfang (atEnd = false) oder Ende (atEnd = true)
struct TrackEnd {
    int  track  = -1;
    bool atEnd  = false;
};

// Verbindung/Weiche: Gleisenden, die am selben Punkt liegen
struct Junction {
    glm::dvec3 pos = glm::dvec3(0.0);
    std::vector<TrackEnd> ends;        // mindestens 2
    int  trunk = -1;                   // nur bei >= 3 Enden: Index (in ends) des Stammgleises
    std::vector<int> branches;         // Indizes (in ends) der Abzweige
    int  active = 0;                   // aktiver Abzweig (Index in branches)
};

struct RailWorld {
    std::vector<Track> tracks;
    TrainConfig        train;
    int                trainTrack = -1;    // Startgleis des Zuges (-1 = kein Zug)
    double             trainS     = 0.0;   // Start: Strecke der Zugspitze auf diesem Gleis
    uint32_t           revision   = 1;     // steigt bei jeder Aenderung -> RailScene baut neu

    std::vector<Junction> junctions;       // vom Netz abgeleitet (rebuildJunctions)

    // Weichenmodelle (Ursprung = Zungenspitze, +Z = Richtung Herzstueck, Laenge kSwitchModelLength).
    // "Rechts"/"Links" nach der Ueberhoehungs-Konvention (+ = Rechtskurve = Abzweig nach -X).
    std::string switchModelRight = "models/weiche_rechts.glb";
    std::string switchModelLeft  = "models/weiche_links.glb";

    // Schotter-Textur der ganzen Map (relativ zum Asset-Ordner, leer = erzeugte Textur) und Kantenlaenge einer Wiederholung in m
    std::string ballastTexture;
    float       ballastTile = 2.0f;

    // Gespeicherte Weichenstellungen (Schluessel = auf 10 cm gerundete Position der Verbindung)
    struct SwitchState { int64_t kx = 0, ky = 0, kz = 0; int active = 0; };
    std::vector<SwitchState> switches;

    // Nach Aenderungen aufrufen: baut das Gleis (oder alle bei -1) neu, ermittelt das Netz und erhoeht revision
    void touch(int trackIndex = -1);

    // Abzweig an ein Gleisende legen: neues Gleis beginnt am Ende von `fromTrack` (atEnd = Ende, sonst Anfang),
    // setzt tangential fort und biegt nach rechts/links ab. Gibt den Index des neuen Gleises zurueck (-1 = Fehler).
    // Fuer eine Weiche braucht es zusaetzlich ein gerades Gleis, das am selben Punkt beginnt.
    int addBranch(int fromTrack, bool atEnd, const CurveSpec& spec);
    // Dasselbe, aber das neue Gleis wird nur gebaut und nicht eingefuegt (z. B. fuer den Editor mit Undo).
    bool makeBranch(int fromTrack, bool atEnd, const CurveSpec& spec, Track& out) const;
    // Gerades Gleis, das am Gleisende von `fromTrack` beginnt und in dessen Richtung (mit Steigung) weiterfuehrt.
    bool makeStraight(int fromTrack, bool atEnd, double lengthM, Track& out) const;
    void clear();
    void rebuildJunctions();

    // Weiche umstellen (nur bei >= 3 Enden sinnvoll)
    void toggleSwitch(size_t junctionIndex);
    // Index der Verbindung an diesem Gleisende oder -1
    int junctionAt(int track, bool atEnd) const;
    // Fahrt ueber das Gleisende hinaus: liefert das Folgegleis und an welchem Ende man dort einfaehrt. false = Prellbock.
    bool nextTrack(int track, bool leavingAtEnd, int& outTrack, bool& enterAtEnd) const;

    // <dir>/rail.json. load(): fehlt die Datei, ist die Welt leer und es wird true geliefert;
    // false = Datei vorhanden aber kaputt (Welt bleibt dann unveraendert).
    bool save(const std::string& dir) const;
    bool load(const std::string& dir);
};

// Laenge des Weichenmodells in m (weiche_*.glb). Die angeschlossenen Gleise werden dort nicht doppelt gezeichnet.
constexpr double kSwitchModelLength = 30.0;
constexpr double kSwitchModelRadius = 190.0;   // Abzweigradius des Weichenmodells (weiche_erzeugen.py: RADIUS)

// ---------------------------------------------------------------------------------------------
class RailScene {
public:
    // Baut die Instanzen neu, wenn sich die Gleise geaendert haben oder die Kamera weit gewandert ist.
    // Vor Renderer::beginFrame() aufrufen (laedt ggf. Modelle).
    void update(Renderer& renderer, const RailWorld& world, const glm::dvec3& cameraPos,
                const std::string& baseDir, float radius = 800.0f);
    void draw(Renderer& renderer) const;
    void invalidate() { m_has = false; }
    bool ballastTextureFailed() const { return m_ballastFailed; }   // gewaehlte Schotter-Datei nicht ladbar -> erzeugte Textur

private:
    struct Entry {                       // ein Modell, das starr per Instancing gezeichnet wird (Schwellen, altes Gleisstueck)
        std::vector<ModelNode>  nodes;
        ModelBounds             bounds;
        std::vector<glm::dmat4> instances;
    };
    struct RailGeo {                     // Geometrie der geraden Schiene (CPU), wird beim Bauen verformt
        std::vector<GlbGeometry>           prims;
        std::vector<std::vector<uint16_t>> zIdx;   // je Vertex: Index in zs
        std::vector<float>                 zs;     // verschiedene z-Werte (Ringe) des Modells
        float zMin = 0.0f, zMax = 1.0f;
        bool  ok = false;
    };
    struct Run {                         // ein verbogenes Teilstueck (ca. 64 m) mit eigenem Mesh pro Material
        std::vector<ModelNode> nodes;
        glm::dvec3             origin = glm::dvec3(0.0);
        int                    track = -1;   // zu welchem Gleis (Index) das Teilstueck gehoert
    };

    static constexpr size_t kNone = static_cast<size_t>(-1);
    size_t entryFor(Renderer& renderer, const std::string& path, const std::string& baseDir);
    const RailGeo* railGeo(Renderer& renderer, const std::string& path, const std::string& baseDir);
    uint32_t acquireMesh(Renderer& renderer, const std::vector<Vertex>& v, const std::vector<uint32_t>& i);
    void releaseRuns();
    struct Cut {                                      // Teil am Gleisanfang/-ende, den ein Weichenmodell ersetzt
        double start = 0.0, end = 0.0;
        bool operator==(const Cut& o) const { return start == o.start && end == o.end; }
    };
    struct TrackCache {                               // womit die Schienen-/Schotter-Teilstuecke eines Gleises zuletzt gebaut wurden
        uint32_t    version = 0;
        Cut         cut;
        std::string railModel;
        float       gauge = 0.0f;
        bool        ballast = false;
        float       ballastWidth = 0.0f;
        bool        capStart = false, capEnd = false;   // abgerundetes Schotterende an freien Gleisenden
        bool        built = false;
    };
    uint32_t ballastTexture(Renderer& renderer);
    void addBallast(Renderer& renderer, const Track& tr, const glm::dvec3& cam, double radius, const Cut& cut,
                    bool capStart, bool capEnd, int trackIndex);
    // Ein durchgehendes Schotterbett unter einer Weiche (statt der drei einzelnen Betten, die sich dort durchdringen wuerden)
    void addSwitchBallast(Renderer& renderer, const glm::dvec3& pos, const glm::dvec3& r, const glm::dvec3& u,
                          const glm::dvec3& f, bool toMinusX);
    void releaseSwitchRuns();
    void releaseRunsOf(int track);
    void addSwitches(Renderer& renderer, const RailWorld& world, const glm::dvec3& cam, const std::string& baseDir,
                     double radius, std::vector<Cut>& cuts);
    void addLegacyPieces(Renderer& renderer, const Track& tr, const glm::dvec3& cam, const std::string& baseDir, double radius);
    void addSleepers(Renderer& renderer, const Track& tr, const glm::dvec3& cam, const std::string& baseDir, double radius, const Cut& cut);
    void addRails(Renderer& renderer, const Track& tr, const glm::dvec3& cam, const std::string& baseDir, double radius, const Cut& cut, int trackIndex);

    std::vector<Entry> m_entries;
    std::unordered_map<std::string, size_t> m_index;
    std::unordered_map<std::string, RailGeo> m_railGeo;
    std::vector<Run>      m_runs;
    std::vector<Run>      m_switchRuns;   // Schotter unter Weichen (wird bei jedem Neuaufbau frisch erzeugt)
    std::vector<TrackCache> m_cache;     // je Gleis (Index)
    uint32_t   m_ballastTex = 0;         // aktive Schotter-Textur (Datei oder erzeugt)
    uint32_t   m_ballastProcTex = 0;     // erzeugte Schotter-Textur
    std::unordered_map<std::string, uint32_t> m_ballastTexCache;   // geladene Dateien
    std::string m_baseDir, m_ballastPath;
    float      m_ballastTile = 2.0f;
    bool       m_ballastFailed = false;
    std::vector<uint32_t> m_freeMeshes;  // Meshes freigegebener Teilstuecke (der Renderer kann sie nicht loeschen -> wiederverwenden)
    uint32_t   m_rev = 0;
    glm::dvec3 m_center = glm::dvec3(0.0);
    bool       m_has = false;
    int        m_wait = 0;               // beim Ziehen im Editor nicht jedes Bild neu bauen
};