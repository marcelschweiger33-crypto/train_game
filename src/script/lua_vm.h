#pragma once
// ============================================================================
// LuaJIT-Anbindung (Engine). Skripte liegen in <exe-Ordner>/scripts/ und laufen in einer eingeschraenkten Umgebung:
//  - geoeffnet werden nur base, package, table, string, math, bit, os (nur time/clock/date/difftime)
//  - NICHT verfuegbar: io, debug, ffi, jit, os.execute/remove/rename/exit/getenv, dofile/loadfile, package.loadlib, C-Module
//  - Module werden ueber require("name") aus scripts/ geladen, F6 laedt sie neu (Entwicklung)
// Fehler werden mit Lua-Traceback auf std::cerr gemeldet und nie als Exception weitergereicht: ein Skriptfehler darf das Spiel nicht beenden.
// ============================================================================
#include <cstdio>
#include <iostream>
#include <string>
#include <vector>

#include <lua.hpp>
#if __has_include(<luajit.h>)
#include <luajit.h>
#else
#error "Es werden Lua-Header, aber nicht die von LuaJIT gefunden (vermutlich ein System-Lua). In CMakeLists.txt muss include(cmake/luajit.cmake) und target_link_libraries(... luajit) stehen."
#endif

namespace script {

class Engine {
public:
    static Engine& get() { static Engine e; return e; }
    ~Engine() { shutdown(); }

    // dir = Ordner mit den Skripten (mit abschliessendem / oder \)
    bool init(const std::string& dir) {
        shutdown();
        m_dir = dir;
        m_L = luaL_newstate();
        if (!m_L) { std::cerr << "Lua: Zustand konnte nicht angelegt werden." << std::endl; return false; }
        auto open = [&](const char* name, lua_CFunction f) { lua_pushcfunction(m_L, f); lua_pushstring(m_L, name); lua_call(m_L, 1, 0); };
        open("", luaopen_base);
        open(LUA_LOADLIBNAME, luaopen_package);
        open(LUA_TABLIBNAME, luaopen_table);
        open(LUA_STRLIBNAME, luaopen_string);
        open(LUA_MATHLIBNAME, luaopen_math);
        open(LUA_BITLIBNAME, luaopen_bit);
        open(LUA_OSLIBNAME, luaopen_os);
        // Einschraenken (os: nur Zeit; base: kein Dateizugriff; package: nur unser Ordner, keine C-Module)
        luaL_dostring(m_L,
            "os.execute=nil os.remove=nil os.rename=nil os.exit=nil os.getenv=nil os.tmpname=nil os.setlocale=nil\n"
            "dofile=nil loadfile=nil\n"
            "package.loadlib=nil package.cpath='' package.preload={} package.loaders={package.loaders[1],package.loaders[2]}\n");
        std::string p = dir;
        for (char& c : p) if (c == '\\') c = '/';
        lua_getglobal(m_L, "package");
        lua_pushstring(m_L, (p + "?.lua").c_str());
        lua_setfield(m_L, -2, "path");
        lua_pop(m_L, 1);
        return true;
    }
    void shutdown() { if (m_L) { lua_close(m_L); m_L = nullptr; } }
    bool ok() const { return m_L != nullptr; }
    lua_State* L() const { return m_L; }
    const std::string& dir() const { return m_dir; }

    // Module neu laden (Zustand in den Modulen geht verloren). Bindings muessen danach neu registriert werden: das macht der Aufrufer.
    void unloadModules() {
        if (!m_L) return;
        luaL_dostring(m_L, "for k in pairs(package.loaded) do if k:match('^s_') or k:match('^scn_') then package.loaded[k]=nil end end");
    }

    // require("module") und Funktion `fn` auf den Stack legen. false = Modul/Funktion fehlt (Fehler ist gemeldet).
    bool begin(const char* module, const char* fn) {
        if (!m_L) return false;
        lua_getglobal(m_L, "require");
        lua_pushstring(m_L, module);
        if (!protectedCall(1, 1)) return false;
        if (!lua_istable(m_L, -1)) { std::cerr << "Lua: Modul " << module << " liefert keine Tabelle." << std::endl; lua_pop(m_L, 1); return false; }
        lua_getfield(m_L, -1, fn);
        lua_remove(m_L, -2);
        if (!lua_isfunction(m_L, -1)) { std::cerr << "Lua: " << module << "." << fn << " ist keine Funktion." << std::endl; lua_pop(m_L, 1); return false; }
        return true;
    }
    // Funktion + nargs Argumente liegen auf dem Stack. Ergebnisse (nres) bleiben auf dem Stack, bei Fehler ist der Stack bereinigt.
    bool invoke(int nargs, int nres) { return protectedCall(nargs, nres); }
    void pop(int n = 1) { lua_pop(m_L, n); }

    // Zahl/Text/Bool aus einer Tabelle (Index idx) lesen
    double num(int idx, const char* key, double def = 0.0) const {
        lua_getfield(m_L, idx, key);
        const double v = lua_isnumber(m_L, -1) ? lua_tonumber(m_L, -1) : def;
        lua_pop(m_L, 1);
        return v;
    }
    bool boolean(int idx, const char* key, bool def = false) const {
        lua_getfield(m_L, idx, key);
        const bool v = lua_isnil(m_L, -1) ? def : (lua_toboolean(m_L, -1) != 0);
        lua_pop(m_L, 1);
        return v;
    }
    std::string str(int idx, const char* key) const {
        lua_getfield(m_L, idx, key);
        std::string v = lua_isstring(m_L, -1) ? lua_tostring(m_L, -1) : "";
        lua_pop(m_L, 1);
        return v;
    }

private:
    static int traceback(lua_State* L) {
        const char* msg = lua_tostring(L, 1);
        luaL_traceback(L, L, msg ? msg : "(Fehlerobjekt)", 1);
        return 1;
    }
    bool protectedCall(int nargs, int nres) {
        const int base = lua_gettop(m_L) - nargs;
        lua_pushcfunction(m_L, &Engine::traceback);
        lua_insert(m_L, base);
        const int rc = lua_pcall(m_L, nargs, nres, base);
        lua_remove(m_L, base);
        if (rc != 0) {
            std::cerr << "Lua-Fehler: " << (lua_tostring(m_L, -1) ? lua_tostring(m_L, -1) : "?") << std::endl;
            lua_pop(m_L, 1);
            return false;
        }
        return true;
    }

    lua_State* m_L = nullptr;
    std::string m_dir;
};

}  // namespace script