set(CMAKE_SYSTEM_NAME Windows)
set(CMAKE_SYSTEM_PROCESSOR x86_64)

# MinGW Compiler zuweisen
set(CMAKE_C_COMPILER x86_64-w64-mingw32-gcc)
set(CMAKE_CXX_COMPILER x86_64-w64-mingw32-g++)

# Wichtig für Bibliotheken wie Jolt/SDL3: CMake anweisen, die Windows-Build-Pfade zu simulieren
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)

# Verhindert, dass CMake versucht, Linux-Interne Test-Pfade für Compiler-Tests zu nutzen
set(CMAKE_CROSSCOMPILING TRUE)
