#include "rail/track.h"

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>

#include <glm/gtc/matrix_transform.hpp>

#include <nlohmann/json.hpp>

using json = nlohmann::json;
namespace fs = std::filesystem;

// ---------------------------------------------------------------------------------------------
// Track
// ---------------------------------------------------------------------------------------------
void Track::insertPoint(int at, const glm::dvec3& p, float bankDeg) {
    banks.resize(points.size(), 0.0f);
    at = std::clamp(at, 0, static_cast<int>(points.size()));
    points.insert(points.begin() + at, p);
    banks.insert(banks.begin() + at, bankDeg);
}

void Track::erasePoint(int at) {
    if (at < 0 || at >= static_cast<int>(points.size())) return;
    banks.resize(points.size(), 0.0f);
    points.erase(points.begin() + at);
    banks.erase(banks.begin() + at);
}

void Track::rebuild() {
    static uint32_t s_versionCounter = 0;
    version = ++s_versionCounter;
    m_poly.clear();
    m_cum.clear();
    m_bankPoly.clear();
    m_radius.clear();
    m_curv.clear();
    m_grade.clear();
    m_ctrlPoly.clear();
    m_minRadius = 1.0e9;
    m_maxGrade = 0.0;
    banks.resize(points.size(), 0.0f);

    const size_t n = points.size();
    if (n < 2) return;

    // Zentripetaler Catmull-Rom-Spline (alpha = 0.5): laeuft durch alle Kontrollpunkte, ohne Schleifen, Spitzen
    // oder Ueberschwingen bei ungleichen Punktabstaenden. An den Enden wird der Nachbar gespiegelt.
    // Abtastung etwa jeden Meter, damit auch enge Bogen rund aussehen.
    constexpr double kSampleStep = 2.0;   // Abtastabstand in m (die Fahrtrichtung wird in sample() weich interpoliert, daher reichen 2 m)
    auto knot = [](const glm::dvec3& a, const glm::dvec3& b) { return std::sqrt(std::max(glm::length(b - a), 1e-6)); };
    for (size_t i = 0; i + 1 < n; ++i) {
        const glm::dvec3& p1 = points[i];
        const glm::dvec3& p2 = points[i + 1];
        const glm::dvec3 p0 = i > 0 ? points[i - 1] : p1 * 2.0 - p2;
        const glm::dvec3 p3 = i + 2 < n ? points[i + 2] : p2 * 2.0 - p1;

        const double t0 = 0.0, t1 = t0 + knot(p0, p1), t2 = t1 + knot(p1, p2), t3 = t2 + knot(p2, p3);
        const double d = glm::length(p2 - p1);
        const int steps = std::clamp(static_cast<int>(std::ceil(d / kSampleStep)), 2, 512);
        for (int k = (i == 0 ? 0 : 1); k <= steps; ++k) {
            const double t = static_cast<double>(k) / steps;
            const double u = t1 + (t2 - t1) * t;
            const glm::dvec3 A1 = ((t1 - u) * p0 + (u - t0) * p1) / (t1 - t0);
            const glm::dvec3 A2 = ((t2 - u) * p1 + (u - t1) * p2) / (t2 - t1);
            const glm::dvec3 A3 = ((t3 - u) * p2 + (u - t2) * p3) / (t3 - t2);
            const glm::dvec3 B1 = ((t2 - u) * A1 + (u - t0) * A2) / (t2 - t0);
            const glm::dvec3 B2 = ((t3 - u) * A2 + (u - t1) * A3) / (t3 - t1);
            m_poly.push_back(((t2 - u) * B1 + (u - t1) * B2) / (t2 - t1));
            m_bankPoly.push_back(static_cast<float>(glm::mix(static_cast<double>(banks[i]), static_cast<double>(banks[i + 1]), t)));
            if (k == 0 || k == steps) m_ctrlPoly.push_back(static_cast<int>(m_poly.size()) - 1);
        }
    }

    const size_t np = m_poly.size();
    m_cum.resize(np);
    m_cum[0] = 0.0;
    for (size_t i = 1; i < np; ++i) m_cum[i] = m_cum[i - 1] + glm::length(m_poly[i] - m_poly[i - 1]);

    // Kurvenradius (nur Grundriss, Kreis durch drei Punkte im Abstand ~4 m (je 4 Stuetzpunkte)) und Steigung
    m_radius.assign(np, 1.0e9f);
    m_curv.assign(np, 0.0f);
    m_grade.assign(np, 0.0f);
    for (size_t k = 0; k < np; ++k) {
        const glm::dvec3& a = m_poly[k >= 2 ? k - 2 : 0];
        const glm::dvec3& b = m_poly[k];
        const glm::dvec3& c = m_poly[std::min(k + 2, np - 1)];
        const glm::dvec2 d1(b.x - a.x, b.z - a.z), d2(c.x - b.x, c.z - b.z), d3(c.x - a.x, c.z - a.z);
        const double cr = d1.y * d2.x - d1.x * d2.y;   // < 0: Rechtskurve
        const double area2 = std::abs(cr);
        const double l1 = glm::length(d1), l2 = glm::length(d2), l3 = glm::length(d3);
        if (area2 > 1e-9 && l1 > 1e-6 && l2 > 1e-6) {
            const double r = (l1 * l2 * l3) / (2.0 * area2);
            m_radius[k] = static_cast<float>(std::min(r, 1.0e9));
            m_curv[k] = static_cast<float>((cr < 0.0 ? 1.0 : -1.0) / std::max(r, 1e-3));
            if (r < m_minRadius) m_minRadius = r;
        }
        if (k + 1 < np) {
            const glm::dvec3 d = m_poly[k + 1] - m_poly[k];
            const double hd = std::sqrt(d.x * d.x + d.z * d.z);
            const double g = hd > 1e-6 ? d.y / hd : 0.0;
            m_grade[k] = static_cast<float>(g);
            m_maxGrade = std::max(m_maxGrade, std::abs(g));
        }
    }
}

void Track::sample(double s, glm::dvec3& pos, glm::dvec3& fwd, glm::dvec3* up) const {
    if (m_poly.size() < 2) {
        pos = points.empty() ? glm::dvec3(0.0) : points[0];
        fwd = glm::dvec3(0.0, 0.0, 1.0);
        if (up) *up = glm::dvec3(0.0, 1.0, 0.0);
        return;
    }
    s = std::clamp(s, 0.0, m_cum.back());

    const auto it = std::upper_bound(m_cum.begin(), m_cum.end(), s);
    size_t i = (it == m_cum.begin()) ? 0 : static_cast<size_t>(it - m_cum.begin()) - 1;
    if (i + 1 >= m_poly.size()) i = m_poly.size() - 2;

    const double seg = m_cum[i + 1] - m_cum[i];
    const double t = seg > 1e-9 ? (s - m_cum[i]) / seg : 0.0;
    pos = glm::mix(m_poly[i], m_poly[i + 1], t);

    // Fahrtrichtung weich zwischen den Tangenten der beiden Polylinien-Punkte (kein Knick an den Stuetzpunkten)
    const size_t np = m_poly.size();
    auto tangentAt = [&](size_t idx) {
        const glm::dvec3 dd = m_poly[std::min(idx + 1, np - 1)] - m_poly[idx > 0 ? idx - 1 : 0];
        const double ll = glm::length(dd);
        return ll > 1e-9 ? dd / ll : glm::dvec3(0.0, 0.0, 0.0);
    };
    const glm::dvec3 chord = m_poly[i + 1] - m_poly[i];
    const double cl = glm::length(chord);
    const glm::dvec3 ta = tangentAt(i), tb = tangentAt(i + 1);
    glm::dvec3 f = glm::mix(ta, tb, t);
    const double fl = glm::length(f);
    fwd = fl > 1e-9 ? f / fl : (cl > 1e-9 ? chord / cl : glm::dvec3(0.0, 0.0, 1.0));

    if (up) {
        glm::dvec3 u(0.0, 1.0, 0.0);
        if (std::abs(fwd.y) > 0.999) u = glm::dvec3(1.0, 0.0, 0.0);
        u = glm::normalize(u - fwd * glm::dot(u, fwd));
        const double bankDeg = glm::mix(static_cast<double>(m_bankPoly[i]), static_cast<double>(m_bankPoly[i + 1]), t);
        const double a = glm::radians(bankDeg);
        // Drehung um die Fahrtrichtung: + = Oben-Vektor kippt nach rechts (aussen/links liegt hoeher = Rechtskurve)
        *up = glm::normalize(u * std::cos(a) + glm::cross(fwd, u) * std::sin(a));
    }
}

std::vector<float> Track::suggestBanks(float designSpeedKmh, float maxBankDeg) const {
    std::vector<float> out(points.size(), 0.0f);
    if (m_poly.size() < 2 || m_ctrlPoly.size() != points.size()) return out;
    const double v = static_cast<double>(designSpeedKmh) / 3.6;
    for (size_t i = 0; i < points.size(); ++i) {
        const size_t k = static_cast<size_t>(m_ctrlPoly[i]);
        const double curv = m_curv[k];                  // 1/m, + = Rechtskurve
        const double lat = v * v * curv;                // Querbeschleunigung (m/s^2)
        // ~60 % der Querbeschleunigung werden ueber die Ueberhoehung ausgeglichen, der Rest ist Ueberhoehungsfehlbetrag
        double deg = glm::degrees(std::atan(lat / 9.81)) * 0.6;
        deg = std::clamp(deg, -static_cast<double>(maxBankDeg), static_cast<double>(maxBankDeg));
        out[i] = static_cast<float>(std::round(deg * 2.0) / 2.0);   // auf 0,5 Grad runden
    }
    return out;
}


// ---------------------------------------------------------------------------------------------
// Gleisboegen: Klothoide - Kreis - Klothoide
// ---------------------------------------------------------------------------------------------
void Track::buildCurve(const glm::dvec3& start, glm::dvec3 dir, const CurveSpec& spec,
                       std::vector<glm::dvec3>& pts, std::vector<float>& bks) {
    dir.y = 0.0;
    if (glm::length(dir) < 1e-9) dir = glm::dvec3(0.0, 0.0, 1.0);
    dir = glm::normalize(dir);

    const double R   = std::max(spec.radius, 10.0);
    const double ang = glm::radians(std::clamp(spec.angleDeg, 0.1, 359.0));
    double Ls = spec.transition < 0.0 ? std::clamp(R / 6.0, 20.0, 120.0) : spec.transition;
    Ls = std::clamp(Ls, 0.0, R * ang);                 // bei kleinem Winkel: kuerzerer Uebergangsbogen
    const double arc = R * ang - Ls;                   // Laenge des Vollkreises (Richtungsaenderung je Uebergang = Ls / 2R)
    const double S = 2.0 * Ls + arc;

    double bankFull = spec.bankDeg;
    if (spec.designSpeedKmh > 0.0f) {
        const double v = spec.designSpeedKmh / 3.6;
        bankFull = std::min(6.0, glm::degrees(std::atan(v * v / (R * 9.81))) * 0.6);
        bankFull = std::round(bankFull * 2.0) / 2.0;
    }
    const double sgn = spec.right ? 1.0 : -1.0;       // + = Rechtskurve (Richtung dreht nach -X)

    auto kappa = [&](double s) {                        // Kruemmung (1/m) bei Bogenlaenge s
        if (Ls > 0.0 && s < Ls) return s / Ls / R;
        if (Ls > 0.0 && s > S - Ls) return std::max(S - s, 0.0) / Ls / R;
        return 1.0 / R;
    };

    const double spacing = std::clamp(std::min(spec.spacing, 0.12 * R), 1.0, 50.0);
    const int    m  = std::max(2, static_cast<int>(std::ceil(S / spacing)));
    const int    n  = std::max(m, static_cast<int>(std::ceil(S / 0.1)));   // Integrationsschritt ~10 cm
    const double ds = S / n;

    double a = std::atan2(dir.x, dir.z);                // 0 = +Z
    glm::dvec3 pos = start;
    int next = 1;
    for (int i = 1; i <= n; ++i) {
        const double s0 = (i - 1) * ds;
        const double k  = kappa(s0 + 0.5 * ds);
        const double aMid = a - sgn * k * 0.5 * ds;     // Rechts: Richtung dreht Richtung -X
        pos.x += std::sin(aMid) * ds;
        pos.z += std::cos(aMid) * ds;
        pos.y += spec.grade * ds;
        a -= sgn * k * ds;
        if (i == static_cast<int>(std::llround(static_cast<double>(n) * next / m)) && next <= m) {
            pts.push_back(pos);
            bks.push_back(static_cast<float>(sgn * bankFull * std::clamp(kappa(i * ds) * R, 0.0, 1.0)));
            ++next;
        }
    }
}

bool Track::appendCurve(const CurveSpec& spec) {
    if (points.empty()) return false;
    glm::dvec3 dir(0.0, 0.0, 1.0);
    rebuild();
    if (valid()) {
        glm::dvec3 p, f;
        sample(length(), p, f);
        dir = f;
    }
    std::vector<glm::dvec3> pts;
    std::vector<float> bks;
    buildCurve(points.back(), dir, spec, pts, bks);
    banks.resize(points.size(), 0.0f);
    for (size_t i = 0; i < pts.size(); ++i) { points.push_back(pts[i]); banks.push_back(bks[i]); }
    rebuild();
    return true;
}

bool Track::splitAt(double s, Track& tail) {
    rebuild();
    if (!valid()) return false;
    const double d = 4.0;                               // Abstand der Hilfspunkte zum Teilungspunkt
    if (s < 2.0 * d || s > length() - 2.0 * d) return false;

    auto sampleBank = [&](double ss, glm::dvec3& p) {
        glm::dvec3 f;
        sample(ss, p, f);
        size_t i = static_cast<size_t>(std::upper_bound(m_cum.begin(), m_cum.end(), ss) - m_cum.begin());
        i = i > 0 ? i - 1 : 0;
        if (i + 1 >= m_cum.size()) i = m_cum.size() - 2;
        const double seg = m_cum[i + 1] - m_cum[i];
        const double t = seg > 1e-9 ? std::clamp((ss - m_cum[i]) / seg, 0.0, 1.0) : 0.0;
        return static_cast<float>(glm::mix(static_cast<double>(m_bankPoly[i]), static_cast<double>(m_bankPoly[i + 1]), t));
    };

    std::vector<glm::dvec3> hp, tp;
    std::vector<float> hb, tb;
    for (size_t i = 0; i < points.size() && i < m_ctrlPoly.size(); ++i) {
        const double ci = m_cum[m_ctrlPoly[i]];
        if (ci <= s - 2.0 * d + 1e-6) { hp.push_back(points[i]); hb.push_back(bank(static_cast<int>(i))); }
    }
    glm::dvec3 p;
    float b;
    b = sampleBank(s - d, p); hp.push_back(p); hb.push_back(b);
    b = sampleBank(s, p);     hp.push_back(p); hb.push_back(b);
    const glm::dvec3 split = p;
    tp.push_back(split); tb.push_back(b);
    b = sampleBank(s + d, p); tp.push_back(p); tb.push_back(b);
    for (size_t i = 0; i < points.size() && i < m_ctrlPoly.size(); ++i) {
        const double ci = m_cum[m_ctrlPoly[i]];
        if (ci >= s + 2.0 * d - 1e-6) { tp.push_back(points[i]); tb.push_back(bank(static_cast<int>(i))); }
    }

    Track t2 = *this;
    t2.points = std::move(tp);
    t2.banks = std::move(tb);
    t2.name = name + " (2)";
    points = std::move(hp);
    banks = std::move(hb);
    rebuild();
    t2.rebuild();
    tail = std::move(t2);
    return true;
}

Track Track::branchFrom(const glm::dvec3& p, const glm::dvec3& dir, const CurveSpec& spec) const {
    Track t;
    t.name = name + " Abzweig";
    t.model = model;
    t.pieceLength = pieceLength;
    t.railModel = railModel;
    t.sleeperModel = sleeperModel;
    t.railGauge = railGauge;
    t.sleeperSpacing = sleeperSpacing;
    t.ballast = ballast;
    t.ballastWidth = ballastWidth;
    t.lineType = lineType;
    t.points.push_back(p);
    t.banks.push_back(0.0f);
    std::vector<glm::dvec3> pts;
    std::vector<float> bks;
    buildCurve(p, dir, spec, pts, bks);
    for (size_t i = 0; i < pts.size(); ++i) { t.points.push_back(pts[i]); t.banks.push_back(bks[i]); }
    t.rebuild();
    return t;
}

bool Track::appendStraight(double lengthM, double grade, double spacing) {
    if (points.empty() || lengthM <= 0.0) return false;
    glm::dvec3 dir(0.0, 0.0, 1.0);
    rebuild();
    if (valid()) {
        glm::dvec3 p, f;
        sample(length(), p, f);
        dir = f;
    }
    dir.y = 0.0;
    dir = glm::length(dir) > 1e-9 ? glm::normalize(dir) : glm::dvec3(0.0, 0.0, 1.0);
    banks.resize(points.size(), 0.0f);
    const int n = std::max(1, static_cast<int>(std::ceil(lengthM / std::max(spacing, 1.0))));
    const glm::dvec3 base = points.back();
    for (int k = 1; k <= n; ++k) {
        const double d = lengthM * k / n;
        points.push_back(base + dir * d + glm::dvec3(0.0, grade * d, 0.0));
        banks.push_back(0.0f);
    }
    rebuild();
    return true;
}

// ---------------------------------------------------------------------------------------------
// Ecken abrunden (Kurvenplaner)
// ---------------------------------------------------------------------------------------------
uint64_t Track::hashPoints(const std::vector<glm::dvec3>& p) {
    uint64_t h = 1469598103934665603ull;   // FNV-1a ueber die auf 0,1 mm gerundeten Koordinaten
    auto mix = [&](double v) {
        const int64_t q = static_cast<int64_t>(std::llround(v * 1.0e4));
        for (int b = 0; b < 8; ++b) { h ^= static_cast<uint64_t>((q >> (8 * b)) & 0xff); h *= 1099511628211ull; }
    };
    for (const glm::dvec3& v : p) { mix(v.x); mix(v.y); mix(v.z); }
    return h;
}

namespace {
double xzDist(const glm::dvec3& a, const glm::dvec3& b) { return std::hypot(a.x - b.x, a.z - b.z); }

// Tangentenlaenge eines Bogens (Uebergang - Kreis - Uebergang) mit Radius R und Knickwinkel defl (Bogenmass):
// Abstand Bogenanfang -> Schnittpunkt der beiden Tangenten. Rechnet mit demselben Verfahren wie Track::buildCurve,
// dadurch passt der gebaute Bogen auf den Millimeter an die Gerade an.
double tangentLength(const CurveSpec& base, double R, double defl) {
    CurveSpec sp = base;
    sp.radius = R;
    sp.angleDeg = glm::degrees(defl);
    sp.right = true;
    sp.grade = 0.0;
    sp.bankDeg = 0.0f;
    sp.designSpeedKmh = 0.0f;
    sp.spacing = 1.0e9;                 // wenige Punkte genuegen, nur der Endpunkt zaehlt
    std::vector<glm::dvec3> pts;
    std::vector<float> bks;
    Track::buildCurve(glm::dvec3(0.0), glm::dvec3(0.0, 0.0, 1.0), sp, pts, bks);
    if (pts.empty()) return 0.0;
    const glm::dvec3& e = pts.back();
    const double a1 = -glm::radians(sp.angleDeg);   // Endrichtung (Rechtskurve dreht nach -X)
    const glm::dvec3 sum(std::sin(a1), 0.0, 1.0 + std::cos(a1));   // d0 + d1
    const double den = glm::dot(sum, sum);
    return den > 1e-12 ? glm::dot(e, sum) / den : 0.0;
}

// Groesster Radius in [lo, hi], dessen Tangentenlaenge <= limit ist. -1 = auch lo passt nicht.
double fitRadius(const CurveSpec& base, double defl, double lo, double hi, double limit) {
    if (tangentLength(base, hi, defl) <= limit) return hi;
    if (tangentLength(base, lo, defl) > limit) return -1.0;
    for (int it = 0; it < 30; ++it) {
        const double mid = 0.5 * (lo + hi);
        if (tangentLength(base, mid, defl) <= limit) lo = mid; else hi = mid;
    }
    return lo;
}
}

bool Track::roundPolygon(const std::vector<glm::dvec3>& poly, const std::vector<float>* polyBanks, const RoundSpec& rs,
                         std::vector<glm::dvec3>& outPts, std::vector<float>& outBanks, RoundReport* report) {
    outPts.clear();
    outBanks.clear();
    if (report) *report = RoundReport();

    // doppelte Punkte (im Grundriss) entfernen
    std::vector<glm::dvec3> P;
    std::vector<float> B;
    for (size_t i = 0; i < poly.size(); ++i) {
        if (!P.empty() && xzDist(P.back(), poly[i]) < 0.05) continue;
        P.push_back(poly[i]);
        B.push_back(polyBanks && i < polyBanks->size() ? (*polyBanks)[i] : 0.0f);
    }
    const int n = static_cast<int>(P.size());
    if (n < 2) return false;

    // Strecken
    std::vector<glm::dvec3> dir(n - 1);
    std::vector<double> len(n - 1);
    for (int j = 0; j + 1 < n; ++j) {
        const glm::dvec3 d(P[j + 1].x - P[j].x, 0.0, P[j + 1].z - P[j].z);
        len[j] = glm::length(d);
        dir[j] = d / len[j];
    }

    CurveSpec base;
    base.transition = rs.transition;
    base.bankDeg = rs.bankDeg;
    base.designSpeedKmh = rs.designSpeedKmh;
    base.spacing = rs.spacing;

    const double hardMin = std::max(rs.hardMinRadius, 10.0);
    const double Rreq = std::max(rs.radius, hardMin);
    const double ignore = std::max(rs.ignoreBelowDeg, 0.1);

    struct Corner { bool active = false; bool right = true; double defl = 0.0, R = 0.0, T = 0.0, limit = 1.0e30; RoundCorner info; };
    std::vector<Corner> C(n);
    for (int v = 1; v + 1 < n; ++v) {
        const double c = std::clamp(glm::dot(dir[v - 1], dir[v]), -1.0, 1.0);
        const double defl = std::acos(c);
        if (glm::degrees(defl) < ignore) continue;
        Corner& k = C[v];
        k.defl = defl;
        k.right = (dir[v - 1].z * dir[v].x - dir[v - 1].x * dir[v].z) < 0.0;
        k.info.vertex = v;
        k.info.deflectionDeg = glm::degrees(defl);
        if (k.info.deflectionDeg > 170.0) { k.info.impossible = true; continue; }   // fast Kehrtwende: nicht als Bogen baubar
        k.active = true;
        k.R = Rreq;
        k.T = tangentLength(base, k.R, k.defl);
    }

    // Platz verteilen: auf jeder Strecke muessen beide Tangenten (plus Mindestgerade) hineinpassen
    for (int pass = 0; pass < 40; ++pass) {
        bool violated = false;
        for (int j = 0; j + 1 < n; ++j) {
            const double ta = C[j].active ? C[j].T : 0.0;
            const double tb = C[j + 1].active ? C[j + 1].T : 0.0;
            const double avail = std::max(len[j] - std::max(rs.minStraight, 0.0), 0.0);
            if (ta + tb <= avail + 1e-6) continue;
            violated = true;
            const double sa = ta / (ta + tb) * avail;
            if (C[j].active)     C[j].limit     = std::min(C[j].limit, sa);
            if (C[j + 1].active) C[j + 1].limit = std::min(C[j + 1].limit, avail - sa);
        }
        if (!violated) break;
        for (int v = 1; v + 1 < n; ++v) {
            Corner& k = C[v];
            if (!k.active || k.limit >= 1.0e29) continue;
            const double r = fitRadius(base, k.defl, hardMin, Rreq, k.limit);
            if (r < 0.0) { k.active = false; k.info.impossible = true; k.T = 0.0; continue; }
            k.R = r;
            k.T = tangentLength(base, r, k.defl);
        }
    }

    // Laengs-Stationen des Polygons (Grundriss): Hoehe und Zuordnung der neuen Punkte laufen darueber
    std::vector<double> cumP(n, 0.0);
    for (int j = 0; j + 1 < n; ++j) cumP[j + 1] = cumP[j] + len[j];

    // Pfad aufbauen. st = Polygon-Station je Punkt (Gerade: Abstand zum Ziel zurueckgerechnet, Bogen: anteilig ueber
    // die Tangentenstrecke TS -> ST), damit die Steigung ueber die Ecke hinweg stetig bleibt.
    std::vector<double> st;
    outPts.push_back(P.front());
    outBanks.push_back(B.front());
    st.push_back(0.0);
    auto addStraight = [&](const glm::dvec3& target, double targetStation) {
        const glm::dvec3 from = outPts.back();
        const double d = xzDist(from, target);
        if (d < 0.05) return;
        const int k = std::max(1, static_cast<int>(std::ceil(d / std::max(rs.straightSpacing, 1.0))));
        for (int i = 1; i <= k; ++i) {
            const glm::dvec3 q = glm::mix(from, target, static_cast<double>(i) / k);
            outPts.push_back(q);
            outBanks.push_back(0.0f);
            st.push_back(targetStation - xzDist(q, target));
        }
    };

    for (int v = 1; v + 1 < n; ++v) {
        Corner& k = C[v];
        if (!k.active) {
            addStraight(P[v], cumP[v]);
            outBanks.back() = B[v];
            continue;
        }
        const glm::dvec3 ts = P[v] - dir[v - 1] * k.T;
        addStraight(ts, cumP[v] - k.T);
        CurveSpec sp = base;
        sp.radius = k.R;
        sp.angleDeg = glm::degrees(k.defl);
        sp.right = k.right;
        std::vector<glm::dvec3> cp;
        std::vector<float> cb;
        Track::buildCurve(outPts.back(), dir[v - 1], sp, cp, cb);
        double total = 0.0;
        { glm::dvec3 prev = outPts.back(); for (const glm::dvec3& q : cp) { total += glm::length(q - prev); prev = q; } }
        double run = 0.0;
        glm::dvec3 prev = outPts.back();
        for (size_t i = 0; i < cp.size(); ++i) {
            run += glm::length(cp[i] - prev);
            prev = cp[i];
            outPts.push_back(cp[i]);
            outBanks.push_back(cb[i]);
            st.push_back(cumP[v] - k.T + 2.0 * k.T * (total > 1e-9 ? run / total : 1.0));
        }
        k.info.radius = k.R;
        k.info.tangent = k.T;
    }
    if (xzDist(outPts.back(), P.back()) < 0.05) { outPts.back() = P.back(); st.back() = cumP[n - 1]; }
    else addStraight(P.back(), cumP[n - 1]);
    outBanks.back() = B.back();
    outPts.back() = P.back();
    st.back() = cumP[n - 1];

    // Hoehe aus dem Polygon bei der jeweiligen Station (Anfang und Ende bleiben exakt)
    for (size_t i = 1; i + 1 < outPts.size(); ++i) {
        const double s = std::clamp(st[i], 0.0, cumP[n - 1]);
        int j = static_cast<int>(std::upper_bound(cumP.begin(), cumP.end(), s) - cumP.begin()) - 1;
        j = std::clamp(j, 0, n - 2);
        const double t = len[j] > 1e-9 ? std::clamp((s - cumP[j]) / len[j], 0.0, 1.0) : 0.0;
        outPts[i].y = glm::mix(P[j].y, P[j + 1].y, t);
    }

    if (report) {
        for (int v = 1; v + 1 < n; ++v) {
            RoundCorner rc = C[v].info;
            if (!C[v].active && !rc.impossible) continue;   // Knick unter der Schwelle: kein Eintrag
            if (rc.radius > 0.0) {
                rc.reduced = rc.radius < Rreq - 0.5;
                rc.tooTight = rc.radius < rs.minRadius - 0.5;
                ++report->rounded;
                if (rc.tooTight) ++report->tight;
                report->minRadius = std::min(report->minRadius, rc.radius);
            } else {
                rc.impossible = true;
                ++report->impossible;
            }
            report->corners.push_back(rc);
        }
    }
    return true;
}

bool Track::setDesign(const std::vector<glm::dvec3>& poly, const RoundSpec& spec, RoundReport* report) {
    std::vector<glm::dvec3> np;
    std::vector<float> nb;
    RoundReport rep;
    if (!roundPolygon(poly, nullptr, spec, np, nb, &rep)) return false;
    if (report) *report = rep;
    points = std::move(np);
    banks = std::move(nb);
    design = poly;
    rebuild();
    designHash = hashPoints(points);
    return true;
}

bool Track::roundCorners(const RoundSpec& spec, RoundReport* report) {
    const bool useDesign = designValid();
    std::vector<glm::dvec3> poly = useDesign ? design : points;
    std::vector<glm::dvec3> np;
    std::vector<float> nb;
    RoundReport rep;
    banks.resize(points.size(), 0.0f);
    if (!roundPolygon(poly, useDesign ? nullptr : &banks, spec, np, nb, &rep)) return false;
    if (report) *report = rep;
    if (rep.corners.empty()) return false;          // keine Ecke gefunden: Gleis nicht anfassen
    points = std::move(np);
    banks = std::move(nb);
    design = std::move(poly);
    rebuild();
    designHash = hashPoints(points);
    return true;
}

bool Track::restoreDesign() {
    if (!designValid()) return false;
    points = design;
    banks.assign(points.size(), 0.0f);
    clearDesign();
    rebuild();
    return true;
}

double Track::radiusAtS(double s) const {
    if (m_poly.size() < 2 || m_radius.empty()) return 1.0e9;
    s = std::clamp(s, 0.0, m_cum.back());
    size_t i = static_cast<size_t>(std::upper_bound(m_cum.begin(), m_cum.end(), s) - m_cum.begin());
    i = i > 0 ? i - 1 : 0;
    if (i >= m_radius.size()) i = m_radius.size() - 1;
    return m_radius[i];
}

double Track::curveSpeedLimit(double s, double maxLateralAcc) const {
    if (m_poly.size() < 2 || m_curv.empty()) return 1.0e9;
    s = std::clamp(s, 0.0, m_cum.back());
    size_t i = static_cast<size_t>(std::upper_bound(m_cum.begin(), m_cum.end(), s) - m_cum.begin());
    i = i > 0 ? i - 1 : 0;
    if (i >= m_curv.size()) i = m_curv.size() - 1;
    const double k = std::abs(static_cast<double>(m_curv[i]));
    if (k < 1.0e-6) return 1.0e9;
    const double R = 1.0 / k;
    // Ueberhoehung hilft nur, wenn sie zur Kurvenrichtung passt (+ = Rechtskurve, gleiches Vorzeichen wie m_curv)
    const double bank = static_cast<double>(m_bankPoly[std::min(i, m_bankPoly.size() - 1)]) * (m_curv[i] >= 0.0f ? 1.0 : -1.0);
    const double aBank = 9.81 * std::tan(glm::radians(bank));
    return std::sqrt(std::max(maxLateralAcc + aBank, 0.1) * R);
}

bool RailWorld::makeBranch(int fromTrack, bool atEnd, const CurveSpec& spec, Track& out) const {
    if (fromTrack < 0 || fromTrack >= static_cast<int>(tracks.size())) return false;
    const Track& src = tracks[fromTrack];
    if (!src.valid()) return false;
    glm::dvec3 p, f;
    if (atEnd) { src.sample(src.length(), p, f); }
    else       { src.sample(0.0, p, f); f = -f; }   // weg von der Verbindung

    Track t;
    t.name = src.name + " Abzweig";
    t.model = src.model;
    t.pieceLength = src.pieceLength;
    t.railModel = src.railModel;
    t.sleeperModel = src.sleeperModel;
    t.railGauge = src.railGauge;
    t.sleeperSpacing = src.sleeperSpacing;
    t.ballast = src.ballast;
    t.ballastWidth = src.ballastWidth;
    t.lineType = src.lineType;
    t.points.push_back(atEnd ? src.points.back() : src.points.front());
    t.banks.push_back(0.0f);
    std::vector<glm::dvec3> pts;
    std::vector<float> bks;
    Track::buildCurve(t.points.front(), f, spec, pts, bks);
    for (size_t i = 0; i < pts.size(); ++i) { t.points.push_back(pts[i]); t.banks.push_back(bks[i]); }
    t.rebuild();
    out = std::move(t);
    return true;
}

bool RailWorld::makeStraight(int fromTrack, bool atEnd, double lengthM, Track& out) const {
    if (fromTrack < 0 || fromTrack >= static_cast<int>(tracks.size()) || lengthM <= 0.0) return false;
    const Track& src = tracks[fromTrack];
    if (!src.valid()) return false;
    glm::dvec3 p, f;
    if (atEnd) { src.sample(src.length(), p, f); }
    else       { src.sample(0.0, p, f); f = -f; }

    Track t;
    t.name = src.name + " Gerade";
    t.model = src.model;
    t.pieceLength = src.pieceLength;
    t.railModel = src.railModel;
    t.sleeperModel = src.sleeperModel;
    t.railGauge = src.railGauge;
    t.sleeperSpacing = src.sleeperSpacing;
    t.ballast = src.ballast;
    t.ballastWidth = src.ballastWidth;
    t.lineType = src.lineType;
    const glm::dvec3 start = atEnd ? src.points.back() : src.points.front();
    t.points = { start, start + f * lengthM };
    t.banks = { 0.0f, 0.0f };
    t.rebuild();
    out = std::move(t);
    return true;
}

int RailWorld::addBranch(int fromTrack, bool atEnd, const CurveSpec& spec) {
    Track t;
    if (!makeBranch(fromTrack, atEnd, spec, t)) return -1;
    tracks.push_back(std::move(t));
    const int idx = static_cast<int>(tracks.size()) - 1;
    touch(idx);
    return idx;
}

// ---------------------------------------------------------------------------------------------
// RailWorld
// ---------------------------------------------------------------------------------------------
static int64_t keyOf(double v) { return static_cast<int64_t>(std::llround(v * 10.0)); }

void RailWorld::touch(int trackIndex) {
    if (trackIndex >= 0 && trackIndex < static_cast<int>(tracks.size())) {
        tracks[trackIndex].rebuild();
    } else {
        for (Track& t : tracks) t.rebuild();
    }
    rebuildJunctions();
    ++revision;
}

void RailWorld::clear() {
    tracks.clear();
    junctions.clear();
    switches.clear();
    train = TrainConfig();
    trainTrack = -1;
    trainS = 0.0;
    ballastTexture.clear();
    ballastTile = 2.0f;
    ++revision;
}

void RailWorld::rebuildJunctions() {
    junctions.clear();
    const double kTol = 0.5;   // Enden naeher als 0,5 m gelten als verbunden

    for (int ti = 0; ti < static_cast<int>(tracks.size()); ++ti) {
        const Track& t = tracks[ti];
        if (t.points.size() < 2) continue;
        for (int e = 0; e < 2; ++e) {
            const glm::dvec3& p = (e == 0) ? t.points.front() : t.points.back();
            Junction* hit = nullptr;
            for (Junction& j : junctions)
                if (glm::length(j.pos - p) <= kTol) { hit = &j; break; }
            if (!hit) {
                junctions.emplace_back();
                hit = &junctions.back();
                hit->pos = p;
            }
            hit->ends.push_back(TrackEnd{ ti, e == 1 });
        }
    }
    junctions.erase(std::remove_if(junctions.begin(), junctions.end(),
                                   [](const Junction& j) { return j.ends.size() < 2; }), junctions.end());

    for (Junction& j : junctions) {
        if (j.ends.size() < 3) continue;

        // Richtung weg von der Verbindung, entlang jedes Gleises
        std::vector<glm::dvec3> dirs;
        for (const TrackEnd& te : j.ends) {
            const Track& t = tracks[te.track];
            glm::dvec3 p, f;
            if (te.atEnd) { t.sample(t.length(), p, f); f = -f; }
            else          { t.sample(0.0, p, f); }
            dirs.push_back(f);
        }
        // Stammgleis = das Ende, dessen Richtung den anderen am staerksten entgegengesetzt ist
        double best = -1e30;
        for (size_t a = 0; a < dirs.size(); ++a) {
            double score = 0.0;
            for (size_t b = 0; b < dirs.size(); ++b)
                if (a != b) score -= glm::dot(dirs[a], dirs[b]);
            if (score > best) { best = score; j.trunk = static_cast<int>(a); }
        }
        for (int a = 0; a < static_cast<int>(j.ends.size()); ++a)
            if (a != j.trunk) j.branches.push_back(a);

        for (const SwitchState& s : switches)
            if (s.kx == keyOf(j.pos.x) && s.ky == keyOf(j.pos.y) && s.kz == keyOf(j.pos.z))
                j.active = std::clamp(s.active, 0, static_cast<int>(j.branches.size()) - 1);
    }
}

void RailWorld::toggleSwitch(size_t ji) {
    if (ji >= junctions.size()) return;
    Junction& j = junctions[ji];
    if (j.branches.size() < 2) return;
    j.active = (j.active + 1) % static_cast<int>(j.branches.size());

    const int64_t kx = keyOf(j.pos.x), ky = keyOf(j.pos.y), kz = keyOf(j.pos.z);
    bool found = false;
    for (SwitchState& s : switches)
        if (s.kx == kx && s.ky == ky && s.kz == kz) { s.active = j.active; found = true; }
    if (!found) switches.push_back(SwitchState{ kx, ky, kz, j.active });
    ++revision;
}

int RailWorld::junctionAt(int track, bool atEnd) const {
    for (size_t i = 0; i < junctions.size(); ++i)
        for (const TrackEnd& te : junctions[i].ends)
            if (te.track == track && te.atEnd == atEnd) return static_cast<int>(i);
    return -1;
}

bool RailWorld::nextTrack(int track, bool leavingAtEnd, int& outTrack, bool& enterAtEnd) const {
    const int ji = junctionAt(track, leavingAtEnd);
    if (ji < 0) return false;
    const Junction& j = junctions[ji];

    int me = -1;
    for (size_t i = 0; i < j.ends.size(); ++i)
        if (j.ends[i].track == track && j.ends[i].atEnd == leavingAtEnd) { me = static_cast<int>(i); break; }
    if (me < 0) return false;

    const TrackEnd* target = nullptr;
    if (j.ends.size() == 2) {
        target = &j.ends[1 - me];
    } else if (me == j.trunk) {
        if (j.branches.empty()) return false;
        target = &j.ends[j.branches[std::clamp(j.active, 0, static_cast<int>(j.branches.size()) - 1)]];
    } else {
        target = &j.ends[j.trunk];   // aus einem Abzweig zurueck zum Stamm (immer moeglich)
    }
    if (target->track == track && target->atEnd == leavingAtEnd) return false;
    outTrack = target->track;
    enterAtEnd = target->atEnd;
    return true;
}

static bool atomicWrite(const fs::path& p, const std::string& content) {
    std::error_code ec;
    if (p.has_parent_path()) fs::create_directories(p.parent_path(), ec);
    fs::path tmp = p;
    tmp += ".tmp";
    {
        std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
        if (!f) { std::cerr << "Rail: kann nicht schreiben: " << tmp.string() << std::endl; return false; }
        f.write(content.data(), static_cast<std::streamsize>(content.size()));
        f.flush();
        if (!f) { f.close(); fs::remove(tmp, ec); return false; }
    }
    fs::rename(tmp, p, ec);
    if (ec) { std::cerr << "Rail: Umbenennen fehlgeschlagen: " << ec.message() << std::endl; fs::remove(tmp, ec); return false; }
    return true;
}

bool RailWorld::save(const std::string& dir) const {
    json j;
    j["version"] = 2;

    json jt = json::array();
    for (const Track& t : tracks) {
        json pts = json::array();
        for (size_t i = 0; i < t.points.size(); ++i) {
            const glm::dvec3& p = t.points[i];
            pts.push_back(json::array({ p.x, p.y, p.z, t.bank(static_cast<int>(i)) }));
        }
        jt.push_back({ { "name", t.name }, { "model", t.model }, { "pieceLength", t.pieceLength },
                       { "railModel", t.railModel }, { "sleeperModel", t.sleeperModel },
                       { "railGauge", t.railGauge }, { "sleeperSpacing", t.sleeperSpacing },
                       { "ballast", t.ballast }, { "ballastWidth", t.ballastWidth }, { "lineType", t.lineType }, { "points", pts } });
        if (t.designValid()) {   // Entwurfspolygon (Eckpunkte) mitspeichern, damit man spaeter weiter abrunden kann
            json dp = json::array();
            for (const glm::dvec3& p : t.design) dp.push_back(json::array({ p.x, p.y, p.z }));
            jt.back()["design"] = dp;
        }
    }
    j["tracks"] = jt;

    json sw = json::array();
    for (const SwitchState& s : switches) sw.push_back(json::array({ s.kx, s.ky, s.kz, s.active }));
    j["switches"] = sw;
    j["switchModelRight"] = switchModelRight;
    j["switchModelLeft"]  = switchModelLeft;
    j["ballastTexture"]   = ballastTexture;
    j["ballastTile"]      = ballastTile;

    json cars = json::array();
    for (const CarConfig& c : train.cars)
        cars.push_back({ { "model", c.model }, { "length", c.length }, { "bogieSpacing", c.bogieSpacing },
                         { "mass", c.mass }, { "powered", c.powered } });
    j["train"] = { { "cars", cars }, { "couplingGap", train.couplingGap },
                   { "maxTractiveForce", train.maxTractiveForce }, { "maxPower", train.maxPower },
                   { "maxBrakeForce", train.maxBrakeForce }, { "maxSpeed", train.maxSpeed },
                   { "adhesion", train.adhesion }, { "track", trainTrack }, { "s", trainS } };

    return atomicWrite(fs::path(dir) / "rail.json", j.dump(1) + "\n");
}

bool RailWorld::load(const std::string& dir) {
    const fs::path p = fs::path(dir) / "rail.json";
    std::ifstream f(p, std::ios::binary);
    if (!f) {
        clear();   // noch keine Gleise
        return true;
    }

    RailWorld w;
    try {
        const json j = json::parse(f);
        for (const json& jt : j.value("tracks", json::array())) {
            Track t;
            t.name        = jt.value("name", t.name);
            t.model       = jt.value("model", std::string());
            t.pieceLength = std::max(jt.value("pieceLength", 5.0f), 0.5f);
            t.railModel      = jt.value("railModel", std::string());
            t.sleeperModel   = jt.value("sleeperModel", std::string());
            t.railGauge      = std::clamp(jt.value("railGauge", t.railGauge), 0.5f, 3.0f);
            t.sleeperSpacing = std::clamp(jt.value("sleeperSpacing", t.sleeperSpacing), 0.2f, 3.0f);
            t.ballast        = jt.value("ballast", t.ballast);
            t.ballastWidth   = std::clamp(jt.value("ballastWidth", t.ballastWidth), 2.0f, 8.0f);
            t.lineType       = std::clamp(jt.value("lineType", 0), 0, Track::kLineTypes - 1);
            for (const json& jp : jt.at("points")) {
                const glm::dvec3 pt(jp.at(0).get<double>(), jp.at(1).get<double>(), jp.at(2).get<double>());
                if (!std::isfinite(pt.x) || !std::isfinite(pt.y) || !std::isfinite(pt.z))
                    throw std::runtime_error("Ungueltige Zahl (NaN/Inf)");
                t.points.push_back(pt);
                t.banks.push_back(jp.size() > 3 ? std::clamp(jp[3].get<float>(), -45.0f, 45.0f) : 0.0f);   // v1: ohne Ueberhoehung
            }
            if (jt.contains("design")) {
                for (const json& jp : jt.at("design")) {
                    const glm::dvec3 pt(jp.at(0).get<double>(), jp.at(1).get<double>(), jp.at(2).get<double>());
                    if (!std::isfinite(pt.x) || !std::isfinite(pt.y) || !std::isfinite(pt.z))
                        throw std::runtime_error("Ungueltige Zahl (NaN/Inf) im Entwurf");
                    t.design.push_back(pt);
                }
                t.designHash = Track::hashPoints(t.points);   // wurde nur gespeichert, wenn gueltig
            }
            w.tracks.push_back(std::move(t));
        }

        w.switchModelRight = j.value("switchModelRight", w.switchModelRight);
        w.switchModelLeft  = j.value("switchModelLeft", w.switchModelLeft);
        w.ballastTexture   = j.value("ballastTexture", w.ballastTexture);
        w.ballastTile      = std::clamp(j.value("ballastTile", w.ballastTile), 0.25f, 32.0f);
        for (const json& js : j.value("switches", json::array()))
            w.switches.push_back(SwitchState{ js.at(0).get<int64_t>(), js.at(1).get<int64_t>(), js.at(2).get<int64_t>(), js.at(3).get<int>() });

        const json jtr = j.value("train", json::object());
        TrainConfig& c = w.train;
        for (const json& jc : jtr.value("cars", json::array())) {
            CarConfig car;
            car.model        = jc.value("model", std::string());
            car.length       = std::max(jc.value("length", car.length), 1.0f);
            car.bogieSpacing = std::clamp(jc.value("bogieSpacing", car.bogieSpacing), 0.0f, car.length);
            car.mass         = std::max(jc.value("mass", car.mass), 100.0f);
            car.powered      = jc.value("powered", car.powered);
            c.cars.push_back(std::move(car));
        }
        c.couplingGap      = std::max(jtr.value("couplingGap", c.couplingGap), 0.0f);
        c.maxTractiveForce = jtr.value("maxTractiveForce", c.maxTractiveForce);
        c.maxPower         = jtr.value("maxPower", c.maxPower);
        c.maxBrakeForce    = jtr.value("maxBrakeForce", c.maxBrakeForce);
        c.maxSpeed         = jtr.value("maxSpeed", c.maxSpeed);
        c.adhesion         = std::clamp(jtr.value("adhesion", c.adhesion), 0.05f, 1.0f);
        w.trainTrack       = jtr.value("track", -1);
        w.trainS           = jtr.value("s", 0.0);
        if (w.trainTrack >= static_cast<int>(w.tracks.size())) w.trainTrack = -1;
    } catch (const std::exception& e) {
        std::cerr << "Rail: Fehler beim Lesen von " << p.string() << ": " << e.what() << std::endl;
        return false;
    }

    const uint32_t rev = revision;
    *this = std::move(w);
    revision = rev;
    touch();   // baut alle Splines, das Netz und erhoeht revision
    return true;
}

// ---------------------------------------------------------------------------------------------
// RailScene
// ---------------------------------------------------------------------------------------------
// ---------------------------------------------------------------------------------------------
// RailScene: Schiene wird entlang des Pfads verbogen, Schwellen werden aufgereiht
// ---------------------------------------------------------------------------------------------
namespace {
// Koordinatensystem des Gleises bei Strecke s: X = rechts, Y = oben (mit Ueberhoehung), Z = Fahrtrichtung
struct RailFrame {
    glm::dvec3 pos, r, u, f;
};

RailFrame railFrameAt(const Track& tr, double s) {
    RailFrame fr;
    glm::dvec3 up;
    tr.sample(s, fr.pos, fr.f, &up);
    if (std::abs(glm::dot(up, fr.f)) > 0.999) up = glm::dvec3(1.0, 0.0, 0.0);
    fr.r = glm::normalize(glm::cross(up, fr.f));
    fr.u = glm::cross(fr.f, fr.r);
    return fr;
}
}

size_t RailScene::entryFor(Renderer& renderer, const std::string& path, const std::string& baseDir) {
    // Modell nur einmal laden (die Meshes kann der Renderer nicht freigeben)
    const auto it = m_index.find(path);
    size_t idx;
    if (it != m_index.end()) {
        idx = it->second;
    } else {
        Entry e;
        e.nodes  = renderer.loadGlbModel(baseDir + path, true);
        e.bounds = renderer.getLastModelBounds();
        if (e.nodes.empty()) std::cerr << "Rail: Modell konnte nicht geladen werden: " << path << std::endl;
        idx = m_entries.size();
        m_entries.push_back(std::move(e));
        m_index.emplace(path, idx);
    }
    return m_entries[idx].nodes.empty() ? kNone : idx;
}

const RailScene::RailGeo* RailScene::railGeo(Renderer& renderer, const std::string& path, const std::string& baseDir) {
    const auto it = m_railGeo.find(path);
    if (it != m_railGeo.end()) return it->second.ok ? &it->second : nullptr;

    RailGeo g;
    std::vector<GlbGeometry> prims;
    if (renderer.loadGlbGeometry(baseDir + path, prims)) {
        float zMin = 1e30f, zMax = -1e30f;
        for (const GlbGeometry& p : prims)
            for (const Vertex& v : p.vertices) { zMin = std::min(zMin, v.position.z); zMax = std::max(zMax, v.position.z); }
        if (zMax - zMin > 1e-3f) {
            g.zMin = zMin;
            g.zMax = zMax;
            g.zIdx.resize(prims.size());
            for (size_t pi = 0; pi < prims.size(); ++pi) {
                g.zIdx[pi].reserve(prims[pi].vertices.size());
                for (const Vertex& v : prims[pi].vertices) {
                    size_t k = 0;
                    while (k < g.zs.size() && std::abs(g.zs[k] - v.position.z) > 1e-4f) ++k;
                    if (k == g.zs.size()) g.zs.push_back(v.position.z);
                    g.zIdx[pi].push_back(static_cast<uint16_t>(std::min<size_t>(k, 65535)));
                }
            }
            g.prims = std::move(prims);
            g.ok = true;
        }
    }
    if (!g.ok) std::cerr << "Rail: Schienenmodell konnte nicht geladen werden (oder hat keine Laenge in Z): " << path << std::endl;
    const bool ok = g.ok;
    const auto ins = m_railGeo.emplace(path, std::move(g)).first;
    return ok ? &ins->second : nullptr;
}

uint32_t RailScene::acquireMesh(Renderer& renderer, const std::vector<Vertex>& v, const std::vector<uint32_t>& i) {
    while (!m_freeMeshes.empty()) {
        const uint32_t id = m_freeMeshes.back();
        m_freeMeshes.pop_back();
        if (renderer.updateMesh(id, v, i)) return id;
    }
    return renderer.uploadMesh(v, i);
}

void RailScene::releaseRuns() {
    for (const Run& r : m_runs)
        for (const ModelNode& n : r.nodes) m_freeMeshes.push_back(n.meshId);
    m_runs.clear();
    releaseSwitchRuns();
}

void RailScene::releaseRunsOf(int track) {
    for (size_t i = 0; i < m_runs.size();) {
        if (m_runs[i].track == track) {
            for (const ModelNode& n : m_runs[i].nodes) m_freeMeshes.push_back(n.meshId);
            m_runs[i] = std::move(m_runs.back());
            m_runs.pop_back();
        } else {
            ++i;
        }
    }
}

// ALT: starre Gleisstuecke (Modell mit pieceLength)
void RailScene::addLegacyPieces(Renderer& renderer, const Track& tr, const glm::dvec3& cam, const std::string& baseDir, double radius) {
    const size_t idx = entryFor(renderer, tr.model, baseDir);
    if (idx == kNone) return;

    // Gleichmaessig auf n Stuecke verteilen, damit es keine Luecken gibt
    const double len = tr.length();
    const double pl = std::max(0.5, static_cast<double>(tr.pieceLength));
    const int n = std::max(1, static_cast<int>(std::lround(len / pl)));
    const double d = len / n;

    for (int k = 0; k < n; ++k) {
        const double sm = (k + 0.5) * d;
        glm::dvec3 pm, fm, um;
        tr.sample(sm, pm, fm, &um);
        if (glm::length(pm - cam) > radius + d) continue;

        glm::dvec3 p0, f0, p1, f1;
        tr.sample(sm - d * 0.5, p0, f0);
        tr.sample(sm + d * 0.5, p1, f1);
        glm::dvec3 f = p1 - p0;
        f = glm::length(f) > 1e-6 ? glm::normalize(f) : fm;

        glm::dvec3 up = um;                         // Oben-Vektor mit Ueberhoehung
        if (std::abs(glm::dot(up, f)) > 0.999) up = glm::dvec3(1.0, 0.0, 0.0);
        const glm::dvec3 r = glm::normalize(glm::cross(up, f));
        const glm::dvec3 u = glm::cross(f, r);

        glm::dmat4 m(1.0);
        m[0] = glm::dvec4(r, 0.0);
        m[1] = glm::dvec4(u, 0.0);
        m[2] = glm::dvec4(f, 0.0);
        m[3] = glm::dvec4(pm, 1.0);
        m_entries[idx].instances.push_back(m);
    }
}

// NEU: eine Schwelle, in gleichen Abstaenden senkrecht zum Gleis aufgereiht
void RailScene::addSleepers(Renderer& renderer, const Track& tr, const glm::dvec3& cam, const std::string& baseDir, double radius, const Cut& cut) {
    const size_t idx = entryFor(renderer, tr.sleeperModel, baseDir);
    if (idx == kNone) return;

    const double len = tr.length();
    const double sp = std::max(0.2, static_cast<double>(tr.sleeperSpacing));
    const int n = std::max(1, static_cast<int>(std::lround(len / sp)));
    const double d = len / n;

    for (int k = 0; k < n; ++k) {
        const double sk = (k + 0.5) * d;
        if (sk < cut.start || sk > len - cut.end) continue;   // hier steht das Weichenmodell
        const RailFrame fr = railFrameAt(tr, sk);
        if (glm::length(fr.pos - cam) > radius + 2.0) continue;
        glm::dmat4 m(1.0);
        m[0] = glm::dvec4(fr.r, 0.0);
        m[1] = glm::dvec4(fr.u, 0.0);
        m[2] = glm::dvec4(fr.f, 0.0);
        m[3] = glm::dvec4(fr.pos, 1.0);
        m_entries[idx].instances.push_back(m);
    }
}

// NEU: die gerade Schiene wird Stueck fuer Stueck entlang des Pfads verbogen (beide Schienen, je Teilstueck ein Mesh)
void RailScene::addRails(Renderer& renderer, const Track& tr, const glm::dvec3& cam, const std::string& baseDir, double radius, const Cut& cut, int trackIndex) {
    const RailGeo* g = railGeo(renderer, tr.railModel, baseDir);
    if (!g) return;

    const double len = tr.length();
    const double lp = static_cast<double>(g->zMax - g->zMin);
    const int n = std::max(1, static_cast<int>(std::lround(len / lp)));
    const double d = len / n;                                   // Stuecke werden minimal gestreckt/gestaucht -> keine Luecken
    const int perRun = std::max(1, static_cast<int>(std::floor(64.0 / d)));   // ca. 64 m pro Teilstueck (Culling, kleine Zahlen)
    const double halfGauge = 0.5 * static_cast<double>(tr.railGauge);

    for (int k0 = 0; k0 < n; k0 += perRun) {
        const int k1 = std::min(n, k0 + perRun);

        // nur Teilstuecke in der Naehe der Kamera
        glm::dvec3 pa, pb, pc, tmp;
        tr.sample(k0 * d, pa, tmp);
        tr.sample(k1 * d, pb, tmp);
        tr.sample((k0 + k1) * 0.5 * d, pc, tmp);
        const double dist = std::min({ glm::length(pa - cam), glm::length(pb - cam), glm::length(pc - cam) });
        if (dist > radius + 0.5 * (k1 - k0) * d + 5.0) continue;

        const size_t np = g->prims.size();
        std::vector<std::vector<Vertex>>   verts(np);
        std::vector<std::vector<uint32_t>> inds(np);
        std::vector<RailFrame> frames(g->zs.size());

        for (int k = k0; k < k1; ++k) {
            if ((k + 1) * d <= cut.start || k * d >= len - cut.end) continue;   // hier steht das Weichenmodell
            // Rahmen an den Ringen (z-Werten) des Modells fuer dieses Stueck
            for (size_t zi = 0; zi < g->zs.size(); ++zi) {
                const double t = static_cast<double>(g->zs[zi] - g->zMin) / lp;
                frames[zi] = railFrameAt(tr, (k + t) * d);
            }
            for (int side = -1; side <= 1; side += 2) {
                const double x0 = side * halfGauge;
                for (size_t pi = 0; pi < np; ++pi) {
                    const GlbGeometry& src = g->prims[pi];
                    const uint32_t base = static_cast<uint32_t>(verts[pi].size());
                    for (size_t vi = 0; vi < src.vertices.size(); ++vi) {
                        const Vertex& v = src.vertices[vi];
                        const RailFrame& fr = frames[g->zIdx[pi][vi]];
                        const glm::dvec3 P = fr.pos + fr.r * (static_cast<double>(v.position.x) + x0) + fr.u * static_cast<double>(v.position.y);
                        Vertex o;
                        o.position = glm::vec3(P - pa);
                        const glm::dvec3 nn = fr.r * static_cast<double>(v.normal.x) + fr.u * static_cast<double>(v.normal.y) + fr.f * static_cast<double>(v.normal.z);
                        o.normal = glm::length(nn) > 1e-9 ? glm::vec3(glm::normalize(nn)) : glm::vec3(0.0f, 1.0f, 0.0f);
                        o.uv = v.uv;
                        verts[pi].push_back(o);
                    }
                    for (uint32_t idx : src.indices) inds[pi].push_back(base + idx);
                }
            }
        }

        Run run;
        run.origin = pa;
        run.track = trackIndex;
        for (size_t pi = 0; pi < np; ++pi) {
            if (verts[pi].empty() || inds[pi].empty()) continue;
            ModelNode node = g->prims[pi].material;
            glm::vec3 bmin(1e30f), bmax(-1e30f);
            for (const Vertex& v : verts[pi]) { bmin = glm::min(bmin, v.position); bmax = glm::max(bmax, v.position); }
            node.meshId = acquireMesh(renderer, verts[pi], inds[pi]);
            node.localMin = bmin;
            node.localMax = bmax;
            node.lod = 0;
            node.setTransform(glm::mat4(1.0f));
            run.nodes.push_back(std::move(node));
        }
        if (!run.nodes.empty()) m_runs.push_back(std::move(run));
    }
}


// Weichen: ein Modell pro Verbindung mit >= 3 Enden, Ursprung = Verbindung, +Z = vom Stamm weg.
// Das Modell hat den Abzweig auf -X; liegt der Abzweig auf +X, wird das gespiegelte Modell genommen.
// Die Gleisstuecke der Abzweige/des Geradeausgleises werden auf den ersten 30 m nicht doppelt gezeichnet.
void RailScene::addSwitches(Renderer& renderer, const RailWorld& world, const glm::dvec3& cam,
                            const std::string& baseDir, double radius, std::vector<Cut>& cuts) {
    cuts.assign(world.tracks.size(), Cut{});
    auto endDir = [&](const TrackEnd& e, glm::dvec3& p, glm::dvec3* up) {   // Richtung weg von der Verbindung
        const Track& t = world.tracks[e.track];
        glm::dvec3 d;
        if (e.atEnd) { t.sample(t.length(), p, d, up); d = -d; }
        else         { t.sample(0.0, p, d, up); }
        return d;
    };

    for (const Junction& j : world.junctions) {
        if (j.ends.size() < 3 || j.trunk < 0 || j.branches.size() < 2) continue;
        bool ok = true;
        for (const TrackEnd& e : j.ends) ok = ok && world.tracks[e.track].valid();
        if (!ok) continue;

        glm::dvec3 p, up(0.0, 1.0, 0.0);
        const glm::dvec3 f = -endDir(j.ends[j.trunk], p, &up);   // Fahrtrichtung vom Stamm in die Weiche
        if (std::abs(glm::dot(up, f)) > 0.999) up = glm::dvec3(1.0, 0.0, 0.0);
        const glm::dvec3 r = glm::normalize(glm::cross(up, f));
        const glm::dvec3 u = glm::cross(f, r);

        // Geradeaus = Abzweig mit der kleinsten Abweichung; Abzweig = der mit der groessten Seitenabweichung
        int straight = -1, diverge = -1;
        double bestDot = -2.0, bestSide = -1.0;
        glm::dvec3 tmp;
        std::vector<glm::dvec3> dirs;
        for (int bi : j.branches) dirs.push_back(endDir(j.ends[bi], tmp, nullptr));
        for (size_t k = 0; k < dirs.size(); ++k)
            if (glm::dot(dirs[k], f) > bestDot) { bestDot = glm::dot(dirs[k], f); straight = static_cast<int>(k); }
        for (size_t k = 0; k < dirs.size(); ++k)
            if (static_cast<int>(k) != straight && std::abs(glm::dot(dirs[k], r)) > bestSide) { bestSide = std::abs(glm::dot(dirs[k], r)); diverge = static_cast<int>(k); }
        if (straight < 0 || diverge < 0) continue;

        const bool toMinusX = glm::dot(dirs[diverge], r) < 0.0;
        const std::string& path = toMinusX ? world.switchModelRight : world.switchModelLeft;
        if (path.empty()) continue;
        const size_t idx = entryFor(renderer, path, baseDir);
        if (idx == kNone) continue;

        for (int bi : j.branches) {
            const TrackEnd& e = j.ends[bi];
            const double len = world.tracks[e.track].length();
            const double c = std::min(kSwitchModelLength, len);
            if (e.atEnd) cuts[e.track].end = std::max(cuts[e.track].end, c);
            else         cuts[e.track].start = std::max(cuts[e.track].start, c);
        }

        if (glm::length(j.pos - cam) > radius + 40.0) continue;
        glm::dmat4 m(1.0);
        m[0] = glm::dvec4(r, 0.0);
        m[1] = glm::dvec4(u, 0.0);
        m[2] = glm::dvec4(f, 0.0);
        m[3] = glm::dvec4(j.pos, 1.0);
        m_entries[idx].instances.push_back(m);
        if (world.tracks[j.ends[j.trunk].track].ballast) addSwitchBallast(renderer, j.pos, r, u, f, toMinusX);
    }
}

void RailScene::update(Renderer& renderer, const RailWorld& world, const glm::dvec3& cam,
                       const std::string& baseDir, float radius) {
    m_baseDir = baseDir;
    const bool changed = !m_has || m_rev != world.revision;
    const bool moved = glm::length(cam - m_center) >= static_cast<double>(radius) * 0.25;
    if (!changed && !moved) return;
    if (m_has && changed && !moved && ++m_wait < 3) return;   // waehrend des Ziehens im Editor nicht jedes Bild neu bauen
    m_wait = 0;
    // Schotter-Textur oder Kachelgroesse gewechselt: Textur neu waehlen, alles neu bauen
    const bool texChanged = world.ballastTexture != m_ballastPath || world.ballastTile != m_ballastTile;
    if (texChanged) {
        m_ballastPath = world.ballastTexture;
        m_ballastTile = std::clamp(world.ballastTile, 0.25f, 32.0f);
        m_ballastTex = 0;
        m_ballastFailed = false;
    }
    const bool full = !m_has || moved || texChanged || m_cache.size() != world.tracks.size();   // Kamera gewandert / Gleise hinzu / weg / Textur: alles neu
    m_has = true;
    m_rev = world.revision;
    m_center = cam;

    for (Entry& e : m_entries) e.instances.clear();
    if (full) {
        releaseRuns();
        m_cache.assign(world.tracks.size(), TrackCache{});
    }

    const double rad = static_cast<double>(radius);
    const double radRail = std::min(rad, 500.0);   // verbogene Schienen haben viele Dreiecke: nur in der Naehe bauen

    releaseSwitchRuns();
    std::vector<Cut> cuts;
    addSwitches(renderer, world, cam, baseDir, rad, cuts);

    for (size_t ti = 0; ti < world.tracks.size(); ++ti) {
        const Track& tr = world.tracks[ti];
        TrackCache& tc = m_cache[ti];
        const Cut cut = ti < cuts.size() ? cuts[ti] : Cut{};
        if (!tr.valid()) {
            if (tc.built) { releaseRunsOf(static_cast<int>(ti)); tc = TrackCache{}; }
            continue;
        }
        if (!tr.railModel.empty() || !tr.sleeperModel.empty()) {
            // Schienen und Schotter (viele Dreiecke) nur neu bauen, wenn sich dieses Gleis wirklich geaendert hat
            const bool capStart = world.junctionAt(static_cast<int>(ti), false) < 0;   // freies Gleisende -> abgerundeter Schotter
            const bool capEnd   = world.junctionAt(static_cast<int>(ti), true) < 0;
            if (!tc.built || tc.version != tr.version || !(tc.cut == cut) || tc.railModel != tr.railModel || tc.gauge != tr.railGauge ||
                tc.ballast != tr.ballast || tc.ballastWidth != tr.ballastWidth || tc.capStart != capStart || tc.capEnd != capEnd) {
                releaseRunsOf(static_cast<int>(ti));
                if (!tr.railModel.empty()) addRails(renderer, tr, cam, baseDir, radRail, cut, static_cast<int>(ti));
                if (tr.ballast) addBallast(renderer, tr, cam, radRail, cut, capStart, capEnd, static_cast<int>(ti));
                tc.built = true; tc.version = tr.version; tc.cut = cut; tc.railModel = tr.railModel; tc.gauge = tr.railGauge;
                tc.ballast = tr.ballast; tc.ballastWidth = tr.ballastWidth; tc.capStart = capStart; tc.capEnd = capEnd;
            }
            if (!tr.sleeperModel.empty()) addSleepers(renderer, tr, cam, baseDir, rad, cut);   // nur Matrizen: billig
        } else if (!tr.model.empty()) {
            if (tc.built) { releaseRunsOf(static_cast<int>(ti)); tc = TrackCache{}; }
            addLegacyPieces(renderer, tr, cam, baseDir, rad);
        }
    }
}

// Schotterbett: Querschnitt (Trapez mit Boeschung 1:1,5) entlang des Gleispfads, folgt Kurven, Steigung und Ueberhoehung.
// Kein Modell noetig; die Textur wird beim ersten Mal erzeugt.
uint32_t RailScene::ballastTexture(Renderer& renderer) {
    if (m_ballastTex) return m_ballastTex;
    if (!m_ballastPath.empty()) {   // Datei aus dem Asset-Ordner (Cache: der Renderer kann Texturen nicht freigeben)
        const auto it = m_ballastTexCache.find(m_ballastPath);
        if (it != m_ballastTexCache.end()) return m_ballastTex = it->second;
        const std::filesystem::path p(m_ballastPath);
        const std::string full = (p.is_absolute() || m_baseDir.empty()) ? m_ballastPath : (std::filesystem::path(m_baseDir) / p).string();
        if (const uint32_t t = renderer.loadTextureFile(full, true)) {
            m_ballastTexCache[m_ballastPath] = t;
            return m_ballastTex = t;
        }
        m_ballastFailed = true;   // weiter mit der erzeugten Textur
    }
    if (m_ballastProcTex) return m_ballastTex = m_ballastProcTex;
    constexpr int N = 128, B = 4;   // 4x4-Pixel-Steine, kachelbar
    std::vector<unsigned char> px(static_cast<size_t>(N) * N * 4);
    auto hash = [](uint32_t x, uint32_t y) {
        uint32_t h = x * 374761393u + y * 668265263u;
        h = (h ^ (h >> 13)) * 1274126177u;
        return (h ^ (h >> 16)) & 0xFFFFu;
    };
    for (int y = 0; y < N; ++y) {
        for (int x = 0; x < N; ++x) {
            const float stone = 0.50f + 0.35f * (static_cast<float>(hash((x / B) % (N / B), (y / B) % (N / B))) / 65535.0f);
            const float fine  = (static_cast<float>(hash(static_cast<uint32_t>(x) + 1000u, static_cast<uint32_t>(y) + 77u)) / 65535.0f - 0.5f) * 0.16f;
            const float v = std::clamp(stone + fine, 0.0f, 1.0f);
            unsigned char* p = &px[(static_cast<size_t>(y) * N + x) * 4];
            p[0] = static_cast<unsigned char>(v * 235.0f);
            p[1] = static_cast<unsigned char>(v * 230.0f);
            p[2] = static_cast<unsigned char>(v * 222.0f);
            p[3] = 255;
        }
    }
    m_ballastProcTex = renderer.uploadTexture(px.data(), N, N, true);
    return m_ballastTex = m_ballastProcTex;
}

// Ein Ring des Schotter-Querschnitts. k = 1: voller Querschnitt, k < 1: geschrumpft (abgerundetes Ende)
namespace {
struct BallastRing { glm::dvec3 pos, r, u; double s, k; };
constexpr double kBallTop = -0.20, kBallBot = -0.80;                         // relativ zur Schienenoberkante
constexpr double kBallOuter = (kBallTop - kBallBot) * 1.5;                   // Boeschung 1:1,5 -> 0,9 m seitlich
constexpr double kBallCap = 2.0;                                             // Laenge der Abrundung an freien Gleisenden
constexpr int    kBallCapRings = 6;

// Dreiecke fuer eine Ring-Folge (Ringe in Fahrtrichtung geordnet), Positionen relativ zu origin.
// crown[i] = (linke, rechte) Kante der Krone in der Ring-Ebene, damit auch ungleich breite Betten (Weiche) gehen.
void buildBallastMesh(const std::vector<BallastRing>& rings, const std::vector<glm::dvec2>& crown, const glm::dvec3& origin,
                      std::vector<Vertex>& verts, std::vector<uint32_t>& inds, double tile) {
    const glm::dvec2 nf[3] = { glm::normalize(glm::dvec2(-(kBallTop - kBallBot), kBallOuter)), glm::dvec2(0.0, 1.0),
                               glm::normalize(glm::dvec2(kBallTop - kBallBot, kBallOuter)) };
    verts.reserve(rings.size() * 6);
    for (size_t i = 0; i < rings.size(); ++i) {
        const BallastRing& rg = rings[i];
        const glm::dvec2 cs[4] = { { crown[i].x - kBallOuter, kBallBot }, { crown[i].x, kBallTop },
                                   { crown[i].y, kBallTop }, { crown[i].y + kBallOuter, kBallBot } };
        for (int f = 0; f < 3; ++f) {
            for (int side = 0; side < 2; ++side) {
                const glm::dvec2& c2 = cs[f + side];
                const double x = c2.x * rg.k, y = kBallBot + (c2.y - kBallBot) * rg.k;
                Vertex v;
                v.position = glm::vec3(rg.pos + rg.r * x + rg.u * y - origin);
                v.normal   = glm::vec3(glm::normalize(rg.r * nf[f].x + rg.u * nf[f].y));
                v.uv       = glm::vec2(static_cast<float>(x / tile), static_cast<float>(rg.s / tile));   // 1 Kachel = tile Meter
                verts.push_back(v);
            }
        }
    }
    for (size_t i = 0; i + 1 < rings.size(); ++i) {
        for (int f = 0; f < 3; ++f) {
            const uint32_t L0 = static_cast<uint32_t>(i * 6 + f * 2), R0 = L0 + 1;
            const uint32_t L1 = static_cast<uint32_t>((i + 1) * 6 + f * 2), R1 = L1 + 1;
            inds.insert(inds.end(), { L0, L1, R1, L0, R1, R0 });
        }
    }
}
} // namespace

void RailScene::addBallast(Renderer& renderer, const Track& tr, const glm::dvec3& cam, double radius, const Cut& cut,
                           bool capStart, bool capEnd, int trackIndex) {
    const double len = tr.length();
    const double sa = cut.start, sb = len - cut.end;      // dazwischen liegt kein Weichenmodell
    if (len < 1.0 || sb - sa < 0.5) return;

    // Ring-Positionen: Anfang, alle ~1 m, Ende (Grenzen exakt, damit am Weichenrand keine Luecke entsteht)
    std::vector<double> sv;
    sv.push_back(sa);
    const int n = std::max(1, static_cast<int>(std::lround(len)));
    const double d = len / n;
    for (int i = 1; i < n; ++i) {
        const double s = i * d;
        if (s > sa + 0.05 && s < sb - 0.05) sv.push_back(s);
    }
    sv.push_back(sb);

    const double halfW = 0.5 * static_cast<double>(std::clamp(tr.ballastWidth, 2.0f, 8.0f));
    const uint32_t tex = ballastTexture(renderer);

    size_t i0 = 0;
    while (i0 + 1 < sv.size()) {
        size_t i1 = i0 + 1;
        while (i1 + 1 < sv.size() && sv[i1] - sv[i0] < 64.0) ++i1;   // ca. 64 m pro Teilstueck
        const bool first = i0 == 0, last = i1 + 1 == sv.size();

        glm::dvec3 pa, pb, pc, tmp;
        tr.sample(sv[i0], pa, tmp);
        tr.sample(sv[i1], pb, tmp);
        tr.sample(0.5 * (sv[i0] + sv[i1]), pc, tmp);
        const double dist = std::min({ glm::length(pa - cam), glm::length(pb - cam), glm::length(pc - cam) });
        if (dist <= radius + 0.5 * (sv[i1] - sv[i0]) + 5.0) {
            std::vector<BallastRing> rings;
            if (first && capStart && cut.start <= 0.0) {          // abgerundetes Anfangsende
                const RailFrame fr = railFrameAt(tr, sv[i0]);
                for (int j = kBallCapRings; j >= 1; --j) {
                    const double e = kBallCap * j / kBallCapRings;
                    rings.push_back({ fr.pos - fr.f * e, fr.r, fr.u, sv[i0] - e, std::sqrt(std::max(0.0, 1.0 - (e / kBallCap) * (e / kBallCap))) });
                }
            }
            for (size_t i = i0; i <= i1; ++i) {
                const RailFrame fr = railFrameAt(tr, sv[i]);
                rings.push_back({ fr.pos, fr.r, fr.u, sv[i], 1.0 });
            }
            if (last && capEnd && cut.end <= 0.0) {               // abgerundetes Ende
                const RailFrame fr = railFrameAt(tr, sv[i1]);
                for (int j = 1; j <= kBallCapRings; ++j) {
                    const double e = kBallCap * j / kBallCapRings;
                    rings.push_back({ fr.pos + fr.f * e, fr.r, fr.u, sv[i1] + e, std::sqrt(std::max(0.0, 1.0 - (e / kBallCap) * (e / kBallCap))) });
                }
            }

            const std::vector<glm::dvec2> crown(rings.size(), glm::dvec2(-halfW, halfW));
            std::vector<Vertex>   verts;
            std::vector<uint32_t> inds;
            buildBallastMesh(rings, crown, rings.front().pos, verts, inds, static_cast<double>(m_ballastTile));

            ModelNode node;
            node.texture = tex;
            node.baseColor = glm::vec4(1.0f);
            glm::vec3 bmin(1e30f), bmax(-1e30f);
            for (const Vertex& v : verts) { bmin = glm::min(bmin, v.position); bmax = glm::max(bmax, v.position); }
            node.meshId = acquireMesh(renderer, verts, inds);
            node.localMin = bmin;
            node.localMax = bmax;
            node.lod = 0;
            node.setTransform(glm::mat4(1.0f));
            Run run;
            run.origin = rings.front().pos;
            run.track = trackIndex;
            run.nodes.push_back(std::move(node));
            m_runs.push_back(std::move(run));
        }
        i0 = i1;
    }
}

// Schotterbett unter einer Weiche: eine durchgehende, zur Abzweigseite breiter werdende Wanne
// (so breit wie die Schwellen + Schulter). Lage im Weichen-Rahmen (r, u, f), Ursprung = Zungenspitze.
void RailScene::addSwitchBallast(Renderer& renderer, const glm::dvec3& pos, const glm::dvec3& r, const glm::dvec3& u,
                                 const glm::dvec3& f, bool toMinusX) {
    constexpr double g2 = 0.5 * 1.5075, sleeperOut = 0.55, shoulder = 0.5;
    std::vector<BallastRing> rings;
    std::vector<glm::dvec2> crown;
    const int n = static_cast<int>(std::lround(kSwitchModelLength));
    for (int i = 0; i <= n; ++i) {
        const double z = kSwitchModelLength * i / n;
        const double zc = std::min(z, kSwitchModelRadius * 0.99);
        const double off = kSwitchModelRadius - std::sqrt(kSwitchModelRadius * kSwitchModelRadius - zc * zc);
        const double wide = g2 + sleeperOut + shoulder;
        crown.push_back(toMinusX ? glm::dvec2(-(wide + off), wide) : glm::dvec2(-wide, wide + off));
        rings.push_back({ pos + f * z, r, u, z, 1.0 });
    }
    std::vector<Vertex>   verts;
    std::vector<uint32_t> inds;
    buildBallastMesh(rings, crown, pos, verts, inds, static_cast<double>(m_ballastTile));

    ModelNode node;
    node.texture = ballastTexture(renderer);
    node.baseColor = glm::vec4(1.0f);
    glm::vec3 bmin(1e30f), bmax(-1e30f);
    for (const Vertex& v : verts) { bmin = glm::min(bmin, v.position); bmax = glm::max(bmax, v.position); }
    node.meshId = acquireMesh(renderer, verts, inds);
    node.localMin = bmin;
    node.localMax = bmax;
    node.lod = 0;
    node.setTransform(glm::mat4(1.0f));
    Run run;
    run.origin = pos;
    run.track = -1;
    run.nodes.push_back(std::move(node));
    m_switchRuns.push_back(std::move(run));
}

void RailScene::releaseSwitchRuns() {
    for (const Run& r : m_switchRuns)
        for (const ModelNode& n : r.nodes) m_freeMeshes.push_back(n.meshId);
    m_switchRuns.clear();
}

void RailScene::draw(Renderer& renderer) const {
    for (const Run& r : m_runs)
        if (!r.nodes.empty()) renderer.drawModel(r.nodes, glm::translate(glm::dmat4(1.0), r.origin));
    for (const Run& r : m_switchRuns)
        if (!r.nodes.empty()) renderer.drawModel(r.nodes, glm::translate(glm::dmat4(1.0), r.origin));
    for (const Entry& e : m_entries) {
        if (e.nodes.empty() || e.instances.empty()) continue;
        renderer.drawModelInstanced(e.nodes, e.bounds, e.instances);
    }
}