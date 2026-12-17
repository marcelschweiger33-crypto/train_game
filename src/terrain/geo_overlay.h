#pragma once
// ============================================================================
// Koordinatenumrechnung (UTM, jede Zone, Nord- und Suedhalbkugel) und Lage der importierten Hoehenkarte.
//
//  - GeoRef: wo liegt die importierte Hoehenkarte in der Welt? (UTM-Zone, Mitte der Karte in UTM, Mitte im Spiel, Massstab).
//    Wird beim Import in <map>/terrain/georef.json gespeichert. Gebraucht fuer Folge-Importe (weitere Abschnitte kommen
//    automatisch an die richtige Stelle) und fuer das Zuschneiden von Luftbild-Kacheln.
//  Die Hoehenkarte muss in UTM vorliegen (EPSG:326xx Nord, 327xx Sued, oder ETRS89 258xx).
//  Fuer Oesterreich gilt UTM-Zone 33 (EPSG:32633).
// ============================================================================

#include <algorithm>
#include <cmath>
#include <fstream>
#include <string>
#include <vector>

#include <glm/glm.hpp>
#include <nlohmann/json.hpp>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

namespace geo {

// UTM-Zone fuer eine Laenge (1..60)
inline int utmZoneForLon(double lonDeg) {
    int z = static_cast<int>(std::floor((lonDeg + 180.0) / 6.0)) + 1;
    return std::clamp(z, 1, 60);
}

// --- UTM (WGS84), Krueger-Reihe 3. Ordnung (Fehler unter 1 mm). south: Suedhalbkugel (Nordwert + 10 000 000 m) ---------
inline void latLonToUtm(double latDeg, double lonDeg, int zone, double& E, double& N, bool south = false) {
    const double a = 6378137.0, f = 1.0 / 298.257223563, k0 = 0.9996;
    const double n = f / (2.0 - f);
    const double A = a / (1.0 + n) * (1.0 + n * n / 4.0 + n * n * n * n / 64.0);
    const double al[3] = { n / 2.0 - 2.0 * n * n / 3.0 + 5.0 * n * n * n / 16.0, 13.0 * n * n / 48.0 - 3.0 * n * n * n / 5.0, 61.0 * n * n * n / 240.0 };
    const double lon0 = (6.0 * zone - 183.0) * M_PI / 180.0;
    const double phi = latDeg * M_PI / 180.0, dl = lonDeg * M_PI / 180.0 - lon0;
    const double c = 2.0 * std::sqrt(n) / (1.0 + n);
    const double t = std::sinh(std::atanh(std::sin(phi)) - c * std::atanh(c * std::sin(phi)));
    const double xi = std::atan2(t, std::cos(dl));
    const double eta = std::atanh(std::sin(dl) / std::sqrt(1.0 + t * t));
    double sx = xi, se = eta;
    for (int j = 1; j <= 3; ++j) {
        sx += al[j - 1] * std::sin(2.0 * j * xi) * std::cosh(2.0 * j * eta);
        se += al[j - 1] * std::cos(2.0 * j * xi) * std::sinh(2.0 * j * eta);
    }
    E = 500000.0 + k0 * A * se;
    N = k0 * A * sx + (south ? 10000000.0 : 0.0);
}

inline void utmToLatLon(double E, double N, int zone, double& latDeg, double& lonDeg, bool south = false) {
    const double a = 6378137.0, f = 1.0 / 298.257223563, k0 = 0.9996;
    const double n = f / (2.0 - f);
    const double A = a / (1.0 + n) * (1.0 + n * n / 4.0 + n * n * n * n / 64.0);
    const double be[3] = { n / 2.0 - 2.0 * n * n / 3.0 + 37.0 * n * n * n / 96.0, n * n / 48.0 + n * n * n / 15.0, 17.0 * n * n * n / 480.0 };
    const double de[3] = { 2.0 * n - 2.0 * n * n / 3.0 - 2.0 * n * n * n, 7.0 * n * n / 3.0 - 8.0 * n * n * n / 5.0, 56.0 * n * n * n / 15.0 };
    const double lon0 = (6.0 * zone - 183.0) * M_PI / 180.0;
    if (south) N -= 10000000.0;
    const double xi = N / (k0 * A), eta = (E - 500000.0) / (k0 * A);
    double xi1 = xi, eta1 = eta;
    for (int j = 1; j <= 3; ++j) {
        xi1 -= be[j - 1] * std::sin(2.0 * j * xi) * std::cosh(2.0 * j * eta);
        eta1 -= be[j - 1] * std::cos(2.0 * j * xi) * std::sinh(2.0 * j * eta);
    }
    const double chi = std::asin(std::sin(xi1) / std::cosh(eta1));
    double phi = chi;
    for (int j = 1; j <= 3; ++j) phi += de[j - 1] * std::sin(2.0 * j * chi);
    const double lam = lon0 + std::atan2(std::sinh(eta1), std::cos(xi1));
    latDeg = phi * 180.0 / M_PI;
    lonDeg = lam * 180.0 / M_PI;
}

// --- Lage der Hoehenkarte in der Welt ----------------------------------------------------------------------------
struct GeoRef {
    bool   valid = false;
    int    zone = 0;                       // UTM-Zone 1..60
    bool   south = false;                  // Suedhalbkugel
    double centerE = 0.0, centerN = 0.0;   // UTM der Kartenmitte (Mitte zwischen erstem und letztem Datenpunkt)
    double centerX = 0.0, centerZ = 0.0;   // dieselbe Stelle im Spiel
    double hScale = 1.0;                   // wie beim Import
    // Hoehenbezug der ersten Karte: Folge-Importe (weitere Abschnitte) benutzen denselben, damit die Hoehen an den Naehten passen
    bool   hasHeightRef = false;
    double refHeight = 0.0, baseHeight = 0.0, vScale = 1.0;

    // Norden = -Z (wie beim Import)
    glm::dvec2 toWorld(double E, double N) const { return glm::dvec2((E - centerE) * hScale + centerX, -(N - centerN) * hScale + centerZ); }
    void toUtm(double x, double z, double& E, double& N) const {
        E = (x - centerX) / hScale + centerE;
        N = -(z - centerZ) / hScale + centerN;
    }
    void toLatLon(double x, double z, double& lat, double& lon) const {
        double E, N;
        toUtm(x, z, E, N);
        utmToLatLon(E, N, zone, lat, lon, south);
    }
    glm::dvec2 fromLatLon(double lat, double lon) const {
        double E, N;
        latLonToUtm(lat, lon, zone, E, N, south);
        return toWorld(E, N);
    }
    // Sieht das nach UTM aus (und nicht nach Laengen-/Breitengrad oder einem anderen System wie EPSG:3035)?
    bool plausible() const {
        return zone >= 1 && zone <= 60 && centerE > 100000.0 && centerE < 900000.0 && centerN > 0.0 && centerN < 10000001.0;
    }
};

inline bool saveGeoRef(const std::string& path, const GeoRef& g) {
    nlohmann::json j = { { "zone", g.zone }, { "south", g.south }, { "centerE", g.centerE }, { "centerN", g.centerN },
                         { "centerX", g.centerX }, { "centerZ", g.centerZ }, { "hScale", g.hScale },
                        { "hasHeightRef", g.hasHeightRef }, { "refHeight", g.refHeight }, { "baseHeight", g.baseHeight }, { "vScale", g.vScale } };
    std::ofstream f(path);
    if (!f) return false;
    f << j.dump(2);
    return static_cast<bool>(f);
}

inline bool loadGeoRef(const std::string& path, GeoRef& g) {
    std::ifstream f(path);
    if (!f) return false;
    try {
        const nlohmann::json j = nlohmann::json::parse(f);
        GeoRef r;
        r.zone = j.value("zone", 0);
        r.south = j.value("south", false);
        r.centerE = j.at("centerE").get<double>();
        r.centerN = j.at("centerN").get<double>();
        r.centerX = j.value("centerX", 0.0);
        r.centerZ = j.value("centerZ", 0.0);
        r.hScale = j.value("hScale", 1.0);
        r.hasHeightRef = j.value("hasHeightRef", false);
        r.refHeight = j.value("refHeight", 0.0);
        r.baseHeight = j.value("baseHeight", 0.0);
        r.vScale = j.value("vScale", 1.0);
        if (r.zone < 1 || r.zone > 60) return false;   // aeltere Dateien ohne Zone: Lage unbekannt, neu importieren/eintragen
        if (!(r.hScale > 0.0) || !std::isfinite(r.centerE) || !std::isfinite(r.centerN)) return false;
        r.valid = true;
        g = r;
        return true;
    } catch (...) {
        return false;
    }
}

}   // namespace geo
