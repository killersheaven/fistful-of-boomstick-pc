cmake_minimum_required(VERSION 3.20)

# ============================================================================
# YOUR_GAME_NAME - Static Recompilation
#
# Copy this template to your game project root and customize:
#   1. Change the project name below
#   2. Set XBOXRECOMP_DIR to where you cloned xboxrecomp
#   3. Adjust source file lists as you add game-specific code
#   4. Add any game-specific compile definitions or link libraries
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
# Option A: xboxrecomp as a subdirectory (simplest)
#   Place xboxrecomp/ next to your game project and use a relative path.
#
# Option B: find_package (if you install xboxrecomp system-wide)
#   find_package(xboxrecomp REQUIRED)
#
# Adjust this path to point to your xboxrecomp clone:
set(XBOXRECOMP_DIR "/home/claude/sp00nznet/xboxrecomp" CACHE PATH
    "Path to the xboxrecomp toolkit root directory")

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

# Core game sources
set(GAME_SOURCES
    src/main.c
    src/recomp_manual.c
    src/settings.c
    # Add game-specific sources here, e.g.:
    # src/asset_loader.c
    # src/custom_renderer.c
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

# Link against the xboxrecomp umbrella target (all 6 runtime libraries)
target_link_libraries(${PROJECT_NAME} PRIVATE xboxrecomp)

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

# ── Game-specific additions ─────────────────────────────────────
#
# Add any game-specific libraries, loaders, or custom renderers below.
# Examples:
#
# # Custom texture loader for your game's format
# target_sources(${PROJECT_NAME} PRIVATE src/texture_loader.c)
#
# # If your game uses RenderWare, you may need a RW bridge layer
# target_sources(${PROJECT_NAME} PRIVATE src/rw_bridge.c)
#
# # Additional compile definitions for debugging
# target_compile_definitions(${PROJECT_NAME} PRIVATE
#     ENABLE_ICALL_TRACE=1
#     VERBOSE_KERNEL_LOG=1
# )

if(WIN32)
  set_source_files_properties(src/game.rc PROPERTIES OBJECT_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/src/gpu/splash.rgba)
endif()
