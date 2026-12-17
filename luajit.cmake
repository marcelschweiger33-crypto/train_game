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
