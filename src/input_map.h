#pragma once
// ============================================================================
// Eingabe-Abstraktion: Aktionen statt fester Tasten. Tastatur UND Gamepad, einstellbar, gespeichert in input.json.
// ============================================================================
#include <string>
#include <vector>
#include <fstream>
#include <filesystem>
#include <cmath>
#include <SDL3/SDL.h>
#include <nlohmann/json.hpp>

enum class Action {
    ThrottleUp, ThrottleDown, ThrottleZero, Reverser, BrakeApply, BrakeRelease, EmergencyBrake,
    ToggleHud, ToggleSwitch, ToggleCab, Pause, ToggleMode, Count
};

class InputMap {
public:
    static constexpr int kCount = static_cast<int>(Action::Count);

    InputMap() { setDefaults(); }

    static const char* label(Action a) {
        static const char* n[kCount] = { "Fahrstufe hoeher", "Fahrstufe niedriger", "Fahrstufe 0", "Wendeschalter", "Bremse anziehen",
                                         "Bremse loesen", "Vollbremsung (halten)", "Fahrpult ein/aus", "Weiche stellen",
                                         "Fuehrerstand-Kamera", "Pause", "Spiel/Editor umschalten" };
        return n[static_cast<int>(a)];
    }

    void setDefaults() {
        const SDL_Keycode k[kCount] = { SDLK_UP, SDLK_DOWN, SDLK_X, SDLK_R, SDLK_B, SDLK_V, SDLK_SPACE, SDLK_H, SDLK_T, SDLK_C, SDLK_ESCAPE, SDLK_F10 };
        const SDL_GamepadButton b[kCount] = { SDL_GAMEPAD_BUTTON_DPAD_UP, SDL_GAMEPAD_BUTTON_DPAD_DOWN, SDL_GAMEPAD_BUTTON_SOUTH,
                                              SDL_GAMEPAD_BUTTON_WEST, SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER, SDL_GAMEPAD_BUTTON_LEFT_SHOULDER,
                                              SDL_GAMEPAD_BUTTON_INVALID, SDL_GAMEPAD_BUTTON_BACK, SDL_GAMEPAD_BUTTON_EAST,
                                              SDL_GAMEPAD_BUTTON_NORTH, SDL_GAMEPAD_BUTTON_START, SDL_GAMEPAD_BUTTON_INVALID };
        for (int i = 0; i < kCount; ++i) { m_key[i] = k[i]; m_pad[i] = b[i]; }
    }

    // --- Laden / Speichern (fehlende Schluessel behalten die Standardwerte) ---
    bool load(const std::string& path) {
        std::ifstream f(path);
        if (!f) return false;
        try {
            nlohmann::json j = nlohmann::json::parse(f);
            for (int i = 0; i < kCount; ++i) {
                const std::string id = idOf(i);
                if (!j.contains(id)) continue;
                const auto& e = j[id];
                if (e.contains("key") && e["key"].is_string()) {
                    const SDL_Keycode kc = SDL_GetKeyFromName(e["key"].get<std::string>().c_str());
                    if (kc != SDLK_UNKNOWN) m_key[i] = kc;
                }
                if (e.contains("pad") && e["pad"].is_string()) {
                    const SDL_GamepadButton gb = SDL_GetGamepadButtonFromString(e["pad"].get<std::string>().c_str());
                    if (gb != SDL_GAMEPAD_BUTTON_INVALID) m_pad[i] = gb;
                }
            }
        } catch (...) { return false; }   // defekte Datei: Standardwerte bleiben, Datei wird nicht ueberschrieben
        return true;
    }
    bool save(const std::string& path) const {
        nlohmann::json j;
        for (int i = 0; i < kCount; ++i) {
            j[idOf(i)]["key"] = SDL_GetKeyName(m_key[i]);
            if (const char* p = SDL_GetGamepadStringForButton(m_pad[i])) j[idOf(i)]["pad"] = p;
        }
        std::ofstream f(path + ".tmp");
        if (!f) return false;
        f << j.dump(2);
        f.close();
        std::error_code ec;
        std::filesystem::rename(path + ".tmp", path, ec);
        return !ec;
    }

    // --- Belegung ---
    SDL_Keycode key(Action a) const { return m_key[static_cast<int>(a)]; }
    void rebind(Action a, SDL_Keycode k) {
        for (int i = 0; i < kCount; ++i) if (m_key[i] == k && i != static_cast<int>(a)) m_key[i] = SDLK_UNKNOWN;   // keine Doppelbelegung
        m_key[static_cast<int>(a)] = k;
    }
    std::string keyName(Action a) const { const char* n = SDL_GetKeyName(key(a)); return (n && *n) ? n : "-"; }

    // Taste gedrueckt -> Aktion (false: keine Aktion gebunden)
    bool fromKey(SDL_Keycode k, Action& out) const {
        for (int i = 0; i < kCount; ++i)
            if (m_key[i] == k && static_cast<Action>(i) != Action::EmergencyBrake) { out = static_cast<Action>(i); return true; }
        return false;
    }
    bool fromPadButton(SDL_GamepadButton b, Action& out) const {
        for (int i = 0; i < kCount; ++i)
            if (m_pad[i] == b && b != SDL_GAMEPAD_BUTTON_INVALID) { out = static_cast<Action>(i); return true; }
        return false;
    }

    // --- Gamepad ---
    void onDeviceEvent(const SDL_Event& e) {
        if (e.type == SDL_EVENT_GAMEPAD_ADDED && !m_pads.size()) { if (SDL_Gamepad* g = SDL_OpenGamepad(e.gdevice.which)) m_pads.push_back(g); }
        if (e.type == SDL_EVENT_GAMEPAD_REMOVED) {
            for (size_t i = 0; i < m_pads.size(); ++i)
                if (SDL_GetGamepadID(m_pads[i]) == e.gdevice.which) { SDL_CloseGamepad(m_pads[i]); m_pads.erase(m_pads.begin() + i); break; }
        }
    }
    void openExisting() {
        int n = 0;
        if (SDL_JoystickID* ids = SDL_GetGamepads(&n)) {
            for (int i = 0; i < n && m_pads.empty(); ++i) if (SDL_Gamepad* g = SDL_OpenGamepad(ids[i])) m_pads.push_back(g);
            SDL_free(ids);
        }
    }
    void shutdown() { for (SDL_Gamepad* g : m_pads) SDL_CloseGamepad(g); m_pads.clear(); }

    // Pro Frame: Linker Stick hoch/runter schaltet die Fahrstufe (Flanke), linker Trigger = Vollbremsung
    void pollPad(std::vector<Action>& out) {
        if (m_pads.empty()) { m_stickState = 0; return; }
        const float y = SDL_GetGamepadAxis(m_pads[0], SDL_GAMEPAD_AXIS_LEFTY) / 32767.0f;
        const int s = y < -0.6f ? 1 : (y > 0.6f ? -1 : 0);   // hoch = Fahrstufe +
        if (s != m_stickState) { if (s == 1) out.push_back(Action::ThrottleUp); if (s == -1) out.push_back(Action::ThrottleDown); m_stickState = s; }
    }
    // Vollbremsung: Taste gehalten oder linker Trigger
    bool emergencyHeld() const {
        const bool* ks = SDL_GetKeyboardState(nullptr);
        const SDL_Scancode sc = SDL_GetScancodeFromKey(key(Action::EmergencyBrake), nullptr);
        if (sc != SDL_SCANCODE_UNKNOWN && ks[sc]) return true;
        return !m_pads.empty() && SDL_GetGamepadAxis(m_pads[0], SDL_GAMEPAD_AXIS_LEFT_TRIGGER) > 16000;
    }
    bool hasPad() const { return !m_pads.empty(); }

private:
    static std::string idOf(int i) {
        static const char* ids[kCount] = { "throttleUp", "throttleDown", "throttleZero", "reverser", "brakeApply", "brakeRelease",
                                           "emergencyBrake", "toggleHud", "toggleSwitch", "toggleCab", "pause", "toggleMode" };
        return ids[i];
    }
    SDL_Keycode       m_key[kCount];
    SDL_GamepadButton m_pad[kCount];
    std::vector<SDL_Gamepad*> m_pads;
    int m_stickState = 0;
};
