#include "rail/train.h"

#include <algorithm>
#include <cmath>
#include <iostream>

namespace {
constexpr double kGravity   = 9.81;
constexpr double kStep      = 1.0 / 120.0;   // feste Physik-Schrittweite
constexpr int    kMaxSteps  = 12;            // pro Frame (verhindert die "Spirale des Todes" bei Haengern)
constexpr double kEvalDist  = 1.0;           // Gleisauswertung (Steigung/Kurve) neu nach so viel Fahrweg [m]
constexpr double kNoLimit   = 1.0e9;

// Verzoegerungen (1/s, Anteil des Vollausschlags): Zugkraftaufbau, Bremse anlegen / loesen
constexpr double kThrottleRate     = 2.0;
constexpr double kBrakeApplyRate   = 1.2;
constexpr double kBrakeReleaseRate = 2.0;

double approach(double cur, double target, double up, double down, double h) {
    return target > cur ? std::min(target, cur + up * h) : std::max(target, cur - down * h);
}
}  // namespace

void Train::setInput(float throttle, float brake) {
    m_throttle = std::clamp(throttle, -1.0f, 1.0f);
    m_brake    = std::clamp(brake, 0.0f, 1.0f);
}

void Train::reset(const RailWorld& world) {
    m_track = world.trainTrack;
    m_s = world.trainS;
    m_dir = 1;
    m_speed = 0.0;
    m_acc = 0.0;
    m_throttleEff = 0.0;
    m_brakeEff = 0.0;
    if (updateConfig(world)) {   // der ganze Zug soll am Start auf dem Startgleis liegen
        const double len = world.tracks[m_track].length();
        m_s = std::max(m_s, std::min(m_length, len));
    }
    if (updateConfig(world)) evaluate(world);
    refreshView(world, 0.0);
}

// Laeuft dist Meter entlang des Gleisnetzes (Laufrichtung p.w) und folgt dabei Verbindungen und Weichen.
bool Train::walk(const RailWorld& world, TrackPos p, double dist, TrackPos& out) {
    out = p;
    for (int guard = 0; guard < 512; ++guard) {
        if (out.track < 0 || out.track >= static_cast<int>(world.tracks.size())) return false;
        const double len = world.tracks[out.track].length();
        out.s = std::clamp(out.s, 0.0, len);
        const double remain = out.w > 0 ? len - out.s : out.s;
        if (dist <= remain) {
            out.s += out.w * dist;
            return true;
        }
        dist -= remain;
        out.s = out.w > 0 ? len : 0.0;
        int nt = -1;
        bool enterAtEnd = false;
        if (!world.nextTrack(out.track, out.w > 0, nt, enterAtEnd)) return false;   // Prellbock
        if (nt < 0 || nt >= static_cast<int>(world.tracks.size()) || !world.tracks[nt].valid()) return false;
        out.track = nt;
        out.s = enterAtEnd ? world.tracks[nt].length() : 0.0;
        out.w = enterAtEnd ? -1 : 1;
    }
    return false;
}

double Train::spacingOf(const CarConfig& car, const ModelPhysics* mp) {
    double spacing = car.bogieSpacing;
    if (mp && mp->hasBogies) spacing = std::min(static_cast<double>(mp->bogieSpacing), static_cast<double>(car.length));
    return spacing;
}

// Laenge, Masse, Gueltigkeit aus Konfiguration und Zugposition (keine Posen, keine Gleisabtastung)
bool Train::updateConfig(const RailWorld& world) {
    m_valid = false;
    if (m_track < 0 || m_track >= static_cast<int>(world.tracks.size())) { m_poses.clear(); return false; }

    const Track& tr = world.tracks[m_track];
    const TrainConfig& c = world.train;
    if (c.cars.empty() || !tr.valid()) { m_poses.clear(); return false; }

    double length = 0.0, mass = 0.0, powered = 0.0;
    for (const CarConfig& car : c.cars) {
        length += car.length;
        mass += car.mass;
        if (car.powered) powered += car.mass;
    }
    m_length = length + c.couplingGap * static_cast<double>(c.cars.size() - 1);
    m_mass = std::max(mass, 1.0);
    m_poweredMass = powered;

    // Zugspitze auf dem Gleis halten (das Gleis kann sich im Editor aendern); das Zugende darf auf Vorgaenger-Gleisen liegen
    m_s = std::clamp(m_s, 0.0, tr.length());
    m_valid = true;
    return true;
}

// Steigung und Kurve unter dem Zug: pro Wagenmitte, nach Masse gewichtet (statt nur Spitze/Mitte/Ende).
// Laeuft in EINEM Durchgang von der Zugspitze nach hinten (jedes Gleisstueck wird nur einmal durchlaufen).
void Train::evaluate(const RailWorld& world) {
    m_evalTravel = 0.0;
    const TrainConfig& c = world.train;

    TrackPos p(m_track, m_s, -m_dir);   // entgegen der Fahrtrichtung laufen
    double at = 0.0;
    auto advance = [&](double target) {
        walk(world, p, std::max(target - at, 0.0), p);   // ohne Gleis (Prellbock): Position bleibt am Gleisende
        at = std::max(at, target);
    };

    double slope = 0.0, curveW = 0.0, limit = world.tracks[p.track].curveSpeedLimit(p.s);
    double front = 0.0;
    for (const CarConfig& car : c.cars) {
        advance(front + car.length * 0.5);
        const double w = static_cast<double>(car.mass) / m_mass;
        const Track& t = world.tracks[p.track];
        glm::dvec3 pos, f;
        t.sample(p.s, pos, f);
        slope += w * f.y * static_cast<double>(-p.w);   // in Fahrtrichtung (vorne) gemessen; fwd.y = sin(Steigung)
        const double R = t.radiusAtS(p.s);
        if (R < 1.0e6) curveW += w * (R >= 300.0 ? 650.0 / (R - 55.0) : 500.0 / std::max(R - 30.0, 20.0));   // Roeckl, Promille
        limit = std::min(limit, t.curveSpeedLimit(p.s));
        front += car.length + c.couplingGap;
    }
    advance(m_length);   // Zugende fuer das Kurventempo
    limit = std::min(limit, world.tracks[p.track].curveSpeedLimit(p.s));

    m_gradient = slope;
    m_curveForce = m_mass * kGravity * curveW * 1.0e-3;
    m_curveLimit = limit;
}

void Train::buildPoses(const RailWorld& world, const TrackPos& frontPos, int dir) {
    const TrainConfig& c = world.train;
    m_poses.resize(c.cars.size());

    // Von der Zugspitze einmal nach hinten laufen; jeder Messpunkt setzt am vorigen an (statt jedes Mal von vorn)
    TrackPos cur(frontPos.track, frontPos.s, -dir);
    double at = 0.0;
    auto advance = [&](double target, TrackPos& out) {
        walk(world, cur, std::max(target - at, 0.0), cur);
        at = std::max(at, target);
        out = cur;
    };

    const CarConfig* last = nullptr;
    const ModelPhysics* mp = nullptr;
    double front = 0.0;   // Abstand der Vorderkante des aktuellen Wagens von der Zugspitze (entlang des Zuges)
    for (size_t i = 0; i < c.cars.size(); ++i) {
        const CarConfig& car = c.cars[i];
        if (!last || car.model != last->model) mp = modelPhysics(car.model);   // Hash nur bei Modellwechsel
        last = &car;
        const double spacing = spacingOf(car, mp);   // aus dem Modell (BOGIE_), sonst aus der Konfiguration
        const double bogieFront = front + (car.length - spacing) * 0.5;
        const double bogieRear  = bogieFront + spacing;

        CarPose& pose = m_poses[i];
        glm::dvec3 fa, fb, ua, ub;
        TrackPos pa, pb;
        advance(bogieFront, pa);
        advance(bogieRear, pb);
        world.tracks[pa.track].sample(pa.s, pose.a, fa, &ua);
        world.tracks[pb.track].sample(pb.s, pose.b, fb, &ub);
        fa *= static_cast<double>(-pa.w);   // Fahrtrichtung (vorne) statt Parameterrichtung
        if (pose.model != car.model) pose.model = car.model;   // keine String-Kopie pro Frame

        glm::dvec3 f = pose.a - pose.b;
        f = glm::length(f) > 1e-6 ? glm::normalize(f) : fa;   // Wagen ohne Drehgestellabstand: Gleisrichtung
        // Der Wagen folgt der Gleis-Ueberhoehung. Oben-Vektor = Mittel der beiden Drehgestelle.
        glm::dvec3 up = ua + ub;
        up -= f * glm::dot(up, f);
        up = glm::length(up) > 1e-6 ? glm::normalize(up) : glm::dvec3(0.0, 1.0, 0.0);
        if (std::abs(glm::dot(up, f)) > 0.999) up = glm::dvec3(1.0, 0.0, 0.0);
        const glm::dvec3 r = glm::normalize(glm::cross(up, f));
        const glm::dvec3 u = glm::cross(f, r);

        pose.matrix = glm::dmat4(1.0);
        pose.matrix[0] = glm::dvec4(r, 0.0);
        pose.matrix[1] = glm::dvec4(u, 0.0);
        pose.matrix[2] = glm::dvec4(f, 0.0);
        pose.matrix[3] = glm::dvec4((pose.a + pose.b) * 0.5, 1.0);

        front += car.length + c.couplingGap;
    }

    world.tracks[frontPos.track].sample(frontPos.s, m_frontPos, m_frontFwd);
    m_frontFwd *= static_cast<double>(dir);
}

// Darstellung: der feste Physikschritt hinkt dem Frame bis zu 1/120 s hinterher. Die Posen werden um diesen Rest
// vorausgerechnet (v * extrapolate), der Physikzustand selbst bleibt unveraendert -> gleichmaessige Bewegung.
void Train::refreshView(const RailWorld& world, double extrapolate) {
    if (!m_valid) return;
    TrackPos disp(m_track, m_s, m_dir);
    int dir = m_dir;

    const double d = m_speed * extrapolate;
    if (d != 0.0) {
        TrackPos np;
        const double dd = std::abs(d);
        if (walk(world, TrackPos(m_track, m_s, d > 0.0 ? m_dir : -m_dir), dd, np)) {
            const int nd = d > 0.0 ? np.w : -np.w;
            TrackPos rear;
            if (d > 0.0 || walk(world, TrackPos(np.track, np.s, -nd), m_length, rear)) {   // rueckwaerts: Zugende pruefen
                disp = np;
                dir = nd;
            }
        }
    }
    buildPoses(world, disp, dir);
}

void Train::step(const RailWorld& world, double h) {
    const TrainConfig& c = world.train;
    const double M  = m_mass;
    const double v  = m_speed;
    const double av = std::abs(v);

    // Fahrschalter und Bremse wirken mit Verzoegerung
    m_throttleEff = approach(m_throttleEff, static_cast<double>(m_throttle), kThrottleRate, kThrottleRate, h);
    m_brakeEff    = approach(m_brakeEff, static_cast<double>(m_brake), kBrakeApplyRate, kBrakeReleaseRate, h);

    const double grade = -M * kGravity * m_gradient;   // bergauf bremst (Wert aus evaluate())

    // Zugkraft: begrenzt durch Anfahrzugkraft, Leistung (P/v) und Haftreibung der angetriebenen Wagen
    double drive = 0.0;
    if (m_poweredMass > 0.0) {
        const double fmax = std::min({ static_cast<double>(c.maxTractiveForce),
                                       static_cast<double>(c.maxPower) / std::max(av, 1.0),
                                       static_cast<double>(c.adhesion) * m_poweredMass * kGravity });
        drive = m_throttleEff * fmax;
        if (av >= c.maxSpeed && drive * v > 0.0) drive = 0.0;   // Hoechstgeschwindigkeit
    }

    // Widerstand: Rollen + Spurkranz + Luft + Kurve, dazu die Bremse (bei Haftgrenze aller Raeder gedeckelt)
    double resist = M * kGravity * (0.0018 + 0.00004 * av) + 4.8 * av * av;
    resist += m_curveForce;
    resist += std::min(m_brakeEff * c.maxBrakeForce, static_cast<double>(c.adhesion) * M * kGravity);

    const double net  = drive + grade;
    m_driveForce = drive;
    const double Meff = M * 1.08;   // + drehende Massen

    if (av < 1e-3 && std::abs(net) <= resist) {
        m_speed = 0.0;   // Stillstand: haelt, solange der Widerstand die Antriebs-/Hangkraft deckt (Haftreibung)
    } else {
        // Reibung wirkt immer gegen die Bewegung; aus dem Stillstand gegen die Antriebs-/Hangkraft
        const double dirSign = av >= 1e-3 ? (v > 0.0 ? 1.0 : -1.0) : (net > 0.0 ? 1.0 : -1.0);
        const double a = (net - dirSign * resist) / Meff;
        double nv = v + a * h;
        if (v * nv < 0.0 && std::abs(net) <= resist) nv = 0.0;   // Nulldurchgang durch Reibung = Stillstand
        m_speed = nv;
    }

    // Zugspitze weiterbewegen (ueber Gleisenden und Weichen); Prellbock vorne und hinten
    const double delta = m_speed * h;
    if (delta == 0.0) return;

    TrackPos np;
    const bool ok = walk(world, TrackPos(m_track, m_s, delta > 0.0 ? m_dir : -m_dir), std::abs(delta), np);
    const int newDir = delta > 0.0 ? np.w : -np.w;

    // Zugende nur beim Rueckwaertsfahren pruefen: vorwaerts liegt das Ende auf Gleis, das die Spitze schon befahren hat
    bool rearOk = true;
    if (delta < 0.0) {
        TrackPos rear;
        rearOk = walk(world, TrackPos(np.track, np.s, -newDir), m_length, rear);   // sonst wuerde das Zugende ueber den Gleisanfang geschoben
    }

    if (rearOk) {
        m_track = np.track;
        m_s = np.s;
        m_dir = newDir;
        m_evalTravel += std::abs(delta);
        if (!ok) m_speed = 0.0;   // Spitze am Prellbock
    } else {
        m_speed = 0.0;            // Zugende am Prellbock: stehen bleiben
    }
}

void Train::update(const RailWorld& world, float dt) {
    if (!updateConfig(world)) { m_speed = 0.0; return; }   // Konfiguration kann sich im Editor aendern

    evaluate(world);   // einmal pro Frame (auch im Stand: das Gleis kann sich im Editor geaendert haben)

    m_acc += std::min(static_cast<double>(dt), kStep * kMaxSteps);
    int steps = 0;
    while (m_acc >= kStep && steps < kMaxSteps) {
        step(world, kStep);
        m_acc -= kStep;
        ++steps;
        if (m_evalTravel >= kEvalDist) {   // schnelle Fahrt oder viele Schritte: Gleisdaten nachfuehren
            if (!updateConfig(world)) { m_speed = 0.0; return; }
            evaluate(world);
        }
    }
    if (steps >= kMaxSteps) m_acc = std::min(m_acc, kStep);   // Rueckstand verwerfen

    refreshView(world, m_acc);   // Posen fuer die neue Position, um den Rest des Schritts vorausgerechnet
}

void Train::pathAhead(const RailWorld& world, double dist, std::vector<PathSeg>& out) const {
    out.clear();
    if (!m_valid) return;
    TrackPos p(m_track, m_s, m_dir);
    double done = 0.0;
    for (int guard = 0; guard < 256 && done < dist; ++guard) {
        if (p.track < 0 || p.track >= static_cast<int>(world.tracks.size())) break;
        const double len = world.tracks[p.track].length();
        p.s = std::clamp(p.s, 0.0, len);
        const double remain = p.w > 0 ? len - p.s : p.s;
        const double take = std::min(remain, dist - done);
        PathSeg seg;
        seg.track = p.track; seg.s0 = p.s; seg.s1 = p.s + p.w * take; seg.w = p.w; seg.d0 = done;
        out.push_back(seg);
        done += take;
        if (take < remain) break;   // Weglaenge erreicht
        int nt = -1;
        bool enterAtEnd = false;
        if (!world.nextTrack(p.track, p.w > 0, nt, enterAtEnd)) break;   // Prellbock
        if (nt < 0 || nt >= static_cast<int>(world.tracks.size()) || !world.tracks[nt].valid()) break;
        p = TrackPos(nt, enterAtEnd ? world.tracks[nt].length() : 0.0, enterAtEnd ? -1 : 1);
    }
}

double Train::curveLimitAhead(const RailWorld& world, double dist, double* atDistance) const {
    double best = kNoLimit, at = 0.0;
    if (!m_valid) { if (atDistance) *atDistance = 0.0; return best; }
    TrackPos p(m_track, m_s, m_dir);
    for (double d = 25.0; d <= dist; d += 25.0) {
        if (!walk(world, p, 25.0, p)) break;   // inkrementell: jedes Stueck nur einmal durchlaufen
        const double v = world.tracks[p.track].curveSpeedLimit(p.s);
        if (v < best) { best = v; at = d; }
    }
    if (atDistance) *atDistance = at;
    return best;
}

bool Train::frontPose(glm::dvec3& pos, glm::dvec3& fwd) const {
    if (!m_valid) return false;
    pos = m_frontPos + glm::dvec3(0.0, 3.2, 0.0);
    fwd = m_frontFwd;
    return true;
}

void Train::ensureModels(Renderer& renderer, const RailWorld& world, const std::string& baseDir) {
    for (const CarConfig& car : world.train.cars) {
        if (car.model.empty() || m_models.count(car.model)) continue;
        ModelPhysics phys;
        std::vector<ModelNode> nodes = renderer.loadGlbModel(baseDir + car.model, true, &phys);
        if (nodes.empty()) std::cerr << "Zug: Wagenmodell konnte nicht geladen werden: " << car.model << std::endl;
        m_models.emplace(car.model, std::move(nodes));   // auch leer merken -> kein Laden bei jedem Frame
        m_physics.emplace(car.model, std::move(phys));
    }
}

const ModelPhysics* Train::modelPhysics(const std::string& model) const {
    const auto it = m_physics.find(model);
    return (it != m_physics.end() && !it->second.empty()) ? &it->second : nullptr;
}

double Train::bogieSpacingFor(const CarConfig& car) const {
    return spacingOf(car, modelPhysics(car.model));
}

void Train::draw(Renderer& renderer) const {
    if (!m_valid) return;
    const std::string* lastModel = nullptr;   // Nachbarwagen haben meist dasselbe Modell: Hash-Suche nur bei Wechsel
    const std::vector<ModelNode>* nodes = nullptr;
    for (const CarPose& p : m_poses) {
        if (!lastModel || p.model != *lastModel) {
            const auto it = m_models.find(p.model);
            nodes = (it != m_models.end() && !it->second.empty()) ? &it->second : nullptr;
            lastModel = &p.model;
        }
        if (nodes) renderer.drawModel(*nodes, p.matrix);
    }
}