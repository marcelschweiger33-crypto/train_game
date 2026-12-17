cmake_minimum_required(VERSION 3.20)
project(train_game VERSION 1.0.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# 1. Quelldateien des eigenen Projekts aus src/ sammeln (mit CONFIGURE_DEPENDS)
file(GLOB_RECURSE PROJECT_SOURCES CONFIGURE_DEPENDS
    "src/*.cpp"
    "src/*.h"
    "src/*.hpp"
)

# ImGuizmo: ImGuizmo.cpp irgendwo unter externel/ImGuizmo-1.10 suchen (auch in einem Unterordner).
# Der Ordner, in dem die Datei liegt, wird als Include-Pfad verwendet.
file(GLOB_RECURSE IMGUIZMO_FOUND "${CMAKE_CURRENT_SOURCE_DIR}/externel/ImGuizmo-1.10/ImGuizmo.cpp")
if(NOT IMGUIZMO_FOUND)
    file(GLOB IMGUIZMO_TOP "${CMAKE_CURRENT_SOURCE_DIR}/externel/ImGuizmo-1.10/*")
    message(FATAL_ERROR "ImGuizmo.cpp nicht gefunden unter externel/ImGuizmo-1.10. Inhalt des Ordners: ${IMGUIZMO_TOP}")
endif()
list(GET IMGUIZMO_FOUND 0 IMGUIZMO_CPP)
get_filename_component(IMGUIZMO_DIR "${IMGUIZMO_CPP}" DIRECTORY)

# 2. Hauptziel (Executable) erstellen inklusive Glad und ImGui-Quelldateien
add_executable(${PROJECT_NAME}
    ${PROJECT_SOURCES}
    # Glad C-Datei
    "externel/glad/src/glad.c"
    # ImGui-Kern-Dateien
    "externel/imgui-1.93.0/imgui.cpp"
    "externel/imgui-1.93.0/imgui_draw.cpp"
    "externel/imgui-1.93.0/imgui_tables.cpp"
    "externel/imgui-1.93.0/imgui_widgets.cpp"
    # ImGui Backends für SDL3 und OpenGL
    "externel/imgui-1.93.0/backends/imgui_impl_sdl3.cpp"
    "externel/imgui-1.93.0/backends/imgui_impl_opengl3.cpp"
    # ImGuizmo (Gizmo fuer den Map-Editor)
    "${IMGUIZMO_CPP}"
    # Jolt: Debug-Renderer-Quellen sind in libJolt.a nicht enthalten -> direkt mitkompilieren
    "externel/JoltPhysics-5.6.0/Jolt/Renderer/DebugRenderer.cpp"
    "externel/JoltPhysics-5.6.0/Jolt/Renderer/DebugRendererSimple.cpp"
)

# nlohmann/json (nur Header): Ordner, in dem "nlohmann/json.hpp" liegt.
#   - komplettes Repo (wie bei dir)  -> externel/json-3.12.0/include
#   - nur die Single-Header-Variante              -> externel/json-3.12.0/single_include
set(JSON_INCLUDE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/externel/json-3.12.0/include")
if(NOT EXISTS "${JSON_INCLUDE_DIR}/nlohmann/json.hpp")
    message(FATAL_ERROR "nlohmann/json.hpp nicht gefunden unter ${JSON_INCLUDE_DIR} - JSON_INCLUDE_DIR in CMakeLists.txt anpassen.")
endif()

# 3. Includepfade (Header-Verzeichnisse) bekannt geben
target_include_directories(${PROJECT_NAME} PRIVATE
    "src"
    "externel/glad/include"
    "externel/glm-1.0.3"
    "externel/imgui-1.93.0"
    "externel/imgui-1.93.0/backends"
    "${IMGUIZMO_DIR}"
    "${JSON_INCLUDE_DIR}"
)

# 4. SDL3 einbinden
add_subdirectory(externel/SDL-release-3.4.18)
target_link_libraries(${PROJECT_NAME} PRIVATE SDL3::SDL3)

# 5. JoltPhysics einbinden
# Debug-Renderer in Debug UND Release mitkompilieren (definiert JPH_DEBUG_RENDERER fuer alle Targets)
set(DEBUG_RENDERER_IN_DEBUG_AND_RELEASE ON CACHE BOOL "" FORCE)
add_subdirectory(externel/JoltPhysics-5.6.0/Build)
target_link_libraries(${PROJECT_NAME} PRIVATE Jolt)
target_compile_definitions(${PROJECT_NAME} PRIVATE JPH_DEBUG_RENDERER)

# 5b. LuaJIT 2.1 (externel/LuaJIT-2.1) bauen und einbinden: Spiellogik laeuft in scripts/*.lua
# --- LuaJIT 2.1 bauen (direkt hier, keine zusaetzliche Datei noetig) ---
# ============================================================================
# LuaJIT 2.1 aus externel/ bauen und als statisches Ziel "luajit" bereitstellen.
#  - Ordner wird gesucht: externel/LuaJIT*, externel/luajit* (muss src/lj_arch.h enthalten)
#  - Quellen werden in den Build-Ordner KOPIERT (LuaJIT baut nur "in place"; so bleibt externel/ sauber)
#  - Linux/macOS/MinGW: make BUILDMODE=static  (make/gmake/mingw32-make)    MSVC: msvcbuild.bat static
# Nutzung:   include(cmake/luajit.cmake)   danach   target_link_libraries(<ziel> PRIVATE luajit)
# ============================================================================
include(ExternalProject)

file(GLOB _LJ_CANDIDATES LIST_DIRECTORIES true
    "${CMAKE_CURRENT_SOURCE_DIR}/externel/LuaJIT*"
    "${CMAKE_CURRENT_SOURCE_DIR}/externel/luajit*")
set(LUAJIT_SRC_DIR "")
foreach(_c ${_LJ_CANDIDATES})
    if(IS_DIRECTORY "${_c}" AND EXISTS "${_c}/src/lj_arch.h")
        set(LUAJIT_SRC_DIR "${_c}")
        break()
    endif()
endforeach()
if(NOT LUAJIT_SRC_DIR)
    message(FATAL_ERROR "LuaJIT nicht gefunden: erwartet wird externel/LuaJIT-2.1 (mit src/lj_arch.h). Gefundene Kandidaten: ${_LJ_CANDIDATES}")
endif()
message(STATUS "LuaJIT: ${LUAJIT_SRC_DIR}")

set(_LJ_BUILD_DIR "${CMAKE_BINARY_DIR}/luajit-src")
set(_LJ_SRC "${_LJ_BUILD_DIR}/src")

if(MSVC)
    set(_LJ_LIB "${_LJ_SRC}/lua51.lib")
    set(_LJ_BUILD_CMD cmd /c "cd /d \"${_LJ_SRC}\" && msvcbuild.bat static")
else()
    find_program(LUAJIT_MAKE NAMES make gmake mingw32-make)
    if(NOT LUAJIT_MAKE)
        message(FATAL_ERROR "LuaJIT braucht 'make' (make, gmake oder mingw32-make) im PATH.")
    endif()
    set(_LJ_LIB "${_LJ_SRC}/libluajit.a")
    set(_LJ_ENV "")
    if(APPLE)
        set(_LJ_ENV ${CMAKE_COMMAND} -E env MACOSX_DEPLOYMENT_TARGET=11.0)   # LuaJIT verlangt die Angabe auf macOS
    endif()
    # nur die Bibliothek bauen (das luajit-Programm ist nicht noetig): "src" Unterverzeichnis, Ziel libluajit.a
    set(_LJ_BUILD_CMD ${_LJ_ENV} ${LUAJIT_MAKE} -C "${_LJ_BUILD_DIR}" BUILDMODE=static CC=${CMAKE_C_COMPILER})
endif()

ExternalProject_Add(luajit_build
    PREFIX            "${CMAKE_BINARY_DIR}/luajit-ep"
    SOURCE_DIR        "${_LJ_BUILD_DIR}"
    DOWNLOAD_COMMAND  ${CMAKE_COMMAND} -E copy_directory "${LUAJIT_SRC_DIR}" "${_LJ_BUILD_DIR}"
    CONFIGURE_COMMAND ""
    BUILD_COMMAND     ${_LJ_BUILD_CMD}
    BUILD_IN_SOURCE   1
    INSTALL_COMMAND   ""
    BUILD_BYPRODUCTS  "${_LJ_LIB}"
)

file(MAKE_DIRECTORY "${_LJ_SRC}")   # Include-Ordner muss beim Konfigurieren existieren
add_library(luajit STATIC IMPORTED GLOBAL)
set_target_properties(luajit PROPERTIES
    IMPORTED_LOCATION "${_LJ_LIB}"
    INTERFACE_INCLUDE_DIRECTORIES "${_LJ_SRC}")
add_dependencies(luajit luajit_build)
if(UNIX AND NOT APPLE)
    set_property(TARGET luajit PROPERTY INTERFACE_LINK_LIBRARIES m dl)
endif()
# --- Ende LuaJIT ---
target_link_libraries(${PROJECT_NAME} PRIVATE luajit)
add_dependencies(${PROJECT_NAME} luajit_build)

# Lua-Skripte neben die .exe kopieren (bei jedem Build; Spiel liest <Ordner der exe>/scripts/)
if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/scripts")
    add_custom_command(TARGET ${PROJECT_NAME} POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_directory
                "${CMAKE_CURRENT_SOURCE_DIR}/scripts" "$<TARGET_FILE_DIR:${PROJECT_NAME}>/scripts"
        COMMENT "Lua-Skripte kopieren")
endif()

if(WIN32)
    # 1. Erzwingt das statische Linken der C/C++ Laufzeitbibliotheken
    set(CMAKE_EXE_LINKER_FLAGS "${CMAKE_EXE_LINKER_FLAGS} -static -static-libgcc -static-libstdc++")
    # 2. SDL3 und ImGui benötigen zusätzliche Windows-Systembibliotheken
    target_link_libraries(${PROJECT_NAME} PRIVATE
        opengl32
        imm32
        version
        winmm
        setupapi
        gdi32
    )
endif()

# 6. Plattformabhängige OpenGL-Bibliotheken verknüpfen
if(WIN32)
    target_link_libraries(${PROJECT_NAME} PRIVATE opengl32)
elseif(APPLE)
    find_package(OpenGL REQUIRED)
    target_link_libraries(${PROJECT_NAME} PRIVATE OpenGL::GL)
else()
    find_package(OpenGL REQUIRED)
    target_link_libraries(${PROJECT_NAME} PRIVATE OpenGL::GL dl pthread)
endif()