#pragma once
// ============================================================================
// Textur-Streaming: Bild im Arbeits-Thread dekodieren, Upload im Hauptthread mit Zeitbudget (kein Hänger beim Fahren),
// dazu Freigabe nach LRU, wenn der Textur-Speicher ein Limit ueberschreitet. Handles bleiben gueltig; eine
// freigegebene Textur wird beim naechsten get() automatisch neu geladen (kein hängender Verweis).
//
//   TextureStreamer ts(renderer);
//   uint32_t h = ts.request("tex/a.png");      // einmal
//   uint32_t id = ts.get(h);                   // jeden Frame: 0 = noch nicht da (Platzhalter zeichnen)
//   ts.pump(2.0);                              // einmal pro Frame, vor beginFrame()
//   ts.trim(256ull << 20);                     // z.B. 256 MB Limit
// ============================================================================
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <fstream>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

#include "renderer/renderer.h"

class TextureStreamer {
public:
    explicit TextureStreamer(Renderer& r) : m_r(r) { m_worker = std::thread([this] { workerLoop(); }); }
    ~TextureStreamer() {
        { std::lock_guard<std::mutex> l(m_mx); m_stop = true; }
        m_cv.notify_all();
        if (m_worker.joinable()) m_worker.join();
    }
    TextureStreamer(const TextureStreamer&) = delete;
    TextureStreamer& operator=(const TextureStreamer&) = delete;

    uint32_t request(const std::string& path, bool srgb = true) {
        const std::string key = path + (srgb ? "|s" : "|l");
        const auto it = m_byKey.find(key);
        if (it != m_byKey.end()) return it->second;
        m_entries.push_back(Entry{ path, srgb });
        const uint32_t h = static_cast<uint32_t>(m_entries.size());
        m_byKey.emplace(key, h);
        enqueue(h);
        return h;
    }

    // GL-Textur-ID oder 0 (laedt noch / fehlgeschlagen). Markiert die Textur als benutzt; eine freigegebene wird neu angefordert.
    uint32_t get(uint32_t handle) {
        if (handle == 0 || handle > m_entries.size()) return 0;
        Entry& e = m_entries[handle - 1];
        e.lastUsed = m_frame;
        if (e.state == Evicted) enqueue(handle);
        return e.state == Ready ? e.tex : 0;
    }
    bool failed(uint32_t handle) const { return handle && handle <= m_entries.size() && m_entries[handle - 1].state == Failed; }

    // Einmal pro Frame im Hauptthread (GL-Kontext): fertige Bilder hochladen, hoechstens budgetMs (mindestens eins)
    void pump(double budgetMs = 2.0) {
        ++m_frame;
        const auto t0 = std::chrono::steady_clock::now();
        for (;;) {
            Result res;
            {
                std::lock_guard<std::mutex> l(m_mx);
                if (m_results.empty()) break;
                res = std::move(m_results.front());
                m_results.pop_front();
            }
            Entry& e = m_entries[res.handle - 1];
            if (e.gen != res.gen) continue;   // inzwischen freigegeben/neu angefordert
            if (!res.ok) { e.state = Failed; }
            else {
                uint32_t id = res.dds ? m_r.loadDdsTexture(res.path, e.srgb) : m_r.uploadTexture(res.rgba.data(), res.w, res.h, e.srgb);
                if (id) {
                    e.tex = id; e.state = Ready; e.lastUsed = m_frame;
                    e.bytes = res.dds ? static_cast<size_t>(1) << 20 : static_cast<size_t>(res.w) * res.h * 4 * 4 / 3;   // grob (RGBA + Mips)
                    m_bytes += e.bytes;
                } else e.state = Failed;
            }
            const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
            if (ms >= budgetMs) break;
        }
    }

    // Gibt die am laengsten unbenutzten Texturen frei, bis der Speicher unter maxBytes liegt.
    // Texturen, die in diesem oder dem vorigen Frame gebraucht wurden, bleiben.
    void trim(size_t maxBytes) {
        while (m_bytes > maxBytes) {
            int best = -1;
            uint64_t bestUsed = UINT64_MAX;
            for (size_t i = 0; i < m_entries.size(); ++i) {
                const Entry& e = m_entries[i];
                if (e.state == Ready && e.lastUsed + 2 < m_frame && e.lastUsed < bestUsed) { bestUsed = e.lastUsed; best = static_cast<int>(i); }
            }
            if (best < 0) return;
            release(static_cast<uint32_t>(best) + 1);
        }
    }
    void release(uint32_t handle) {
        if (handle == 0 || handle > m_entries.size()) return;
        Entry& e = m_entries[handle - 1];
        if (e.state == Ready) { m_r.releaseTexture(e.tex); m_bytes -= std::min(m_bytes, e.bytes); }
        e.tex = 0; e.bytes = 0; e.state = Evicted; ++e.gen;
    }

    size_t bytesInUse() const { return m_bytes; }
    size_t pending() const { std::lock_guard<std::mutex> l(m_mx); return m_jobs.size() + m_results.size(); }

private:
    enum State { Evicted, Queued, Ready, Failed };
    struct Entry { std::string path; bool srgb = true; State state = Evicted; uint32_t tex = 0; size_t bytes = 0; uint64_t lastUsed = 0; uint32_t gen = 0; };
    struct Job    { uint32_t handle; uint32_t gen; std::string path; };
    struct Result { uint32_t handle = 0; uint32_t gen = 0; bool ok = false, dds = false; std::string path; std::vector<unsigned char> rgba; int w = 0, h = 0; };

    void enqueue(uint32_t h) {
        Entry& e = m_entries[h - 1];
        e.state = Queued;
        { std::lock_guard<std::mutex> l(m_mx); m_jobs.push_back(Job{ h, e.gen, e.path }); }
        m_cv.notify_one();
    }
    static std::string lower(std::string s) { for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c))); return s; }

    void workerLoop() {
        for (;;) {
            Job job;
            {
                std::unique_lock<std::mutex> l(m_mx);
                m_cv.wait(l, [this] { return m_stop || !m_jobs.empty(); });
                if (m_stop) return;
                job = std::move(m_jobs.front());
                m_jobs.pop_front();
            }
            Result r;
            r.handle = job.handle; r.gen = job.gen; r.path = job.path;
            const size_t dot = job.path.find_last_of('.');
            const std::string ext = dot == std::string::npos ? std::string() : lower(job.path.substr(dot));
            std::string dds;
            if (ext == ".dds") dds = job.path;
            else if (dot != std::string::npos && std::ifstream(job.path.substr(0, dot) + ".dds", std::ios::binary).good()) dds = job.path.substr(0, dot) + ".dds";   // wie loadTextureFile: .dds bevorzugt
            if (!dds.empty()) { r.dds = true; r.path = dds; r.ok = std::ifstream(dds, std::ios::binary).good(); }
            else r.ok = Renderer::decodeImageFile(job.path, r.rgba, r.w, r.h);   // stb_image ist threadsicher
            { std::lock_guard<std::mutex> l(m_mx); m_results.push_back(std::move(r)); }
        }
    }

    Renderer& m_r;
    std::vector<Entry> m_entries;                       // nur Hauptthread
    std::unordered_map<std::string, uint32_t> m_byKey;  // nur Hauptthread
    size_t   m_bytes = 0;
    uint64_t m_frame = 0;

    mutable std::mutex m_mx;
    std::condition_variable m_cv;
    std::deque<Job> m_jobs;
    std::deque<Result> m_results;
    bool m_stop = false;
    std::thread m_worker;
};
