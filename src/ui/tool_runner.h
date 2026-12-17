#pragma once
// ============================================================================
// Externe Programme (z. B. die Python-Skripte) im Hintergrund starten, ohne das Bild anzuhalten.
//  - start(command): fuehrt eine Shell-Zeile aus, Ausgabe (stdout + stderr) wird mitgeschrieben
//  - running() / output() / exitCode(): jederzeit abfragbar (thread-sicher)
//  - takeFinished(): liefert einmalig true, sobald der Prozess fertig ist
//  Ein Abbrechen gibt es nicht (der Prozess laeuft zu Ende). Beim Beenden des Programms wird nicht gewartet.
// ============================================================================
#include <atomic>
#include <cstdio>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#ifndef _WIN32
#include <sys/wait.h>
#endif

class ToolRunner {
public:
    ~ToolRunner() { if (m_th.joinable()) m_th.detach(); }   // der Zustand gehoert dem Thread mit (shared_ptr), kein Zugriff nach dem Beenden

    // Argument fuer die Shell in Anfuehrungszeichen setzen (Leerzeichen, Anfuehrungszeichen sind erlaubt)
    static std::string quote(const std::string& s) {
#ifdef _WIN32
        std::string r = "\"";
        for (char c : s) { if (c == '"') r += "\\\""; else r += c; }
        return r + "\"";
#else
        std::string r = "'";
        for (char c : s) { if (c == '\'') r += "'\\''"; else r += c; }
        return r + "'";
#endif
    }

    // "python3 -u <script> <args...>" (Windows: "python")
    static std::string pythonCommand(const std::string& script, const std::vector<std::string>& args) {
#ifdef _WIN32
        std::string cmd = "python -u " + quote(script);
#else
        std::string cmd = "python3 -u " + quote(script);
#endif
        for (const std::string& a : args) cmd += " " + quote(a);
        return cmd;
    }

    bool start(const std::string& command) {
        if (running()) return false;
        if (m_th.joinable()) m_th.join();   // vorheriger Lauf ist fertig
        auto s = std::make_shared<State>();
        s->running = true;
        m_s = s;
        const std::string cmd = command + " 2>&1";
        m_th = std::thread([s, cmd]() {
#ifdef _WIN32
            FILE* p = _popen(cmd.c_str(), "r");
#else
            FILE* p = popen(cmd.c_str(), "r");
#endif
            int code = -1;
            if (!p) {
                std::lock_guard<std::mutex> lk(s->mu);
                s->out = "Programm konnte nicht gestartet werden.\n";
            } else {
                char buf[512];
                while (fgets(buf, sizeof(buf), p)) {
                    std::lock_guard<std::mutex> lk(s->mu);
                    for (char* c = buf; *c; ++c) if (*c == '\r') *c = '\n';   // Fortschrittsanzeigen mit \r werden eigene Zeilen
                    s->out += buf;
                    if (s->out.size() > 65536) s->out.erase(0, s->out.size() - 32768);   // nur das Ende behalten
                }
#ifdef _WIN32
                code = _pclose(p);
#else
                const int rc = pclose(p);
                code = WIFEXITED(rc) ? WEXITSTATUS(rc) : -1;
#endif
            }
            s->code = code;
            s->finished = true;
            s->running = false;
        });
        return true;
    }

    bool running() const { return m_s && m_s->running; }
    int exitCode() const { return m_s ? m_s->code.load() : -1; }
    std::string output() const {
        if (!m_s) return std::string();
        std::lock_guard<std::mutex> lk(m_s->mu);
        return m_s->out;
    }
    // true genau einmal, nachdem der Prozess fertig ist
    bool takeFinished() {
        if (!m_s || !m_s->finished) return false;
        return !m_s->reported.exchange(true);
    }

private:
    struct State {
        std::mutex mu;
        std::string out;
        std::atomic<bool> running{false}, finished{false}, reported{false};
        std::atomic<int> code{-1};
    };
    std::shared_ptr<State> m_s;
    std::thread m_th;
};
