#pragma once
// ============================================================================
// Hoehenkarten laden (fuer Terrain::importGrid).
//
//  .asc / .txt   ESRI ASCII Grid (ncols, nrows, cellsize, NODATA_value ...). Austauschformat von QGIS/GDAL (AAIGrid) und
//                vieler Geodaten-Portale. Punktabstand und Luecken kommen aus der Datei.
//  .pgm          PGM (P5, 8 oder 16 Bit). Grauwert 0..max wird auf minM..maxM abgebildet.
//  .r16 / .raw   16 Bit ohne Kopf (Little Endian), quadratisch oder mit Breite. Wertebereich wie bei PGM.
//
// Ein GeoTIFF/PNG laesst sich mit GDAL umwandeln:  gdal_translate -of AAIGrid dgm.tif dgm.asc
// ============================================================================

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <fstream>
#include <limits>
#include <sstream>
#include <string>
#include <vector>

#include "terrain/terrain.h"

namespace terrainimport {

struct RawOptions {
    double cellM = 10.0;      // Punktabstand in m (nur PGM/RAW; ASC bringt ihn mit)
    double minM = 0.0;        // Hoehe fuer Grauwert 0
    double maxM = 1000.0;     // Hoehe fuer den Hoechstwert
    int    width = 0;         // nur RAW: Spalten (0 = quadratisch)
    bool   bigEndian = false; // nur RAW
};

inline std::string lower(std::string s) {
    for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

inline bool readAll(const std::string& path, std::string& out, std::string& err) {
    std::ifstream f(path, std::ios::binary);
    if (!f) { err = "Datei nicht lesbar: " + path; return false; }
    std::ostringstream ss;
    ss << f.rdbuf();
    out = ss.str();
    return true;
}

// Erkennt UTM-Zone und Halbkugel in einer .prj (WKT, wie sie GDAL/QGIS neben die .asc schreiben): "UTM_Zone_33N",
// "UTM zone 33N", AUTHORITY["EPSG","32633"] (WGS84 Nord 326xx / Sued 327xx), ETRS89 258xx (Zonen 28-38).
inline bool detectUtmFromPrj(const std::string& wkt, int& zone, bool& south) {
    const std::string u = lower(wkt);
    const size_t p = u.find("utm");
    if (p != std::string::npos) {
        const size_t z = u.find("zone", p);
        if (z != std::string::npos && z - p < 24) {
            size_t i = z + 4;
            while (i < u.size() && (u[i] == '_' || u[i] == ' ')) ++i;
            size_t j = i;
            while (j < u.size() && std::isdigit(static_cast<unsigned char>(u[j]))) ++j;
            if (j > i && j - i <= 2) {
                const int zn = std::atoi(u.substr(i, j - i).c_str());
                if (zn >= 1 && zn <= 60) {
                    zone = zn;
                    south = (j < u.size() && u[j] == 's');
                    return true;
                }
            }
        }
    }
    for (const char* key : { "\"epsg\",\"", "epsg:", "\"epsg\", \"" }) {
        size_t q = u.rfind(key);   // letzte Angabe = das Koordinatensystem der ganzen Datei
        if (q == std::string::npos) continue;
        q += std::string(key).size();
        size_t e = q;
        while (e < u.size() && std::isdigit(static_cast<unsigned char>(u[e]))) ++e;
        if (e - q != 5) continue;
        const int code = std::atoi(u.substr(q, 5).c_str());
        if (code >= 32601 && code <= 32660) { zone = code - 32600; south = false; return true; }
        if (code >= 32701 && code <= 32760) { zone = code - 32700; south = true; return true; }
        if (code >= 25828 && code <= 25838) { zone = code - 25800; south = false; return true; }
    }
    return false;
}

inline bool loadAsc(const std::string& path, HeightGrid& g, std::string& err) {
    std::string txt;
    if (!readAll(path, txt, err)) return false;

    int ncols = 0, nrows = 0;
    double cell = 0.0, dx = 0.0, dy = 0.0, nodata = -9999.0;
    bool hasNoData = false;
    double xllc = 0.0, yllc = 0.0, xllCenter = 0.0, yllCenter = 0.0;
    bool hasXc = false, hasYc = false, hasXC = false, hasYC = false;
    size_t pos = 0;
    while (pos < txt.size()) {   // Kopfzeilen: beginnen mit einem Buchstaben
        size_t e = txt.find('\n', pos);
        if (e == std::string::npos) e = txt.size();
        size_t b = pos;
        while (b < e && std::isspace(static_cast<unsigned char>(txt[b]))) ++b;
        if (b >= e) { pos = e + 1; continue; }
        if (!std::isalpha(static_cast<unsigned char>(txt[b]))) break;   // erste Datenzeile
        std::istringstream ls(txt.substr(b, e - b));
        std::string key;
        double val = 0.0;
        ls >> key >> val;
        key = lower(key);
        if (key == "ncols") ncols = static_cast<int>(val);
        else if (key == "nrows") nrows = static_cast<int>(val);
        else if (key == "cellsize") cell = val;
        else if (key == "xllcorner") { xllc = val; hasXc = true; }
        else if (key == "yllcorner") { yllc = val; hasYc = true; }
        else if (key == "xllcenter") { xllCenter = val; hasXC = true; }
        else if (key == "yllcenter") { yllCenter = val; hasYC = true; }
        else if (key == "dx") dx = val;
        else if (key == "dy") dy = val;
        else if (key == "nodata_value") { nodata = val; hasNoData = true; }
        pos = e + 1;
    }
    if (cell <= 0.0) cell = dx > 0.0 ? dx : dy;
    if (ncols < 2 || nrows < 2) { err = "ASC: ncols/nrows fehlen oder sind zu klein."; return false; }
    if (cell <= 0.0) { err = "ASC: cellsize fehlt."; return false; }
    if (static_cast<int64_t>(ncols) * nrows > 200000000LL) { err = "ASC: Karte zu gross (ueber 200 Mio. Punkte)."; return false; }

    g.w = ncols;
    g.h = nrows;
    g.cell = cell;
    g.z.assign(static_cast<size_t>(ncols) * nrows, std::numeric_limits<float>::quiet_NaN());
    g.geo = (hasXc || hasXC) && (hasYc || hasYC);
    g.utmZone = 0;
    g.utmSouth = false;
    {   // .prj neben der Datei (GDAL schreibt sie bei -of AAIGrid mit)
        const size_t dot = path.find_last_of('.');
        std::string wkt, perr;
        if (dot != std::string::npos && readAll(path.substr(0, dot) + ".prj", wkt, perr)) detectUtmFromPrj(wkt, g.utmZone, g.utmSouth);
    }
    g.xll = hasXc ? xllc : xllCenter - cell * 0.5;   // immer die Ecke links unten
    g.yll = hasYc ? yllc : yllCenter - cell * 0.5;
    const char* p = txt.c_str() + pos;
    const char* end = txt.c_str() + txt.size();
    size_t n = 0;
    const size_t total = g.z.size();
    while (n < total && p < end) {
        char* next = nullptr;
        const double v = std::strtod(p, &next);
        if (next == p) { ++p; continue; }   // unlesbares Zeichen ueberspringen
        p = next;
        const bool bad = (hasNoData && std::abs(v - nodata) < 1e-6) || v < -1.0e6 || !std::isfinite(v);
        if (!bad) g.z[n] = static_cast<float>(v);
        ++n;
    }
    if (n < total) { err = "ASC: zu wenige Werte (" + std::to_string(n) + " von " + std::to_string(total) + ")."; return false; }
    return true;
}

inline bool loadPgm(const std::string& path, const RawOptions& o, HeightGrid& g, std::string& err) {
    std::string d;
    if (!readAll(path, d, err)) return false;
    if (d.size() < 10 || d[0] != 'P' || d[1] != '5') { err = "PGM: nur Format P5 (binaer) wird gelesen."; return false; }
    size_t pos = 2;
    auto token = [&]() {
        while (pos < d.size()) {
            if (d[pos] == '#') { while (pos < d.size() && d[pos] != '\n') ++pos; }
            else if (std::isspace(static_cast<unsigned char>(d[pos]))) ++pos;
            else break;
        }
        const size_t b = pos;
        while (pos < d.size() && !std::isspace(static_cast<unsigned char>(d[pos]))) ++pos;
        return d.substr(b, pos - b);
    };
    const int w = std::atoi(token().c_str()), h = std::atoi(token().c_str()), maxv = std::atoi(token().c_str());
    ++pos;   // genau ein Leerzeichen nach maxval
    if (w < 2 || h < 2 || maxv < 1 || maxv > 65535) { err = "PGM: ungueltiger Kopf."; return false; }
    const bool wide = maxv > 255;
    const size_t need = static_cast<size_t>(w) * h * (wide ? 2 : 1);
    if (d.size() < pos + need) { err = "PGM: Datei ist zu kurz."; return false; }
    g.w = w; g.h = h; g.cell = o.cellM;
    g.z.resize(static_cast<size_t>(w) * h);
    for (size_t i = 0; i < g.z.size(); ++i) {
        const unsigned char* q = reinterpret_cast<const unsigned char*>(d.data()) + pos + i * (wide ? 2 : 1);
        const double v = wide ? static_cast<double>((q[0] << 8) | q[1]) : static_cast<double>(q[0]);
        g.z[i] = static_cast<float>(o.minM + v / maxv * (o.maxM - o.minM));
    }
    return true;
}

inline bool loadRaw16(const std::string& path, const RawOptions& o, HeightGrid& g, std::string& err) {
    std::string d;
    if (!readAll(path, d, err)) return false;
    const size_t count = d.size() / 2;
    int w = o.width;
    if (w <= 0) w = static_cast<int>(std::lround(std::sqrt(static_cast<double>(count))));
    if (w < 2 || count % static_cast<size_t>(w) != 0) { err = "RAW: Breite passt nicht zur Dateigroesse (quadratisch oder Breite angeben)."; return false; }
    const int h = static_cast<int>(count / static_cast<size_t>(w));
    if (h < 2) { err = "RAW: zu wenige Zeilen."; return false; }
    g.w = w; g.h = h; g.cell = o.cellM;
    g.z.resize(count);
    for (size_t i = 0; i < count; ++i) {
        const unsigned char* q = reinterpret_cast<const unsigned char*>(d.data()) + i * 2;
        const unsigned v = o.bigEndian ? ((q[0] << 8) | q[1]) : ((q[1] << 8) | q[0]);
        g.z[i] = static_cast<float>(o.minM + static_cast<double>(v) / 65535.0 * (o.maxM - o.minM));
    }
    return true;
}

// Waehlt das Format nach der Dateiendung
inline bool loadHeightFile(const std::string& path, const RawOptions& o, HeightGrid& g, std::string& err) {
    const size_t dot = path.find_last_of('.');
    const std::string ext = dot == std::string::npos ? std::string() : lower(path.substr(dot + 1));
    if (ext == "asc" || ext == "txt") return loadAsc(path, g, err);
    if (ext == "pgm") return loadPgm(path, o, g, err);
    if (ext == "r16" || ext == "raw") return loadRaw16(path, o, g, err);
    err = "Unbekanntes Format ." + ext + " (erlaubt: .asc, .pgm, .r16/.raw). GeoTIFF vorher mit GDAL in .asc umwandeln.";
    return false;
}

}   // namespace terrainimport
