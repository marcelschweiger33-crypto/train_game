#pragma once
// ============================================================================
// Audio ohne Asset-Dateien: der Zugklang wird synthetisiert (SDL3-Audio-Stream, ein Mono-Kanal, Float).
//  - Fahrmotor (Summen, Tonhoehe und Lautstaerke aus Geschwindigkeit und Zugkraft)
//  - Rollgeraeusch (Rauschen, steigt mit der Geschwindigkeit)
//  - Schienenstoesse (Klack alle `jointSpacing` Meter, im Takt der Geschwindigkeit)
//  - Bremsquietschen (Bremse bei Fahrt), Kurvenquietschen (Kurvenwiderstand)
// Die Klangwerte setzt der Hauptthread per setState(); der Audio-Thread liest sie atomar.
// render() hat keine SDL-Abhaengigkeit (testbar).
// ============================================================================
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <vector>
#include <iostream>
#include <SDL3/SDL.h>

class TrainAudio {
public:
    struct State { float speed = 0, throttle = 0, brake = 0, curve = 0; };   // m/s, 0..1, 0..1, 0..1 (Kurven-Quietschen)

    ~TrainAudio() { shutdown(); }

    bool init(int sampleRate = 44100) {
        m_rate = static_cast<float>(sampleRate);
        SDL_AudioSpec spec{};
        spec.format = SDL_AUDIO_F32;
        spec.channels = 1;
        spec.freq = sampleRate;
        m_stream = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, &TrainAudio::callback, this);
        if (!m_stream) { std::cerr << "Audio nicht verfuegbar: " << SDL_GetError() << std::endl; return false; }
        SDL_ResumeAudioStreamDevice(m_stream);
        return true;
    }
    void shutdown() { if (m_stream) { SDL_DestroyAudioStream(m_stream); m_stream = nullptr; } }
    bool ready() const { return m_stream != nullptr; }

    void setState(const State& s, bool muted) {
        m_speed.store(std::abs(s.speed), std::memory_order_relaxed);
        m_throttle.store(std::abs(s.throttle), std::memory_order_relaxed);
        m_brake.store(s.brake, std::memory_order_relaxed);
        m_curve.store(s.curve, std::memory_order_relaxed);
        m_muted.store(muted, std::memory_order_relaxed);
    }
    void setVolume(float v) { m_volume.store(v < 0 ? 0 : (v > 1 ? 1 : v), std::memory_order_relaxed); }

    // Erzeugt n Samples (Audio-Thread oder Test)
    void render(float* out, int n) {
        const float speed = m_speed.load(std::memory_order_relaxed), thr = m_throttle.load(std::memory_order_relaxed);
        const float brk = m_brake.load(std::memory_order_relaxed), crv = m_curve.load(std::memory_order_relaxed);
        const float vol = m_muted.load(std::memory_order_relaxed) ? 0.0f : m_volume.load(std::memory_order_relaxed);
        const float kTwoPi = 6.2831853f;

        // Zielwerte; die Lautstaerken werden pro Sample geglaettet (keine Knackser)
        const float motorTarget = std::min(1.0f, 0.25f * thr + speed / 40.0f) * (speed > 0.05f || thr > 0.05f ? 1.0f : 0.15f);
        const float rollTarget  = std::min(1.0f, speed / 30.0f);
        const float brakeTarget = (brk > 0.05f && speed > 1.5f) ? std::min(1.0f, brk) * std::min(1.0f, speed / 8.0f) * (speed < 12.0f ? 1.0f : 0.35f) : 0.0f;
        const float curveTarget = std::min(1.0f, crv) * std::min(1.0f, speed / 10.0f);
        const float motorHz = 55.0f + speed * 5.0f + thr * 30.0f;
        const float clackHz = speed / kJointSpacing;   // Stoesse pro Sekunde

        for (int i = 0; i < n; ++i) {
            m_motorVol += (motorTarget - m_motorVol) * 0.0008f;
            m_rollVol  += (rollTarget  - m_rollVol)  * 0.0008f;
            m_brakeVol += (brakeTarget - m_brakeVol) * 0.0015f;
            m_curveVol += (curveTarget - m_curveVol) * 0.0010f;

            m_ph1 += kTwoPi * motorHz / m_rate;   if (m_ph1 > kTwoPi) m_ph1 -= kTwoPi;
            m_ph2 += kTwoPi * motorHz * 2.01f / m_rate; if (m_ph2 > kTwoPi) m_ph2 -= kTwoPi;
            const float motor = (std::sin(m_ph1) * 0.6f + std::sin(m_ph2) * 0.25f) * m_motorVol * 0.35f;

            const float noise = nextNoise();
            m_lp += (noise - m_lp) * 0.08f;                         // Tiefpass: dumpfes Rollen
            const float roll = m_lp * m_rollVol * 1.2f;

            m_clackPh += clackHz / m_rate;
            if (m_clackPh >= 1.0f) { m_clackPh -= 1.0f; m_clack = 1.0f; }
            const float clack = nextNoise() * m_clack * 0.5f * std::min(1.0f, speed / 5.0f);
            m_clack *= 0.9965f;

            m_hp = noise - m_lp2; m_lp2 += (noise - m_lp2) * 0.35f;  // Hochpass: Quietschen (Rauschen)
            m_sqPh += kTwoPi * (2300.0f + 400.0f * std::sin(m_sqMod)) / m_rate; if (m_sqPh > kTwoPi) m_sqPh -= kTwoPi;
            m_sqMod += kTwoPi * 3.0f / m_rate; if (m_sqMod > kTwoPi) m_sqMod -= kTwoPi;
            const float squeal = (std::sin(m_sqPh) * 0.5f + m_hp * 0.4f) * (m_brakeVol * 0.28f + m_curveVol * 0.2f);

            float s = (motor + roll + clack + squeal) * vol;
            out[i] = s > 1.0f ? 1.0f : (s < -1.0f ? -1.0f : s);
        }
    }

private:
    static constexpr float kJointSpacing = 12.0f;   // m zwischen Schienenstoessen (nur Klang)

    static void SDLCALL callback(void* user, SDL_AudioStream* stream, int additional, int /*total*/) {
        TrainAudio* self = static_cast<TrainAudio*>(user);
        const int samples = additional / static_cast<int>(sizeof(float));
        if (samples <= 0) return;
        if (self->m_buf.size() < static_cast<size_t>(samples)) self->m_buf.resize(samples);
        self->render(self->m_buf.data(), samples);
        SDL_PutAudioStreamData(stream, self->m_buf.data(), samples * static_cast<int>(sizeof(float)));
    }
    float nextNoise() { m_rng = m_rng * 1664525u + 1013904223u; return (static_cast<int32_t>(m_rng) >> 8) / 8388608.0f; }

    SDL_AudioStream* m_stream = nullptr;
    float m_rate = 44100.0f;
    std::atomic<float> m_speed{0}, m_throttle{0}, m_brake{0}, m_curve{0}, m_volume{0.6f};
    std::atomic<bool>  m_muted{false};
    std::vector<float> m_buf;
    float m_motorVol = 0, m_rollVol = 0, m_brakeVol = 0, m_curveVol = 0;
    float m_ph1 = 0, m_ph2 = 0, m_lp = 0, m_lp2 = 0, m_hp = 0, m_sqPh = 0, m_sqMod = 0, m_clackPh = 0, m_clack = 0;
    uint32_t m_rng = 12345u;
};
