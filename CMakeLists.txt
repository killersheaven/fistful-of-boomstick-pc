cmake_minimum_required(VERSION 3.20)

# ============================================================================
# Evil Dead: A Fistful of Boomstick - static recompilation (Killers' Heaven)
#
# Needs a patched xboxrecomp checkout (see README.md). Point at it with
#   -DXBOXRECOMP_DIR=/path/to/xboxrecomp   or the XBOXRECOMP environment
# variable. With neither, ./xboxrecomp next to this file is used.
# ============================================================================

project(fistful_of_boomstick C CXX)
if(WIN32)
    enable_language(RC)
endif()

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)

# Common definitions
add_compile_definitions(
    WIN32_LEAN_AND_MEAN
    NOMINMAX
)

# ── xboxrecomp toolkit ──────────────────────────────────────────
#
# Resolution order: -DXBOXRECOMP_DIR, then $XBOXRECOMP (the variable regen.sh
# uses too), then ./xboxrecomp beside this file (where README.md clones it).
if(DEFINED ENV{XBOXRECOMP} AND NOT "$ENV{XBOXRECOMP}" STREQUAL "")
    set(_xr_default "$ENV{XBOXRECOMP}")
else()
    set(_xr_default "${CMAKE_CURRENT_SOURCE_DIR}/xboxrecomp")
endif()
set(XBOXRECOMP_DIR "${_xr_default}" CACHE PATH
    "Path to the patched xboxrecomp toolkit root directory")
if(NOT EXISTS "${XBOXRECOMP_DIR}/CMakeLists.txt")
    message(FATAL_ERROR
        "xboxrecomp not found at '${XBOXRECOMP_DIR}'.\n"
        "Clone it (see README.md) and pass -DXBOXRECOMP_DIR=<path> "
        "or set the XBOXRECOMP environment variable.")
endif()

# The LGPL code the toolkit took from xemu (the APU and the NV2A register
# core) is built as its own library, xboxrecomp_lgpl.dll, which sits next to
# the game. See docs/LICENSING.md.
option(FOB_LGPL_SHARED "LGPL code in its own DLL (off: linked in, for testing only)" ON)
set(XBOXRECOMP_LGPL_SHARED ${FOB_LGPL_SHARED} CACHE BOOL "" FORCE)
set(XBOXRECOMP_LGPL_HOST "${PROJECT_NAME}.exe" CACHE STRING "" FORCE)

# Add xboxrecomp as a subdirectory -- this builds all 6 runtime libraries
# and provides the 'xboxrecomp' umbrella target to link against.
add_subdirectory(${XBOXRECOMP_DIR} ${CMAKE_BINARY_DIR}/xboxrecomp)

# ── Recompiled game executable ──────────────────────────────────

# Collect generated recompiled code.
# The recomp pipeline outputs files into src/recomp/gen/.
# With --split 1000, you get gen_0000.c, gen_0001.c, etc.
# CONFIGURE_DEPENDS so re-running the recompiler picks up added/removed files
# without a manual re-configure. A plain GLOB is evaluated once at configure
# time, so a newly generated file (an extra chunk, recomp_stubs_unresolved.c)
# is silently left out of the build and shows up as unresolved externals.
file(GLOB RECOMP_GEN_SOURCES CONFIGURE_DEPENDS "src/recomp/gen/*.c")
# The generated code is machine-written: every flag test is "if ((_fa == 0))"
# and some helper macros are defined twice, which Clang warns about hundreds
# of times per file. Those warnings say nothing about the game, so they are
# off for the generated files only.
if(CMAKE_C_COMPILER_ID MATCHES "Clang")
    set_source_files_properties(${RECOMP_GEN_SOURCES} PROPERTIES
        COMPILE_OPTIONS "-Wno-parentheses-equality;-Wno-macro-redefined")
endif()

# Core game sources
set(GAME_SOURCES
    src/main.c
    src/recomp_manual.c
    src/settings.c
)

# The recomp pipeline also generates a dispatch header and function declarations.
# These are included by the generated .c files:
#   src/recomp/gen/recomp_funcs.h    - extern declarations for all recompiled functions
#   src/recomp/recomp_dispatch.h     - binary search dispatch table
#   src/recomp/recomp_types.h        - register model, ICALL macros, MEM helpers

add_executable(${PROJECT_NAME}
    ${GAME_SOURCES}
    ${RECOMP_GEN_SOURCES}
)

# The toolkit's runtime libraries, plus the LGPL library and the exports it
# calls back into (xboxrecomp/src/lgpl/CMakeLists.txt).
xboxrecomp_link_game(${PROJECT_NAME})

# Include paths for generated recomp headers
target_include_directories(${PROJECT_NAME} PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/src
    ${CMAKE_CURRENT_SOURCE_DIR}/src/recomp
    ${XBOXRECOMP_DIR}/include
    ${XBOXRECOMP_DIR}/src
)

if(WIN32)
# The Direct3D 11 render back end (GPU combiners, resolution scaling).
target_sources(${PROJECT_NAME} PRIVATE src/gpu/fob_d3d11.cpp src/game.rc)
target_include_directories(${PROJECT_NAME} PRIVATE ${XBOXRECOMP_DIR}/src)
set_source_files_properties(src/gpu/fob_d3d11.cpp PROPERTIES COMPILE_OPTIONS "-std=c++17;-O2")
target_link_options(${PROJECT_NAME} PRIVATE -static-libgcc -static-libstdc++ -static)
# The launcher: the shared Killers' Heaven launcher (kh-launcher/, SDL2) with
# this game's settings. It writes settings.ini and starts the game. SDL2 is
# linked statically, so Launcher.exe stays a single file; only the launcher
# uses SDL, the game does not.
set(SDL2_MINGW "" CACHE PATH "SDL2-devel-<ver>-mingw: its x86_64-w64-mingw32 folder")
if(NOT SDL2_MINGW)
    message(FATAL_ERROR "Set SDL2_MINGW to the x86_64-w64-mingw32 folder of SDL2-devel-2.30.9-mingw "
                        "(https://github.com/libsdl-org/SDL/releases/tag/release-2.30.9)")
endif()
add_executable(Launcher WIN32
    src/launcher/launcher.c
    src/launcher/xbd.c
    src/launcher/launcher.rc
    kh-launcher/khl.c
    ${XBOXRECOMP_DIR}/src/input/keyboard.c
    ${XBOXRECOMP_DIR}/src/input/input_map.c)
target_include_directories(Launcher PRIVATE kh-launcher ${SDL2_MINGW}/include/SDL2
    ${XBOXRECOMP_DIR}/src/input ${XBOXRECOMP_DIR}/src ${XBOXRECOMP_DIR}/include)
target_link_libraries(Launcher PRIVATE ${SDL2_MINGW}/lib/libSDL2.a
    setupapi winmm imm32 version ole32 oleaut32 shell32 gdi32 user32 advapi32 cfgmgr32 uuid)
target_link_options(Launcher PRIVATE -static)
# Windows SDK libraries needed at link time
target_link_libraries(${PROJECT_NAME} PRIVATE
    d3dcompiler
    d3d11
    dxgi
    dxguid
    $<IF:$<BOOL:${MINGW}>,xinput1_4,xinput>   # see src/input/CMakeLists.txt
    winmm
    # Lets the fault handler resolve the host RIP back to the generated
    # function's symbol, i.e. to the guest function that faulted.
    dbghelp
)

endif()

# MSVC-specific: large address aware, increase section limit for big generated files
if(MSVC)
    target_link_options(${PROJECT_NAME} PRIVATE
        /LARGEADDRESSAWARE
    )
    # The generated code files can be very large. Increase object file section limit.
    target_compile_options(${PROJECT_NAME} PRIVATE /bigobj)
endif()

# ── Resource dependencies ───────────────────────────────────────
# Debug switches such as ENABLE_ICALL_TRACE=1 can be added with
# -DCMAKE_C_FLAGS=-DENABLE_ICALL_TRACE=1 at configure time.
if(WIN32)
  set_source_files_properties(src/game.rc PROPERTIES OBJECT_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/src/gpu/splash.rgba)
endif()
