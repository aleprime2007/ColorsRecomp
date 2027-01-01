cmake_minimum_required(VERSION 3.20)

# ---------------------------------------------------------------------------
# ColorsRecomp build wrapper
#
# This repository is a ModernGekko fork: the runtime lives in this tree and
# the per-game module is generated from recompiled/.  Configure normally and
# this file builds two isolated child projects with bounded inner parallelism:
#
#   build/moderngekko-build/  ModernGekko runner and its runtime
#   build/module-build/       g<id>_recomp module (src/module wrapper)
#
# The runner child is this same source tree configured with
# COLORS_RUNTIME_ONLY=ON, which makes this file fall through to the ordinary
# ModernGekko project below.  Keeping the runtime in a child build is what
# lets `cmake --build build -j` stay safe on memory-constrained hosts: the
# outer -j only schedules two stamp targets, while each child caps its own
# compiler jobs.
# ---------------------------------------------------------------------------
if(NOT COLORS_RUNTIME_ONLY)
    project(ColorsRecomp LANGUAGES C CXX)

    set(CMAKE_C_STANDARD 11)
    set(CMAKE_C_STANDARD_REQUIRED ON)
    if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
        set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
    endif()

    option(COLORS_NATIVE_ARCH "Tune the recompiled module for the build CPU" ON)
    set(COLORS_MODULE_OPT_LEVEL "2" CACHE STRING
        "Optimization level (0-3) used to compile the recompiled chunks")

    # -----------------------------------------------------------------------
    # Paths and prerequisites.
    # -----------------------------------------------------------------------
    set(COLORS_GENERATED_DIR "${CMAKE_SOURCE_DIR}/recompiled/generated" CACHE PATH
        "DolRecomp output directory (generated.h, generated_smc.txt, chunks/)")
    set(COLORS_GAME_DIR "${CMAKE_SOURCE_DIR}/game" CACHE PATH
        "Extracted Sonic Colors game root (contains sys/main.dol)")
    set(COLORS_GAME_DOL "${COLORS_GAME_DIR}/sys/main.dol" CACHE FILEPATH
        "main.dol used to hash recompiled chunks")

    # The ModernGekko sources are this repository; its Dolphin/RecompCore
    # checkout is the vendored submodule.
    set(COLORS_RUNTIME_VENDOR_DIR "${CMAKE_SOURCE_DIR}/vendor/dolphin")
    set(COLORS_GXRUNTIME_DIR "${COLORS_RUNTIME_VENDOR_DIR}/GXRuntime")
    set(COLORS_MODULE_TEMPLATE_DIR "${COLORS_RUNTIME_VENDOR_DIR}/module-template")
    set(COLORS_CHASSIS_ABI_DIR
        "${COLORS_RUNTIME_VENDOR_DIR}/Source/Core/Core/PowerPC/StaticRecomp")

    if(NOT EXISTS "${COLORS_RUNTIME_VENDOR_DIR}/CMakeLists.txt" OR
       NOT EXISTS "${COLORS_MODULE_TEMPLATE_DIR}/CMakeLists.txt" OR
       NOT EXISTS "${COLORS_GXRUNTIME_DIR}/src/core/cpu.c" OR
       NOT EXISTS "${COLORS_RUNTIME_VENDOR_DIR}/Externals/SDL/SDL/CMakeLists.txt")
        message(FATAL_ERROR
            "ModernGekko's vendored dependencies are not initialized.\n"
            "Run: git submodule update --init --recursive")
    endif()

    if(NOT EXISTS "${COLORS_GENERATED_DIR}/generated.h")
        message(FATAL_ERROR
            "Recompiled output not found at ${COLORS_GENERATED_DIR}.\n"
            "Recompile game/sys/main.dol with DolRecomp first.")
    endif()
    if(NOT EXISTS "${COLORS_GENERATED_DIR}/generated_smc.txt")
        message(FATAL_ERROR
            "Missing ${COLORS_GENERATED_DIR}/generated_smc.txt (DolRecomp output "
            "is incomplete).")
    endif()
    if(NOT EXISTS "${COLORS_GAME_DOL}")
        message(FATAL_ERROR
            "Game boot DOL not found at ${COLORS_GAME_DOL}.\n"
            "Extract your own copy of Sonic Colors into ${COLORS_GAME_DIR}.")
    endif()

    file(GLOB COLORS_CHUNKS CONFIGURE_DEPENDS
        "${COLORS_GENERATED_DIR}/chunks/*.c")
    list(LENGTH COLORS_CHUNKS COLORS_CHUNK_COUNT)
    if(COLORS_CHUNK_COUNT EQUAL 0)
        message(FATAL_ERROR
            "No recompiled chunks found in ${COLORS_GENERATED_DIR}/chunks")
    endif()

    # -----------------------------------------------------------------------
    # Disc ID.  The boot header carries it (SNCE8P here); fall back to the
    # known Sonic Colors US id when boot.bin is unavailable.
    # -----------------------------------------------------------------------
    set(COLORS_GAME_ID "" CACHE STRING
        "Disc ID of game/sys/main.dol (used for the module name)")
    if(NOT COLORS_GAME_ID)
        set(_colors_game_id "SNCE8P")
        if(EXISTS "${COLORS_GAME_DIR}/sys/boot.bin")
            file(READ "${COLORS_GAME_DIR}/sys/boot.bin" _colors_boot
                 OFFSET 0 LIMIT 6)
            string(REGEX REPLACE "[^A-Za-z0-9]" "" _colors_boot "${_colors_boot}")
            if(_colors_boot)
                set(_colors_game_id "${_colors_boot}")
            endif()
            unset(_colors_boot)
        endif()
        set(COLORS_GAME_ID "${_colors_game_id}" CACHE STRING
            "Disc ID of game/sys/main.dol (used for the module name)" FORCE)
        unset(_colors_game_id)
    endif()
    set(COLORS_MODULE_NAME "g${COLORS_GAME_ID}_recomp")

    # Regional disc IDs for the same executable (one module build serves all
    # supported regions).
    set(MODERNGEKKO_REQUIRED_DISK_ID_NTSCU "SNCE8P" CACHE STRING
        "Required NTSC-U disc ID (same executable as other Sonic Colors regions)")
    set(MODERNGEKKO_REQUIRED_DISK_ID_PAL "SNCP8P" CACHE STRING
        "Required PAL disc ID (same executable as other Sonic Colors regions)")
    set(MODERNGEKKO_REQUIRED_DISK_ID_NTSCJ "SNCJ8P" CACHE STRING
        "Required NTSC-J disc ID (same executable as other Sonic Colors regions)")

    # -----------------------------------------------------------------------
    # Build locations and bounded job counts.
    # -----------------------------------------------------------------------
    set(COLORS_RUNTIME_BUILD_DIR "${CMAKE_BINARY_DIR}/moderngekko-build")
    set(COLORS_MODULE_BUILD_DIR "${CMAKE_BINARY_DIR}/module-build")
    set(COLORS_MODULE_STAGE_DIR "${CMAKE_BINARY_DIR}/module-generated")
    set(COLORS_MODULES_DIR "${CMAKE_BINARY_DIR}/modules")
    set(COLORS_RUNNER
        "${COLORS_RUNTIME_BUILD_DIR}/ColorsRecomp${CMAKE_EXECUTABLE_SUFFIX}")
    set(COLORS_MODULE_FILE
        "${COLORS_MODULE_BUILD_DIR}/${COLORS_MODULE_NAME}${CMAKE_SHARED_LIBRARY_SUFFIX}")

    cmake_host_system_information(RESULT _colors_mem_mb QUERY TOTAL_PHYSICAL_MEMORY)

    set(COLORS_RUNTIME_JOBS "" CACHE STRING
        "Parallel jobs for the ModernGekko build (default: RAM based)")
    if(NOT COLORS_RUNTIME_JOBS)
        # Dolphin's heavy C++ TUs can approach ~1.5 GiB each; reserve 2 GiB for
        # the OS and cap at 4 so a 14 GiB host stays clear of the OOM killer.
        math(EXPR _colors_jobs "(${_colors_mem_mb} - 2048) / 1536")
        if(_colors_jobs LESS 1)
            set(_colors_jobs 1)
        elseif(_colors_jobs GREATER 4)
            set(_colors_jobs 4)
        endif()
        set(COLORS_RUNTIME_JOBS "${_colors_jobs}" CACHE STRING
            "Parallel jobs for the ModernGekko build (default: RAM based)" FORCE)
        unset(_colors_jobs)
    endif()

    set(COLORS_MODULE_JOBS "" CACHE STRING
        "Parallel jobs for the recompiled module build (default: RAM based)")
    if(NOT COLORS_MODULE_JOBS)
        # The generated chunks are smaller than Dolphin's TUs (~0.5-0.8 GiB
        # each), so a slightly wider cap is safe.  The module build runs after
        # the runtime build, never concurrently with it.
        math(EXPR _colors_jobs "(${_colors_mem_mb} - 2048) / 768")
        if(_colors_jobs LESS 1)
            set(_colors_jobs 1)
        elseif(_colors_jobs GREATER 6)
            set(_colors_jobs 6)
        endif()
        set(COLORS_MODULE_JOBS "${_colors_jobs}" CACHE STRING
            "Parallel jobs for the recompiled module build (default: RAM based)" FORCE)
        unset(_colors_jobs)
    endif()

    # Prefer Ninja for the inner builds: it bounds jobs with --parallel and,
    # with CMAKE_NINJA_FORCE_RESPONSE_FILE, survives the module's ~450-object
    # link.
    find_program(COLORS_NINJA_EXECUTABLE ninja)
    if(COLORS_NINJA_EXECUTABLE)
        set(COLORS_INNER_GENERATOR Ninja)
    else()
        set(COLORS_INNER_GENERATOR "${CMAKE_GENERATOR}")
    endif()

    # -----------------------------------------------------------------------
    # ModernGekko runtime.
    # -----------------------------------------------------------------------
    include(ExternalProject)

    set(COLORS_RUNTIME_CMAKE_ARGS
        -DCMAKE_BUILD_TYPE=Release
        # The child re-reads this file; this sentinel selects the ordinary
        # ModernGekko project instead of recursing into the wrapper again.
        -DCOLORS_RUNTIME_ONLY=ON
        -DMODERNGEKKO_ENABLE_DOLPHIN_RUNTIME=ON
        -DMODERNGEKKO_ENABLE_DYNAMIC_MODULES=ON
        -DMODERNGEKKO_ENABLE_DOLPHIN_TESTS=OFF
        -DMODERNGEKKO_ENABLE_DISC_TOOL=OFF
        -DBUILD_TESTING=OFF
        # Long-term project identity; keeps the user directory and window title
        # recognisable while the underlying runtime is ModernGekko.
        -DMODERNGEKKO_FRONTEND_NAME="Colors Recompiled"
        -DMODERNGEKKO_DEFAULT_WINDOW_TITLE="Colors Recompiled"
        -DMODERNGEKKO_RUNNER_OUTPUT_NAME=ColorsRecomp
        -DMODERNGEKKO_USER_DIRECTORY_NAME=ColorsRecomp
        -DMODERNGEKKO_REQUIRED_DISC_ID=${COLORS_GAME_ID}
        -DMODERNGEKKO_REQUIRED_DISK_ID_NTSCU=${MODERNGEKKO_REQUIRED_DISK_ID_NTSCU}
        -DMODERNGEKKO_REQUIRED_DISK_ID_PAL=${MODERNGEKKO_REQUIRED_DISK_ID_PAL}
        -DMODERNGEKKO_REQUIRED_DISK_ID_NTSCJ=${MODERNGEKKO_REQUIRED_DISK_ID_NTSCJ}
        -DCMAKE_INSTALL_PREFIX=${COLORS_RUNTIME_BUILD_DIR}/install)
    if(CMAKE_C_COMPILER)
        list(APPEND COLORS_RUNTIME_CMAKE_ARGS
            -DCMAKE_C_COMPILER=${CMAKE_C_COMPILER})
    endif()
    if(CMAKE_CXX_COMPILER)
        list(APPEND COLORS_RUNTIME_CMAKE_ARGS
            -DCMAKE_CXX_COMPILER=${CMAKE_CXX_COMPILER})
    endif()

    # ModernGekko's Wayland frontend needs the wayland-protocols XML files.
    # Some distributions don't package them, but SDL (vendored below) ships the
    # exact three files.  Prefer the system copy when it exists so distro
    # updates win.
    set(_colors_sdl_wayland_protocols
        "${COLORS_RUNTIME_VENDOR_DIR}/Externals/SDL/SDL/wayland-protocols")
    if(NOT EXISTS "/usr/share/wayland-protocols/stable/xdg-shell/xdg-shell.xml" AND
       EXISTS "${_colors_sdl_wayland_protocols}/xdg-shell.xml")
        list(APPEND COLORS_RUNTIME_CMAKE_ARGS
            -DMODERNGEKKO_XDG_SHELL_XML=${_colors_sdl_wayland_protocols}/xdg-shell.xml
            -DMODERNGEKKO_XDG_DECORATION_XML=${_colors_sdl_wayland_protocols}/xdg-decoration-unstable-v1.xml
            -DMODERNGEKKO_IDLE_INHIBIT_XML=${_colors_sdl_wayland_protocols}/idle-inhibit-unstable-v1.xml)
    endif()
    unset(_colors_sdl_wayland_protocols)

    # Dolphin's link commands are long enough to exceed the shell's argument
    # limit, and CMake only emits response files for Ninja when this variable
    # is set.  It is read by the generator at configure time, so it must be in
    # the environment of the configure command (and of the build command for
    # regeneration).
    set(COLORS_INNER_ENV "${CMAKE_COMMAND}" -E env
        CMAKE_NINJA_FORCE_RESPONSE_FILE=1)

    ExternalProject_Add(colors_moderngekko
        SOURCE_DIR "${CMAKE_SOURCE_DIR}"
        BINARY_DIR "${COLORS_RUNTIME_BUILD_DIR}"
        CONFIGURE_COMMAND
            ${COLORS_INNER_ENV}
            "${CMAKE_COMMAND}" -S "${CMAKE_SOURCE_DIR}" -B "${COLORS_RUNTIME_BUILD_DIR}"
            -G "${COLORS_INNER_GENERATOR}" ${COLORS_RUNTIME_CMAKE_ARGS}
        # Only the runner (and the tiny module inspector) are needed.  The
        # default `all` target would also build the launcher, the port tool and
        # DolRecomp.
        BUILD_COMMAND
            ${COLORS_INNER_ENV}
            "${CMAKE_COMMAND}" --build "${COLORS_RUNTIME_BUILD_DIR}"
            --parallel "${COLORS_RUNTIME_JOBS}"
            --target ColorsRecomp moderngekko-module-info
        INSTALL_COMMAND ""
        UPDATE_COMMAND ""
        BUILD_BYPRODUCTS "${COLORS_RUNNER}"
                         "${COLORS_RUNTIME_BUILD_DIR}/moderngekko-module-info${CMAKE_EXECUTABLE_SUFFIX}"
        USES_TERMINAL_CONFIGURE TRUE
        USES_TERMINAL_BUILD TRUE)

    # -----------------------------------------------------------------------
    # Per-game native module.
    #
    # ModernGekko ships the canonical module template.  It builds the DolRecomp
    # chunks plus GXRuntime's CPU implementation behind the StaticRecomp module
    # ABI and exports staticrecomp_get_module.  src/module/ is a thin wrapper
    # around it that injects the batched-dispatch override (src/module/
    # batch_dispatch.c); the template's export is renamed at compile time so
    # the override can provide the real entry point with the same descriptor.
    #
    # The template expects main.dol beside the generated output; stage a
    # symlinked view of recompiled/generated with the DOL added.
    # -----------------------------------------------------------------------
    file(MAKE_DIRECTORY "${COLORS_MODULE_STAGE_DIR}")

    function(colors_stage_generated source destination)
        file(REMOVE_RECURSE "${destination}")
        get_filename_component(_colors_destination_dir "${destination}" DIRECTORY)
        file(MAKE_DIRECTORY "${_colors_destination_dir}")
        file(CREATE_LINK "${source}" "${destination}" SYMBOLIC RESULT _colors_link)
        if(_colors_link)
            if(IS_DIRECTORY "${source}")
                file(MAKE_DIRECTORY "${destination}")
                file(COPY "${source}/" DESTINATION "${destination}")
            else()
                file(COPY "${source}" DESTINATION "${_colors_destination_dir}")
            endif()
        endif()
    endfunction()

    colors_stage_generated("${COLORS_GENERATED_DIR}/generated_smc.txt"
                           "${COLORS_MODULE_STAGE_DIR}/generated_smc.txt")
    colors_stage_generated("${COLORS_GAME_DOL}"
                           "${COLORS_MODULE_STAGE_DIR}/main.dol")
    colors_stage_generated("${COLORS_GENERATED_DIR}/generated.h"
                           "${COLORS_MODULE_STAGE_DIR}/generated.h")
    colors_stage_generated("${COLORS_GENERATED_DIR}/chunks"
                           "${COLORS_MODULE_STAGE_DIR}/chunks")
    if(EXISTS "${COLORS_GENERATED_DIR}/generated.c")
        colors_stage_generated("${COLORS_GENERATED_DIR}/generated.c"
                               "${COLORS_MODULE_STAGE_DIR}/generated.c")
    endif()

    # The generated chunks are very large straight-line functions.  Clang
    # compiles them several times faster than GCC and produces modestly faster
    # code for this pattern; fall back to the host compiler when unavailable.
    set(COLORS_MODULE_COMPILER "" CACHE STRING
        "C compiler used for the recompiled game module (default: clang if present)")
    if(NOT COLORS_MODULE_COMPILER)
        find_program(COLORS_MODULE_CLANG NAMES clang)
        if(COLORS_MODULE_CLANG)
            set(COLORS_MODULE_COMPILER "${COLORS_MODULE_CLANG}")
        else()
            set(COLORS_MODULE_COMPILER "${CMAKE_C_COMPILER}")
        endif()
    endif()
    if(EXISTS "${COLORS_MODULE_BUILD_DIR}/CMakeCache.txt")
        file(STRINGS "${COLORS_MODULE_BUILD_DIR}/CMakeCache.txt"
             _colors_mod_compiler_line REGEX "^CMAKE_C_COMPILER:(FILEPATH|STRING)=")
        if(_colors_mod_compiler_line)
            string(REGEX REPLACE "^CMAKE_C_COMPILER:[A-Z]+=" ""
                   _colors_mod_cached_compiler "${_colors_mod_compiler_line}")
            if(NOT "${_colors_mod_cached_compiler}" STREQUAL "${COLORS_MODULE_COMPILER}")
                message(STATUS "ColorsRecomp: module compiler changed; resetting module build dir")
                file(REMOVE_RECURSE "${COLORS_MODULE_BUILD_DIR}")
            endif()
        endif()
    endif()

    # Optimization flags for the module.  The template pins FP semantics
    # (-ffp-contract=off -fno-fast-math); -march=native only tunes
    # integer/vector code generation and is safe alongside them.
    set(COLORS_MODULE_EXTRA_C_FLAGS "")
    if(COLORS_NATIVE_ARCH AND NOT MSVC)
        set(COLORS_MODULE_EXTRA_C_FLAGS "-march=native")
    endif()

    set(COLORS_MODULE_CONFIGURE_ARGS
        -DCMAKE_BUILD_TYPE=Release
        -DGAME_ID=${COLORS_GAME_ID}
        -DGENERATED_DIR=${COLORS_MODULE_STAGE_DIR}
        -DGXRUNTIME_DIR=${COLORS_GXRUNTIME_DIR}
        -DCHASSIS_ABI_DIR=${COLORS_CHASSIS_ABI_DIR}
        -DRECOMPCORE_MODULE_OPT_LEVEL=${COLORS_MODULE_OPT_LEVEL}
        -DCOLORS_TEMPLATE_DIR=${COLORS_MODULE_TEMPLATE_DIR}
        -DCOLORS_BATCH_SOURCE=${CMAKE_SOURCE_DIR}/src/module/batch_dispatch.c
        -DCOLORS_HLE_SOURCE=${CMAKE_SOURCE_DIR}/src/module/cpk_hle.c
        -DCOLORS_AUDIO_HLE_SOURCE=${CMAKE_SOURCE_DIR}/src/module/audio_hle.c
        -DCOLORS_RENDER_HLE_SOURCE=${CMAKE_SOURCE_DIR}/src/module/render_hle.c
        -DCOLORS_SHADER_HLE_SOURCE=${CMAKE_SOURCE_DIR}/src/module/shader_hle.c
        -DCOLORS_RENDER2D_HLE_SOURCE=${CMAKE_SOURCE_DIR}/src/module/render2d_hle.c
        -DCOLORS_MOVIE_HLE_SOURCE=${CMAKE_SOURCE_DIR}/src/module/movie_hle.c
        -DCOLORS_PLAYER_HLE_SOURCE=${CMAKE_SOURCE_DIR}/src/module/player_hle.c
        -DCOLORS_PARTICLE_HLE_SOURCE=${CMAKE_SOURCE_DIR}/src/module/particle_hle.c
        -DCOLORS_ARC_HLE_SOURCE=${CMAKE_SOURCE_DIR}/src/module/arc_hle.c
        -DCOLORS_MODULE_TARGET=${COLORS_MODULE_NAME})
    if(COLORS_MODULE_COMPILER)
        list(APPEND COLORS_MODULE_CONFIGURE_ARGS
            -DCMAKE_C_COMPILER=${COLORS_MODULE_COMPILER})
    endif()
    if(COLORS_MODULE_EXTRA_C_FLAGS)
        list(APPEND COLORS_MODULE_CONFIGURE_ARGS
            "-DCMAKE_C_FLAGS=${COLORS_MODULE_EXTRA_C_FLAGS}")
    endif()

    ExternalProject_Add(colors_game_module
        SOURCE_DIR "${CMAKE_SOURCE_DIR}/src/module"
        BINARY_DIR "${COLORS_MODULE_BUILD_DIR}"
        CONFIGURE_COMMAND
            ${COLORS_INNER_ENV}
            "${CMAKE_COMMAND}" -S "${CMAKE_SOURCE_DIR}/src/module"
            -B "${COLORS_MODULE_BUILD_DIR}"
            -G "${COLORS_INNER_GENERATOR}" ${COLORS_MODULE_CONFIGURE_ARGS}
        BUILD_COMMAND
            ${COLORS_INNER_ENV}
            "${CMAKE_COMMAND}" --build "${COLORS_MODULE_BUILD_DIR}"
            --parallel "${COLORS_MODULE_JOBS}"
            --target "${COLORS_MODULE_NAME}"
        INSTALL_COMMAND ""
        UPDATE_COMMAND ""
        DEPENDS colors_moderngekko
        BUILD_BYPRODUCTS "${COLORS_MODULE_FILE}"
        USES_TERMINAL_CONFIGURE TRUE
        USES_TERMINAL_BUILD TRUE)

    # -----------------------------------------------------------------------
    # Convenience targets.
    # -----------------------------------------------------------------------
    add_custom_target(colors_recomp ALL
        DEPENDS colors_moderngekko colors_game_module)

    # The runner auto-discovers g<disc id>_recomp.<ext> next to its executable
    # and under <user-dir>/StaticRecompModules.  Copy it to both, plus
    # build/modules for scripts and manual experimentation.
    add_custom_command(TARGET colors_recomp POST_BUILD
        COMMAND "${CMAKE_COMMAND}" -E make_directory
                "${COLORS_RUNTIME_BUILD_DIR}" "${COLORS_MODULES_DIR}"
        COMMAND "${CMAKE_COMMAND}" -E copy_if_different
                "${COLORS_MODULE_FILE}"
                "${COLORS_RUNTIME_BUILD_DIR}/${COLORS_MODULE_NAME}${CMAKE_SHARED_LIBRARY_SUFFIX}"
        COMMAND "${CMAKE_COMMAND}" -E copy_if_different
                "${COLORS_MODULE_FILE}"
                "${COLORS_MODULES_DIR}/${COLORS_MODULE_NAME}${CMAKE_SHARED_LIBRARY_SUFFIX}"
        COMMENT "Staging ${COLORS_MODULE_NAME}${CMAKE_SHARED_LIBRARY_SUFFIX} beside the runner"
        VERBATIM)

    add_custom_target(run-colors
        DEPENDS colors_recomp
        COMMAND "${CMAKE_SOURCE_DIR}/tools/run_moderngekko.sh" "${CMAKE_BINARY_DIR}"
        USES_TERMINAL)

    message(STATUS "ColorsRecomp: ModernGekko runtime")
    message(STATUS "  source:    ${CMAKE_SOURCE_DIR}")
    message(STATUS "  game:      ${COLORS_GAME_ID}")
    message(STATUS "  chunks:    ${COLORS_CHUNK_COUNT}")
    message(STATUS "  jobs:      runtime=${COLORS_RUNTIME_JOBS}, module=${COLORS_MODULE_JOBS}")
    message(STATUS "  targets:   colors_recomp (default), run-colors")

    # The ordinary ModernGekko project below is configured only by the child
    # ExternalProject.
    return()
endif()

# ---------------------------------------------------------------------------
# ModernGekko runtime (fork), built as the colors_moderngekko child project.
# ---------------------------------------------------------------------------
if(APPLE)
    project(ModernGekko LANGUAGES C CXX OBJCXX)
else()
    project(ModernGekko LANGUAGES C CXX)
endif()

include(CTest)
include(CheckIncludeFileCXX)

if(WIN32)
    set(MODERNGEKKO_DYNAMIC_MODULES_DEFAULT ON)
else()
    check_include_file_cxx(dlfcn.h MODERNGEKKO_HAS_DLFCN)
    set(MODERNGEKKO_DYNAMIC_MODULES_DEFAULT ${MODERNGEKKO_HAS_DLFCN})
endif()
option(MODERNGEKKO_ENABLE_DYNAMIC_MODULES
       "Load game modules through the host dynamic-library API"
       ${MODERNGEKKO_DYNAMIC_MODULES_DEFAULT})

option(MODERNGEKKO_ENABLE_DOLPHIN_RUNTIME
       "Build the RecompCore/Dolphin production chassis" ON)
option(MODERNGEKKO_ENABLE_DOLPHIN_TESTS
       "Build the imported Dolphin unit-test targets" OFF)
option(MODERNGEKKO_ENABLE_DISC_TOOL
       "Build Dolphin's disc conversion and verification tool" OFF)
set(MODERNGEKKO_FRONTEND_NAME "ModernGekko" CACHE STRING
    "Branded frontend display name")
set(MODERNGEKKO_LAUNCHER_OUTPUT_NAME "ModernGekko" CACHE STRING
    "Launcher executable filename without a platform suffix")
set(MODERNGEKKO_RUNNER_OUTPUT_NAME "ColorsRecomp" CACHE STRING
    "Runner executable filename without a platform suffix")
set(MODERNGEKKO_USER_DIRECTORY_NAME "ColorsRecomp" CACHE STRING
    "Frontend user directory name")
set(MODERNGEKKO_REQUIRED_DISC_ID "" CACHE STRING
    "Required six-character disc ID for branded builds")
set(MODERNGEKKO_REQUIRED_DISK_ID_NTSCU "SNCE8P" CACHE STRING
    "Required NTSC-U disc ID (same executable as other Sonic Colors regions)")
set(MODERNGEKKO_REQUIRED_DISK_ID_PAL "SNCP8P" CACHE STRING
    "Required PAL disc ID (same executable as other Sonic Colors regions)")
set(MODERNGEKKO_REQUIRED_DISK_ID_NTSCJ "SNCJ8P" CACHE STRING
    "Required NTSC-J disc ID (same executable as other Sonic Colors regions)")
set(_moderngekko_required_disc_ids "")
foreach(_moderngekko_disc_id IN ITEMS
        "${MODERNGEKKO_REQUIRED_DISK_ID_NTSCU}"
        "${MODERNGEKKO_REQUIRED_DISK_ID_PAL}"
        "${MODERNGEKKO_REQUIRED_DISK_ID_NTSCJ}")
    if(NOT "${_moderngekko_disc_id}" STREQUAL "")
        list(APPEND _moderngekko_required_disc_ids "${_moderngekko_disc_id}")
    endif()
endforeach()
list(REMOVE_DUPLICATES _moderngekko_required_disc_ids)
string(REPLACE ";" "," _moderngekko_required_disc_ids_csv
       "${_moderngekko_required_disc_ids}")
unset(_moderngekko_disc_id)
set(MODERNGEKKO_REQUIRED_DOL_SHA256 "" CACHE STRING
    "Required extracted main DOL SHA-256")
set(MODERNGEKKO_REQUIRED_REL_SHA256 "" CACHE STRING
    "Required extracted main REL SHA-256")
set(MODERNGEKKO_REQUIRED_ASSETS_SHA256 "" CACHE STRING
    "Required extracted files tree SHA-256")
set(MODERNGEKKO_DEFAULT_WINDOW_TITLE "" CACHE STRING
    "Fixed game window title for branded builds")
option(MODERNGEKKO_PORTABLE_DEFAULT_GAME
       "Read and write default-game.txt beside branded executables" OFF)
option(MODERNGEKKO_GAMECUBE_CONTROLLERS
       "Generate GameCube controller profiles instead of Wii Remote profiles" OFF)
set(MODERNGEKKO_LOG_FILENAME "ModernGekko.log" CACHE STRING
    "Runner log filename")
set(MODERNGEKKO_DISC_PREPARER_OUTPUT_NAME "" CACHE STRING
    "Optional adjacent disc preparation executable")
set(MODERNGEKKO_DOL_PATCH_MANIFEST "" CACHE FILEPATH
    "Optional expected-word DOL patch manifest bundled with the frontend")
set(MODERNGEKKO_GAME_SETTINGS_OVERRIDE "" CACHE FILEPATH
    "Optional game INI copied over the bundled Dolphin settings")
set(MODERNGEKKO_ACCEPTED_SOURCE_DISC_ID "" CACHE STRING
    "Source disc ID accepted by the optional disc preparer")
option(MODERNGEKKO_USER_DIRECTORY_IN_DOCUMENTS
       "Place the branded user directory in Documents" OFF)
set(MODERNGEKKO_FRONTEND_SDK "" CACHE PATH
    "Optional non-root sysroot containing X11 and audio development packages")

if(MODERNGEKKO_FRONTEND_SDK)
    set(_moderngekko_sdk_usr "${MODERNGEKKO_FRONTEND_SDK}/usr")
    set(_moderngekko_sdk_lib "${_moderngekko_sdk_usr}/lib/${CMAKE_LIBRARY_ARCHITECTURE}")
    if(NOT IS_DIRECTORY "${_moderngekko_sdk_usr}/include" OR
       NOT IS_DIRECTORY "${_moderngekko_sdk_lib}")
        message(FATAL_ERROR
            "MODERNGEKKO_FRONTEND_SDK is not a usable sysroot: ${MODERNGEKKO_FRONTEND_SDK}")
    endif()

    list(PREPEND CMAKE_PREFIX_PATH "${_moderngekko_sdk_usr}")
    list(PREPEND CMAKE_INCLUDE_PATH "${_moderngekko_sdk_usr}/include")
    list(PREPEND CMAKE_LIBRARY_PATH "${_moderngekko_sdk_lib}")
    link_directories("${_moderngekko_sdk_lib}")

    set(_moderngekko_pkgconfig
        "${_moderngekko_sdk_lib}/pkgconfig:${_moderngekko_sdk_usr}/share/pkgconfig")
    if(DEFINED ENV{PKG_CONFIG_PATH} AND NOT "$ENV{PKG_CONFIG_PATH}" STREQUAL "")
        string(APPEND _moderngekko_pkgconfig ":$ENV{PKG_CONFIG_PATH}")
    endif()
    set(ENV{PKG_CONFIG_PATH} "${_moderngekko_pkgconfig}")
    set(ENV{PKG_CONFIG_SYSROOT_DIR} "${MODERNGEKKO_FRONTEND_SDK}")

    # FindALSA does not use pkg-config on all supported CMake releases.
    if(EXISTS "${_moderngekko_sdk_lib}/libasound.so")
        set(ALSA_INCLUDE_DIR "${_moderngekko_sdk_usr}/include" CACHE PATH "" FORCE)
        set(ALSA_LIBRARY "${_moderngekko_sdk_lib}/libasound.so" CACHE FILEPATH "" FORCE)
    endif()
endif()

if(MODERNGEKKO_ENABLE_DOLPHIN_RUNTIME)
    set(MODERNGEKKO_ENABLE_IMGUI_LAUNCHER ON CACHE BOOL "" FORCE)
    set(ENABLE_QT OFF CACHE BOOL "" FORCE)
    set(ENABLE_NOGUI OFF CACHE BOOL "" FORCE)
    set(ENABLE_CLI_TOOL ${MODERNGEKKO_ENABLE_DISC_TOOL} CACHE BOOL "" FORCE)
    set(ENABLE_TESTS ${MODERNGEKKO_ENABLE_DOLPHIN_TESTS} CACHE BOOL "" FORCE)
    set(ENABLE_AUTOUPDATE OFF CACHE BOOL "" FORCE)
    set(ENABLE_ANALYTICS OFF CACHE BOOL "" FORCE)
    set(USE_RETRO_ACHIEVEMENTS OFF CACHE BOOL "" FORCE)
    set(USE_DISCORD_PRESENCE OFF CACHE BOOL "" FORCE)
    set(USE_MGBA OFF CACHE BOOL "" FORCE)
    set(USE_UPNP OFF CACHE BOOL "" FORCE)
    set(ENCODE_FRAMEDUMPS OFF CACHE BOOL "" FORCE)
    set(ENABLE_LLVM OFF CACHE BOOL "" FORCE)
    # Cubeb is Dolphin's only audio backend on macOS
    if(APPLE OR WIN32)
        set(ENABLE_CUBEB ON CACHE BOOL "" FORCE)
    else()
        set(ENABLE_CUBEB OFF CACHE BOOL "" FORCE)
    endif()
    set(ENABLE_HWDB OFF CACHE BOOL "" FORCE)
    set(ENABLE_EVDEV OFF CACHE BOOL "" FORCE)
    set(ENABLE_WAYLAND ON CACHE BOOL "" FORCE)
    # The vendored fork's Linux OpenGL interface is EGL (X11 uses EGLX11);
    # without EGL support, GLContext::Create() returns null and the OpenGL
    # backend fails to initialize.  Windows uses WGL and macOS uses AGL.
    if(UNIX AND NOT APPLE)
        set(ENABLE_EGL ON CACHE BOOL "" FORCE)
    else()
        set(ENABLE_EGL OFF CACHE BOOL "" FORCE)
    endif()
    set(USE_SYSTEM_SDL3 OFF CACHE BOOL "" FORCE)
    # ENET detection in the fork switched to pkg-config; a build tree
    # configured before that change has ENET_TYPE=Bundled cached and would
    # otherwise abort.  Pin the vendored copy so both fresh and incremental
    # trees agree.
    set(USE_SYSTEM_ENET OFF CACHE STRING "" FORCE)
    # Dolphin's CMake probes X11/Wayland and creates PkgConfig:: imported
    # targets inside its own directory scope; imported targets are not visible
    # in the parent directory, so the runner would silently build without any
    # window platform (Runtime::Create then fails with "the requested Dolphin
    # host platform is unavailable").  Probe again here.  pkg-config is only
    # needed on the X11/Wayland platforms; Windows and macOS must not require it.
    if(UNIX AND NOT APPLE)
        find_package(PkgConfig REQUIRED)
        if(ENABLE_X11 AND NOT TARGET PkgConfig::X11)
            pkg_check_modules(X11 x11 IMPORTED_TARGET)
        endif()
        if(ENABLE_X11 AND NOT TARGET PkgConfig::XRANDR)
            pkg_check_modules(XRANDR xrandr IMPORTED_TARGET)
        endif()
    endif()
    # SDL bundles its own copy of the macOS hidapi backend
    if(APPLE)
        set(SDL_HIDAPI OFF CACHE BOOL "" FORCE)
    endif()
    set(LINUX_LOCAL_DEV ON CACHE BOOL "" FORCE)
    set(DISTRIBUTOR "ModernGekko" CACHE STRING "" FORCE)
    add_subdirectory(vendor/dolphin EXCLUDE_FROM_ALL)
    # StaticRecomp's chassis side needs the CPU runtime's exception helpers
    # and the memory-write journal hooks.  The GXRuntime CPU implementation is
    # a set of C translation units, so build them as one small static lib for
    # the chassis (the per-game module compiles its own copy).
    add_library(moderngekko_gxruntime_core STATIC
        vendor/dolphin/GXRuntime/src/core/cpu.c
        vendor/dolphin/GXRuntime/src/core/cpu_interpreter.c
        vendor/dolphin/GXRuntime/src/core/cpu_interpreter_table.c
        vendor/dolphin/GXRuntime/src/core/cpu_interpreter_float.c
        vendor/dolphin/GXRuntime/src/core/cpu_interpreter_integer.c)
    target_include_directories(moderngekko_gxruntime_core PUBLIC
        "${CMAKE_CURRENT_SOURCE_DIR}/vendor/dolphin/GXRuntime/include")
    target_link_libraries(core PRIVATE moderngekko_gxruntime_core)
    target_include_directories(core PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/vendor/dolphin/GXRuntime/include")
    target_compile_definitions(core PRIVATE
        MODERNGEKKO_REQUIRED_DISC_IDS="${_moderngekko_required_disc_ids_csv}")
    if(MODERNGEKKO_FRONTEND_SDK)
        # These two imported targets historically rely on X11 headers living
        # in the compiler's default /usr/include search path.
        target_include_directories(common SYSTEM PRIVATE "${_moderngekko_sdk_usr}/include")
        if(TARGET videovulkan)
            target_include_directories(videovulkan SYSTEM PRIVATE
                "${_moderngekko_sdk_usr}/include")
        endif()
    endif()
else()
    set(FMT_INSTALL OFF CACHE BOOL "" FORCE)
    set(FMT_TEST OFF CACHE BOOL "" FORCE)
    add_subdirectory(vendor/fmt/fmt EXCLUDE_FROM_ALL)
endif()

if(BUILD_TESTING)
    add_subdirectory(vendor/dolphin/DolRecomp)
else()
    add_subdirectory(vendor/dolphin/DolRecomp EXCLUDE_FROM_ALL)
endif()

add_library(moderngekko_abi INTERFACE)
add_library(ModernGekko::ABI ALIAS moderngekko_abi)

target_include_directories(moderngekko_abi
    INTERFACE
        "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>"
        "$<INSTALL_INTERFACE:include>"
)

add_library(moderngekko_legacy STATIC
    src/audio/audio_system.cpp
    src/hardware/mmio_bus.cpp
    src/hardware/disc_interface.cpp
    src/hardware/processor_interface.cpp
    src/gpu/gx_command_processor.cpp
    src/gpu/gx_state_backend.cpp
    src/gpu/gx_vertex_loader.cpp
    src/gpu/gx_texture_decoder.cpp
    src/gpu/gx_pipeline.cpp
    src/input/controller.cpp
    src/memory/address_space.cpp
    src/runtime/module.cpp
    src/runtime/module_loader.cpp
    src/runtime/mod_loader.cpp
    src/runtime/game.cpp
    src/runtime/legacy_runtime.cpp
    src/timing/event_scheduler.cpp
    vendor/dolphin_legacy/Core/Boot/BootMemory.cpp
    vendor/dolphin_legacy/Core/Boot/DolReader.cpp
    vendor/dolphin_legacy/Core/PowerPC/Interpreter/IntegerBranch.cpp
    vendor/dolphin_legacy/Core/PowerPC/ConditionRegister.cpp
)
add_library(ModernGekko::LegacyRuntime ALIAS moderngekko_legacy)

add_library(moderngekko STATIC
    src/runtime/module.cpp
    src/runtime/module_loader.cpp
    src/runtime/mod_loader.cpp
    src/runtime/game.cpp
)
add_library(ModernGekko::Runtime ALIAS moderngekko)

add_library(moderngekko_dolphin_video STATIC
    src/gpu/dolphin_video_host.cpp
    src/gpu/dolphin_shader_compiler.cpp
    vendor/dolphin_legacy/VideoCommon/BPMemory.cpp
    vendor/dolphin_legacy/VideoCommon/XFMemory.cpp
    vendor/dolphin_legacy/VideoCommon/ShaderGenCommon.cpp
    vendor/dolphin_legacy/VideoCommon/LightingShaderGen.cpp
    vendor/dolphin_legacy/VideoCommon/PixelShaderGen.cpp
    vendor/dolphin_legacy/VideoCommon/VertexShaderGen.cpp
    vendor/dolphin_legacy/VideoCommon/GeometryShaderGen.cpp
    vendor/dolphin_legacy/VideoCommon/DriverDetails.cpp
    vendor/dolphin_legacy/VideoCommon/UberShaderCommon.cpp
    vendor/dolphin_legacy/VideoCommon/UberShaderPixel.cpp
    vendor/dolphin_legacy/VideoCommon/UberShaderVertex.cpp
)
if(APPLE)
    target_sources(moderngekko_dolphin_video PRIVATE
        vendor/dolphin_legacy/Common/CommonFuncsObjC.mm)
    target_link_libraries(moderngekko_dolphin_video PUBLIC "-framework Foundation")
endif()
add_library(ModernGekko::DolphinVideo ALIAS moderngekko_dolphin_video)
set_target_properties(moderngekko_dolphin_video PROPERTIES
    CXX_STANDARD 23
    CXX_STANDARD_REQUIRED ON
    CXX_EXTENSIONS OFF
)
target_compile_features(moderngekko_dolphin_video PUBLIC cxx_std_23)
if(MSVC)
    target_compile_options(moderngekko_dolphin_video PUBLIC /Zc:preprocessor)
    target_compile_definitions(moderngekko_dolphin_video PUBLIC UNICODE _UNICODE)
    target_compile_definitions(moderngekko PUBLIC UNICODE _UNICODE)
endif()
target_include_directories(moderngekko_dolphin_video
    PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include"
           "${CMAKE_CURRENT_SOURCE_DIR}/vendor/dolphin_legacy"
           "${CMAKE_CURRENT_SOURCE_DIR}/vendor/picojson"
    PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src/dolphin_shims"
)
target_link_libraries(moderngekko_dolphin_video PUBLIC fmt::fmt)

target_link_libraries(moderngekko_legacy PUBLIC ModernGekko::ABI fmt::fmt)
target_compile_features(moderngekko_legacy PUBLIC cxx_std_23)
target_include_directories(moderngekko_legacy PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/vendor/dolphin_legacy")
target_compile_definitions(moderngekko_legacy PRIVATE
    MODERNGEKKO_REQUIRED_DISC_IDS="${_moderngekko_required_disc_ids_csv}")

target_link_libraries(moderngekko PUBLIC ModernGekko::ABI PRIVATE fmt::fmt)
target_compile_definitions(moderngekko PRIVATE
    MODERNGEKKO_REQUIRED_DISC_IDS="${_moderngekko_required_disc_ids_csv}")
if(MODERNGEKKO_ENABLE_DOLPHIN_RUNTIME)
    target_sources(moderngekko PRIVATE
        src/runtime/dolphin_runtime.cpp
        tools/automation_protocol.cpp
        tools/frontend_config.cpp
        vendor/dolphin/Source/Core/DolphinNoGUI/Platform.cpp
        vendor/dolphin/Source/Core/DolphinNoGUI/PlatformHeadless.cpp
    )
    if(MODERNGEKKO_GAMECUBE_CONTROLLERS)
        target_compile_definitions(moderngekko PRIVATE
            MODERNGEKKO_GAMECUBE_CONTROLLERS=1)
    endif()
    if(NOT ANDROID)
        target_sources(moderngekko PRIVATE
            vendor/dolphin/Source/Core/InputCommon/ControllerInterface/Touch/InputOverrider.cpp)
    endif()
    target_include_directories(moderngekko PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/tools")
    if(WIN32)
        target_sources(moderngekko PRIVATE
            vendor/dolphin/Source/Core/DolphinNoGUI/PlatformWin32.cpp)
        target_link_libraries(moderngekko PRIVATE dwmapi)
    endif()
    if(APPLE)
        # Dolphin's windowed backend for macOS
        target_sources(moderngekko PRIVATE
            vendor/dolphin/Source/Core/DolphinNoGUI/PlatformMacos.mm)
        set_source_files_properties(
            vendor/dolphin/Source/Core/DolphinNoGUI/PlatformMacos.mm
            PROPERTIES COMPILE_OPTIONS "-fobjc-arc")
        target_link_libraries(moderngekko PRIVATE
            "${APPKIT_LIBRARY}" "${COREFOUNDATION_LIBRARY}" "${IOK_LIBRARY}")
        target_compile_definitions(moderngekko PRIVATE MODERNGEKKO_HAVE_COCOA=1)
    endif()
    target_include_directories(moderngekko PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/vendor/dolphin/GXRuntime/include")
    if(CMAKE_SIZEOF_VOID_P EQUAL 8)
        target_compile_definitions(moderngekko PRIVATE _ARCH_64=1)
    else()
        target_compile_definitions(moderngekko PRIVATE _ARCH_32=1)
    endif()
    if(CMAKE_SYSTEM_PROCESSOR MATCHES "x64|x86_64|amd64|AMD64")
        target_compile_definitions(moderngekko PRIVATE _M_X86_64=1)
    elseif(CMAKE_SYSTEM_PROCESSOR MATCHES "aarch64|arm64|ARM64")
        target_compile_definitions(moderngekko PRIVATE _M_ARM_64=1)
    else()
        target_compile_definitions(moderngekko PRIVATE _M_GENERIC=1)
    endif()
    target_link_libraries(moderngekko PRIVATE core uicommon)
    if(TARGET PkgConfig::X11)
        target_sources(moderngekko PRIVATE
            vendor/dolphin/Source/Core/DolphinNoGUI/PlatformX11.cpp)
        target_link_libraries(moderngekko PRIVATE PkgConfig::X11)
        if(TARGET PkgConfig::XRANDR)
            target_link_libraries(moderngekko PRIVATE PkgConfig::XRANDR)
            target_compile_definitions(moderngekko PRIVATE HAVE_XRANDR=1)
        endif()
        target_compile_definitions(moderngekko PRIVATE HAVE_X11=1)
    endif()
endif()
if(MODERNGEKKO_ENABLE_DYNAMIC_MODULES)
    target_sources(moderngekko_legacy PRIVATE vendor/dolphin_legacy/Common/DynamicLibrary.cpp)
    target_link_libraries(moderngekko_legacy PRIVATE ${CMAKE_DL_LIBS})
    target_compile_definitions(moderngekko_legacy PRIVATE MODERNGEKKO_ENABLE_DYNAMIC_MODULES=1)
    if(NOT MODERNGEKKO_ENABLE_DOLPHIN_RUNTIME)
        target_sources(moderngekko PRIVATE vendor/dolphin_legacy/Common/DynamicLibrary.cpp)
        target_link_libraries(moderngekko PRIVATE ${CMAKE_DL_LIBS})
    endif()
    target_compile_definitions(moderngekko PRIVATE MODERNGEKKO_ENABLE_DYNAMIC_MODULES=1)
endif()
target_compile_features(moderngekko PUBLIC cxx_std_23)
if(MODERNGEKKO_ENABLE_DOLPHIN_RUNTIME)
    target_include_directories(moderngekko PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/vendor/dolphin/Source/Core")
else()
    target_include_directories(moderngekko PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/vendor/dolphin_legacy")
endif()

add_executable(moderngekko-module-info
    tools/module_info.cpp
)
target_link_libraries(moderngekko-module-info
    PRIVATE ModernGekko::Runtime
)

if(MODERNGEKKO_ENABLE_DOLPHIN_RUNTIME)
    if(TARGET SDL3-static)
        set(_moderngekko_sdl_target SDL3-static)
    elseif(TARGET SDL3::SDL3-shared)
        set(_moderngekko_sdl_target SDL3::SDL3-shared)
    elseif(TARGET SDL3::SDL3)
        set(_moderngekko_sdl_target SDL3::SDL3)
    else()
        message(FATAL_ERROR "No usable SDL3 target is available for the frontend")
    endif()
    add_executable(ColorsRecomp
        tools/moderngekko_run.cpp
        tools/netplay_compatibility.cpp
        tools/netplay_session.cpp
        tools/dol_patch.cpp
        src/runtime/colors_audio_bridge.cpp
        vendor/dolphin/Externals/imgui/imgui/backends/imgui_impl_sdl3.cpp
        vendor/dolphin/Externals/imgui/imgui/backends/imgui_impl_sdlrenderer3.cpp)
    # The loaded game module resolves the audio HLE host bridge by symbol name
    # through the process symbol table.
    set_target_properties(ColorsRecomp PROPERTIES ENABLE_EXPORTS ON)
    target_include_directories(ColorsRecomp PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/tools"
        "${CMAKE_CURRENT_SOURCE_DIR}/src"
        "${CMAKE_CURRENT_SOURCE_DIR}/vendor/dolphin/Source/Core"
        "${CMAKE_CURRENT_SOURCE_DIR}/vendor/dolphin/GXRuntime/include"
        "${CMAKE_CURRENT_SOURCE_DIR}/vendor/dolphin/Externals/imgui/imgui/backends")
    if(CMAKE_SIZEOF_VOID_P EQUAL 8)
        target_compile_definitions(ColorsRecomp PRIVATE _ARCH_64=1)
    else()
        target_compile_definitions(ColorsRecomp PRIVATE _ARCH_32=1)
    endif()
    if(CMAKE_SYSTEM_PROCESSOR MATCHES "x64|x86_64|amd64|AMD64")
        target_compile_definitions(ColorsRecomp PRIVATE _M_X86_64=1)
    elseif(CMAKE_SYSTEM_PROCESSOR MATCHES "aarch64|arm64|ARM64")
        target_compile_definitions(ColorsRecomp PRIVATE _M_ARM_64=1)
    else()
        target_compile_definitions(ColorsRecomp PRIVATE _M_GENERIC=1)
    endif()
    if(MODERNGEKKO_FRONTEND_SDK AND UNIX AND NOT APPLE AND
       MODERNGEKKO_PORTABLE_DEFAULT_GAME)
        set_property(TARGET ColorsRecomp PROPERTY
            BUILD_WITH_INSTALL_RPATH TRUE)
    elseif(MODERNGEKKO_FRONTEND_SDK)
        set_property(TARGET ColorsRecomp PROPERTY BUILD_RPATH
            "${_moderngekko_sdk_lib}")
    endif()
    target_link_libraries(ColorsRecomp PRIVATE
        ModernGekko::Runtime discio core uicommon imgui ${_moderngekko_sdl_target})
    set_target_properties(ColorsRecomp PROPERTIES
        OUTPUT_NAME "${MODERNGEKKO_RUNNER_OUTPUT_NAME}")
    target_compile_definitions(ColorsRecomp PRIVATE
        MODERNGEKKO_RUNNER_NAME="${MODERNGEKKO_RUNNER_OUTPUT_NAME}"
        MODERNGEKKO_USER_DIRECTORY_NAME="${MODERNGEKKO_USER_DIRECTORY_NAME}"
        MODERNGEKKO_REQUIRED_DISC_IDS="${_moderngekko_required_disc_ids_csv}")
    if(MODERNGEKKO_DEFAULT_WINDOW_TITLE)
        target_compile_definitions(ColorsRecomp PRIVATE
            MODERNGEKKO_DEFAULT_WINDOW_TITLE="${MODERNGEKKO_DEFAULT_WINDOW_TITLE}")
    endif()
    if(MODERNGEKKO_REQUIRED_DISC_ID)
        target_compile_definitions(ColorsRecomp PRIVATE
            MODERNGEKKO_REQUIRED_DISC_ID="${MODERNGEKKO_REQUIRED_DISC_ID}")
    endif()
    if(MODERNGEKKO_REQUIRED_DOL_SHA256)
        target_compile_definitions(ColorsRecomp PRIVATE
            MODERNGEKKO_REQUIRED_DOL_SHA256="${MODERNGEKKO_REQUIRED_DOL_SHA256}")
    endif()
    if(MODERNGEKKO_REQUIRED_REL_SHA256)
        target_compile_definitions(ColorsRecomp PRIVATE
            MODERNGEKKO_REQUIRED_REL_SHA256="${MODERNGEKKO_REQUIRED_REL_SHA256}")
    endif()
    if(MODERNGEKKO_REQUIRED_ASSETS_SHA256)
        target_compile_definitions(ColorsRecomp PRIVATE
            MODERNGEKKO_REQUIRED_ASSETS_SHA256="${MODERNGEKKO_REQUIRED_ASSETS_SHA256}")
    endif()
    if(MODERNGEKKO_PORTABLE_DEFAULT_GAME)
        target_compile_definitions(ColorsRecomp PRIVATE
            MODERNGEKKO_PORTABLE_DEFAULT_GAME=1)
    endif()
    if(MODERNGEKKO_GAMECUBE_CONTROLLERS)
        target_compile_definitions(ColorsRecomp PRIVATE
            MODERNGEKKO_GAMECUBE_CONTROLLERS=1)
    endif()
    if(MODERNGEKKO_USER_DIRECTORY_IN_DOCUMENTS)
        target_compile_definitions(ColorsRecomp PRIVATE
            MODERNGEKKO_USER_DIRECTORY_IN_DOCUMENTS=1)
    endif()
    if(MODERNGEKKO_DOL_PATCH_MANIFEST)
        get_filename_component(_moderngekko_dol_patch_name
            "${MODERNGEKKO_DOL_PATCH_MANIFEST}" NAME)
        target_compile_definitions(ColorsRecomp PRIVATE
            MODERNGEKKO_DOL_PATCH_MANIFEST="patches/${_moderngekko_dol_patch_name}")
    endif()
    if(MODERNGEKKO_DISC_PREPARER_OUTPUT_NAME)
        target_compile_definitions(ColorsRecomp PRIVATE
            MODERNGEKKO_DISC_PREPARER_FILENAME="${MODERNGEKKO_DISC_PREPARER_OUTPUT_NAME}")
    endif()
    if(MODERNGEKKO_ACCEPTED_SOURCE_DISC_ID)
        target_compile_definitions(ColorsRecomp PRIVATE
            MODERNGEKKO_ACCEPTED_SOURCE_DISC_ID="${MODERNGEKKO_ACCEPTED_SOURCE_DISC_ID}")
    endif()
    add_custom_command(TARGET ColorsRecomp POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_directory
                "${CMAKE_CURRENT_SOURCE_DIR}/vendor/dolphin/Data/Sys"
                "$<TARGET_FILE_DIR:ColorsRecomp>/Sys")
    if(MODERNGEKKO_DOL_PATCH_MANIFEST)
        add_custom_command(TARGET ColorsRecomp POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E make_directory
                    "$<TARGET_FILE_DIR:ColorsRecomp>/patches"
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                    "${MODERNGEKKO_DOL_PATCH_MANIFEST}"
                    "$<TARGET_FILE_DIR:ColorsRecomp>/patches/${_moderngekko_dol_patch_name}")
    endif()
    if(MODERNGEKKO_GAME_SETTINGS_OVERRIDE)
        get_filename_component(_moderngekko_settings_name
            "${MODERNGEKKO_GAME_SETTINGS_OVERRIDE}" NAME)
        add_custom_command(TARGET ColorsRecomp POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                    "${MODERNGEKKO_GAME_SETTINGS_OVERRIDE}"
                    "$<TARGET_FILE_DIR:ColorsRecomp>/Sys/GameSettings/${_moderngekko_settings_name}")
    endif()

    add_executable(moderngekko-launcher
        tools/moderngekko_launcher.cpp
        tools/dol_patch.cpp
        vendor/dolphin/Externals/imgui/imgui/backends/imgui_impl_sdl3.cpp
        vendor/dolphin/Externals/imgui/imgui/backends/imgui_impl_sdlrenderer3.cpp)
    target_include_directories(moderngekko-launcher PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/tools"
        "${CMAKE_CURRENT_SOURCE_DIR}/vendor/dolphin/Source/Core"
        "${CMAKE_CURRENT_SOURCE_DIR}/vendor/dolphin/Externals/imgui/imgui/backends")
    # The launcher only calls the game-inspection surface directly, but the
    # Dolphin static libraries still require the Host_* callbacks implemented
    # in the runtime object. Keep that object from being discarded by the
    # static linker.
    if(CMAKE_VERSION VERSION_GREATER_EQUAL 3.24)
        target_link_libraries(moderngekko-launcher PRIVATE
            "$<LINK_LIBRARY:WHOLE_ARCHIVE,moderngekko>"
            discio core uicommon imgui ${_moderngekko_sdl_target})
    elseif((UNIX AND NOT APPLE) OR MINGW)
        target_link_libraries(moderngekko-launcher PRIVATE
            "-Wl,--whole-archive" moderngekko "-Wl,--no-whole-archive"
            discio core uicommon imgui ${_moderngekko_sdl_target})
    else()
        target_link_libraries(moderngekko-launcher PRIVATE
            ModernGekko::Runtime discio imgui ${_moderngekko_sdl_target})
    endif()
    set_target_properties(moderngekko-launcher PROPERTIES
        OUTPUT_NAME "${MODERNGEKKO_LAUNCHER_OUTPUT_NAME}")
    target_compile_definitions(moderngekko-launcher PRIVATE
        MODERNGEKKO_FRONTEND_NAME="${MODERNGEKKO_FRONTEND_NAME}"
        MODERNGEKKO_RUNNER_FILENAME="${MODERNGEKKO_RUNNER_OUTPUT_NAME}"
        MODERNGEKKO_USER_DIRECTORY_NAME="${MODERNGEKKO_USER_DIRECTORY_NAME}"
        MODERNGEKKO_LOG_FILENAME="${MODERNGEKKO_LOG_FILENAME}"
        MODERNGEKKO_REQUIRED_DISC_IDS="${_moderngekko_required_disc_ids_csv}")
    if(MODERNGEKKO_REQUIRED_DISC_ID)
        target_compile_definitions(moderngekko-launcher PRIVATE
            MODERNGEKKO_REQUIRED_DISC_ID="${MODERNGEKKO_REQUIRED_DISC_ID}")
    endif()
    if(MODERNGEKKO_REQUIRED_DOL_SHA256)
        target_compile_definitions(moderngekko-launcher PRIVATE
            MODERNGEKKO_REQUIRED_DOL_SHA256="${MODERNGEKKO_REQUIRED_DOL_SHA256}")
    endif()
    if(MODERNGEKKO_REQUIRED_REL_SHA256)
        target_compile_definitions(moderngekko-launcher PRIVATE
            MODERNGEKKO_REQUIRED_REL_SHA256="${MODERNGEKKO_REQUIRED_REL_SHA256}")
    endif()
    if(MODERNGEKKO_REQUIRED_ASSETS_SHA256)
        target_compile_definitions(moderngekko-launcher PRIVATE
            MODERNGEKKO_REQUIRED_ASSETS_SHA256="${MODERNGEKKO_REQUIRED_ASSETS_SHA256}")
    endif()
    if(MODERNGEKKO_PORTABLE_DEFAULT_GAME)
        target_compile_definitions(moderngekko-launcher PRIVATE
            MODERNGEKKO_PORTABLE_DEFAULT_GAME=1)
    endif()
    if(MODERNGEKKO_GAMECUBE_CONTROLLERS)
        target_compile_definitions(moderngekko-launcher PRIVATE
            MODERNGEKKO_GAMECUBE_CONTROLLERS=1)
    endif()
    if(MODERNGEKKO_USER_DIRECTORY_IN_DOCUMENTS)
        target_compile_definitions(moderngekko-launcher PRIVATE
            MODERNGEKKO_USER_DIRECTORY_IN_DOCUMENTS=1)
    endif()
    if(MODERNGEKKO_DOL_PATCH_MANIFEST)
        target_compile_definitions(moderngekko-launcher PRIVATE
            MODERNGEKKO_DOL_PATCH_MANIFEST="patches/${_moderngekko_dol_patch_name}")
    endif()
    if(MODERNGEKKO_DISC_PREPARER_OUTPUT_NAME)
        target_compile_definitions(moderngekko-launcher PRIVATE
            MODERNGEKKO_DISC_PREPARER_FILENAME="${MODERNGEKKO_DISC_PREPARER_OUTPUT_NAME}")
    endif()
    if(MODERNGEKKO_ACCEPTED_SOURCE_DISC_ID)
        target_compile_definitions(moderngekko-launcher PRIVATE
            MODERNGEKKO_ACCEPTED_SOURCE_DISC_ID="${MODERNGEKKO_ACCEPTED_SOURCE_DISC_ID}")
    endif()
    if(MODERNGEKKO_FRONTEND_SDK AND UNIX AND NOT APPLE AND
       MODERNGEKKO_PORTABLE_DEFAULT_GAME)
        set_property(TARGET moderngekko-launcher PROPERTY
            BUILD_WITH_INSTALL_RPATH TRUE)
    elseif(MODERNGEKKO_FRONTEND_SDK)
        set_property(TARGET moderngekko-launcher PROPERTY BUILD_RPATH
            "${_moderngekko_sdk_lib}")
    endif()
    if(UNIX AND NOT APPLE)
        set_target_properties(ColorsRecomp moderngekko-launcher PROPERTIES
            INSTALL_RPATH "$ORIGIN/lib")
    endif()
    add_dependencies(moderngekko-launcher ColorsRecomp)

    add_executable(moderngekko-port
        tools/moderngekko_port.cpp
        tools/pgo_support.cpp)
    target_link_libraries(moderngekko-port PRIVATE ModernGekko::Runtime)
    target_include_directories(moderngekko-port PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/tools")
    target_compile_definitions(moderngekko-port PRIVATE
        MODERNGEKKO_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
    if(DOLRECOMP_ENABLE_LLVM)
        target_compile_definitions(moderngekko-port PRIVATE
            MODERNGEKKO_DOLRECOMP_LLVM=1)
    endif()
    add_dependencies(moderngekko-port dolrecomp ColorsRecomp)
    # A custom target rather than POST_BUILD on moderngekko-port. POST_BUILD only
    # fires when its own target relinks, so bumping DolRecomp rebuilt the
    # recompiler while leaving the stale copy in place -- and moderngekko-port
    # runs the copy beside itself, so it silently kept recompiling with the old
    # binary and reported success. It cannot hang off dolrecomp either:
    # add_custom_command(TARGET) requires the target be defined in the same
    # directory, and dolrecomp comes from add_subdirectory. A custom target is
    # always considered out of date, and copy_if_different makes that cheap.
    add_custom_target(moderngekko-port-recompiler ALL
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
                "$<TARGET_FILE:dolrecomp>"
                "$<TARGET_FILE_DIR:moderngekko-port>"
        DEPENDS dolrecomp
        COMMENT "Refreshing dolrecomp beside moderngekko-port")
    add_dependencies(moderngekko-port moderngekko-port-recompiler)
endif()

if(WIN32)
    set_target_properties(moderngekko PROPERTIES
        OUTPUT_NAME moderngekko_runtime)
    target_compile_definitions(moderngekko_legacy PRIVATE
        WIN32_LEAN_AND_MEAN NOMINMAX)
    target_compile_definitions(moderngekko_dolphin_video PRIVATE
        WIN32_LEAN_AND_MEAN NOMINMAX)
    foreach(_moderngekko_windows_target
            moderngekko
            moderngekko-module-info
            ColorsRecomp
            moderngekko-launcher
            moderngekko-port)
        if(TARGET ${_moderngekko_windows_target})
            target_compile_definitions(${_moderngekko_windows_target} PRIVATE
                WIN32_LEAN_AND_MEAN NOMINMAX)
            if(MSVC)
                target_compile_options(${_moderngekko_windows_target} PRIVATE
                    /Zc:preprocessor)
            endif()
        endif()
    endforeach()
endif()

if(BUILD_TESTING)
    add_executable(moderngekko_dol_patch_test
        tests/dol_patch_test.cpp
        tools/dol_patch.cpp)
    target_include_directories(moderngekko_dol_patch_test PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/tools")
    target_compile_features(moderngekko_dol_patch_test PRIVATE cxx_std_23)
    add_test(NAME moderngekko.dol_patch COMMAND moderngekko_dol_patch_test)

    add_executable(moderngekko_frontend_config_test
        tests/frontend_config_test.cpp
        tools/frontend_config.cpp)
    target_include_directories(moderngekko_frontend_config_test PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/tools")
    target_compile_features(moderngekko_frontend_config_test PRIVATE cxx_std_23)
    add_test(NAME moderngekko.frontend_config COMMAND moderngekko_frontend_config_test)

    # Header-only, so the test needs no companion translation unit. The shared
    # layout header lives in the runtime's Core/ directory; skip the test while
    # a vendored checkout does not provide it instead of failing every build of
    # the standalone suite.
    if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/vendor/dolphin/Source/Core/Core/SavestateLayout.h")
        add_executable(moderngekko_launcher_savestates_test
            tests/launcher_savestates_test.cpp)
        target_include_directories(moderngekko_launcher_savestates_test PRIVATE
            "${CMAKE_CURRENT_SOURCE_DIR}/tools"
            # For Core/SavestateLayout.h, which owns the listing rules. It depends
            # on nothing but the standard library, so this pulls in no Dolphin
            # linkage.
            "${CMAKE_CURRENT_SOURCE_DIR}/vendor/dolphin/Source/Core")
        target_compile_features(moderngekko_launcher_savestates_test PRIVATE cxx_std_23)
        add_test(NAME moderngekko.launcher_savestates
                 COMMAND moderngekko_launcher_savestates_test)
    endif()

    add_executable(moderngekko_pgo_support_test
        tests/pgo_support_test.cpp
        tools/pgo_support.cpp)
    target_include_directories(moderngekko_pgo_support_test PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/tools"
        "${CMAKE_CURRENT_SOURCE_DIR}/include")
    target_compile_features(moderngekko_pgo_support_test PRIVATE cxx_std_23)
    add_test(NAME moderngekko.pgo_support COMMAND moderngekko_pgo_support_test)

    add_executable(moderngekko_port_command_line_test
        tests/port_command_line_test.cpp
        tools/pgo_support.cpp)
    target_include_directories(moderngekko_port_command_line_test PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/tools")
    target_compile_features(moderngekko_port_command_line_test PRIVATE cxx_std_23)
    add_test(NAME moderngekko.port_command_line
             COMMAND moderngekko_port_command_line_test)

    add_executable(moderngekko_frontend_config_gamecube_test
        tests/frontend_config_test.cpp
        tools/frontend_config.cpp)
    target_include_directories(moderngekko_frontend_config_gamecube_test PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/tools")
    target_compile_features(moderngekko_frontend_config_gamecube_test PRIVATE cxx_std_23)
    target_compile_definitions(moderngekko_frontend_config_gamecube_test PRIVATE
        MODERNGEKKO_GAMECUBE_CONTROLLERS=1)
    add_test(NAME moderngekko.frontend_config_gamecube
             COMMAND moderngekko_frontend_config_gamecube_test)

    if(MODERNGEKKO_ENABLE_DOLPHIN_RUNTIME)
        add_executable(moderngekko_automation_protocol_test
            tests/automation_protocol_test.cpp
            tools/automation_protocol.cpp)
        target_include_directories(moderngekko_automation_protocol_test PRIVATE
            "${CMAKE_CURRENT_SOURCE_DIR}/tools"
            "${CMAKE_CURRENT_SOURCE_DIR}/vendor/dolphin/Source/Core")
        target_compile_features(moderngekko_automation_protocol_test PRIVATE cxx_std_23)
        add_test(NAME moderngekko.automation_protocol
                 COMMAND moderngekko_automation_protocol_test)

        add_executable(moderngekko_netplay_protocol_test
            tests/netplay_protocol_test.cpp
            tools/netplay_compatibility.cpp)
        target_include_directories(moderngekko_netplay_protocol_test PRIVATE
            "${CMAKE_CURRENT_SOURCE_DIR}/tools"
            "${CMAKE_CURRENT_SOURCE_DIR}/vendor/dolphin/Source/Core"
            "${CMAKE_CURRENT_SOURCE_DIR}/vendor/dolphin/GXRuntime/include")
        target_compile_definitions(moderngekko_netplay_protocol_test PRIVATE
            MODERNGEKKO_NETPLAY_TEST_MOD_PATH="$<TARGET_FILE:moderngekko_test_mod>")
        if(CMAKE_SIZEOF_VOID_P EQUAL 8)
            target_compile_definitions(moderngekko_netplay_protocol_test PRIVATE _ARCH_64=1)
        else()
            target_compile_definitions(moderngekko_netplay_protocol_test PRIVATE _ARCH_32=1)
        endif()
        if(CMAKE_SYSTEM_PROCESSOR MATCHES "x64|x86_64|amd64|AMD64")
            target_compile_definitions(moderngekko_netplay_protocol_test PRIVATE _M_X86_64=1)
        elseif(CMAKE_SYSTEM_PROCESSOR MATCHES "aarch64|arm64|ARM64")
            target_compile_definitions(moderngekko_netplay_protocol_test PRIVATE _M_ARM_64=1)
        else()
            target_compile_definitions(moderngekko_netplay_protocol_test PRIVATE _M_GENERIC=1)
        endif()
        if(MINGW)
            target_link_libraries(moderngekko_netplay_protocol_test PRIVATE
                "-Wl,--whole-archive" moderngekko "-Wl,--no-whole-archive" core uicommon)
        elseif(CMAKE_VERSION VERSION_GREATER_EQUAL 3.24)
            target_link_libraries(moderngekko_netplay_protocol_test PRIVATE
                "$<LINK_LIBRARY:WHOLE_ARCHIVE,moderngekko>" core uicommon)
        elseif(UNIX AND NOT APPLE)
            target_link_libraries(moderngekko_netplay_protocol_test PRIVATE
                "-Wl,--whole-archive" moderngekko "-Wl,--no-whole-archive" core uicommon)
        else()
            target_link_libraries(moderngekko_netplay_protocol_test PRIVATE
                ModernGekko::Runtime core uicommon)
        endif()
        if(WIN32)
            # The same treatment the non-test Windows targets get from the loop
            # above, which runs before the test targets exist and so misses
            # them. WIN32_LEAN_AND_MEAN keeps windows.h from pulling in
            # winsock.h, which would clash with the winsock2.h this reaches
            # through Dolphin's networking headers ('sockaddr' redefinition).
            target_compile_definitions(moderngekko_netplay_protocol_test PRIVATE
                WIN32_LEAN_AND_MEAN NOMINMAX)
            if(MSVC)
                # Dolphin's headers use __VA_OPT__, which the traditional
                # preprocessor cannot parse.
                target_compile_options(moderngekko_netplay_protocol_test PRIVATE
                    /Zc:preprocessor)
            endif()
        endif()
        add_test(NAME moderngekko.netplay_protocol COMMAND moderngekko_netplay_protocol_test)
    endif()

    add_executable(moderngekko_game_inspect_test tests/game_inspect_test.cpp)
    target_link_libraries(moderngekko_game_inspect_test PRIVATE ModernGekko::LegacyRuntime)
    add_test(NAME moderngekko.game_inspect COMMAND moderngekko_game_inspect_test)

    add_executable(moderngekko_module_abi_test
        tests/module_abi_test.c
    )
    target_link_libraries(moderngekko_module_abi_test
        PRIVATE ModernGekko::LegacyRuntime
    )
    add_test(NAME moderngekko.module_abi
             COMMAND moderngekko_module_abi_test)

    # Checks the vendored GXRuntime CPUState against the ABI version ModernGekko
    # publishes. The two headers share the DOLRECOMP_CPU_H guard, so drift between
    # them is invisible to every other target; this one compiles the GXRuntime
    # header on its own so a mismatch fails the build instead of surfacing as a
    # "CPU ABI mismatch" module rejection at run time.
    if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/vendor/dolphin/GXRuntime/include/core/cpu.h")
        add_executable(moderngekko_cpu_abi_conformance_test
            tests/cpu_abi_conformance_test.c
        )
        target_include_directories(moderngekko_cpu_abi_conformance_test PRIVATE
            "${CMAKE_CURRENT_SOURCE_DIR}/include"
            "${CMAKE_CURRENT_SOURCE_DIR}/vendor/dolphin/GXRuntime/include")
        # _Static_assert needs C11. MSVC defaults to an older mode and rejects it
        # outright, so ask for the standard rather than relying on the default.
        set_target_properties(moderngekko_cpu_abi_conformance_test PROPERTIES
            C_STANDARD 11
            C_STANDARD_REQUIRED ON)
        add_test(NAME moderngekko.cpu_abi_conformance
                 COMMAND moderngekko_cpu_abi_conformance_test)
    else()
        message(STATUS
            "vendor/dolphin is not checked out; skipping the CPU ABI conformance test")
    endif()

    add_library(moderngekko_test_module SHARED
        tests/fixtures/test_module.c
    )
    target_link_libraries(moderngekko_test_module
        PRIVATE ModernGekko::ABI
    )
    set_target_properties(moderngekko_test_module PROPERTIES
        PREFIX ""
        OUTPUT_NAME "moderngekko_test_module"
    )
    add_library(moderngekko_missing_export_module SHARED
        tests/fixtures/missing_export.c)
    set_target_properties(moderngekko_missing_export_module PROPERTIES
        PREFIX "" OUTPUT_NAME "moderngekko_missing_export_module")

    add_executable(moderngekko_module_loader_test
        tests/module_loader_test.cpp
    )
    target_link_libraries(moderngekko_module_loader_test
        PRIVATE ModernGekko::LegacyRuntime
    )
    target_compile_definitions(moderngekko_module_loader_test
        PRIVATE
            MODERNGEKKO_TEST_MODULE_PATH="$<TARGET_FILE:moderngekko_test_module>"
            MODERNGEKKO_MISSING_EXPORT_MODULE_PATH="$<TARGET_FILE:moderngekko_missing_export_module>"
    )
    add_dependencies(moderngekko_module_loader_test moderngekko_test_module
                     moderngekko_missing_export_module)
    add_test(NAME moderngekko.module_loader
             COMMAND moderngekko_module_loader_test)

    add_library(moderngekko_test_mod SHARED
        tests/fixtures/test_mod.c
    )
    target_link_libraries(moderngekko_test_mod
        PRIVATE ModernGekko::ABI
    )
    set_target_properties(moderngekko_test_mod PROPERTIES
        PREFIX ""
        OUTPUT_NAME "fixture.mgm"
    )
    add_executable(moderngekko_mod_loader_test
        tests/mod_loader_test.cpp
    )
    target_link_libraries(moderngekko_mod_loader_test
        PRIVATE ModernGekko::LegacyRuntime
    )
    target_compile_definitions(moderngekko_mod_loader_test
        PRIVATE
            MODERNGEKKO_TEST_MOD_DIR="$<TARGET_FILE_DIR:moderngekko_test_mod>"
    )
    add_dependencies(moderngekko_mod_loader_test moderngekko_test_mod)
    if(TARGET moderngekko_netplay_protocol_test)
        add_dependencies(moderngekko_netplay_protocol_test moderngekko_test_mod)
    endif()
    add_test(NAME moderngekko.mod_loader
             COMMAND moderngekko_mod_loader_test)

    add_executable(moderngekko_cpu_primitives_test
        tests/cpu_primitives_test.cpp
    )
    target_link_libraries(moderngekko_cpu_primitives_test
        PRIVATE ModernGekko::LegacyRuntime
    )
    target_include_directories(moderngekko_cpu_primitives_test
        PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/vendor/dolphin_legacy"
    )
    add_test(NAME moderngekko.cpu_primitives
             COMMAND moderngekko_cpu_primitives_test)

    if(WIN32 OR CMAKE_SYSTEM_NAME STREQUAL "Linux")
        # Header-only, and built wherever the rule it covers has an
        # implementation. On other platforms the test is a no-op main, so there
        # is nothing to run.
        add_executable(moderngekko_cache_affinity_test
            tests/cache_affinity_test.cpp)
        target_include_directories(moderngekko_cache_affinity_test PRIVATE
            "${CMAKE_CURRENT_SOURCE_DIR}/tools")
        target_compile_features(moderngekko_cache_affinity_test PRIVATE cxx_std_23)
        add_test(NAME moderngekko.cache_affinity
                 COMMAND moderngekko_cache_affinity_test)
    endif()

    add_executable(moderngekko_address_space_test
        tests/address_space_test.cpp
    )
    target_link_libraries(moderngekko_address_space_test
        PRIVATE ModernGekko::LegacyRuntime
    )
    add_test(NAME moderngekko.address_space
             COMMAND moderngekko_address_space_test)

    add_library(moderngekko_runtime_test_module SHARED
        tests/fixtures/runtime_test_module.c
    )
    target_link_libraries(moderngekko_runtime_test_module
        PRIVATE ModernGekko::ABI
    )
    set_target_properties(moderngekko_runtime_test_module PROPERTIES
        PREFIX ""
        OUTPUT_NAME "moderngekko_runtime_test_module"
    )

    add_executable(moderngekko_runtime_test
        tests/runtime_test.cpp
    )
    target_link_libraries(moderngekko_runtime_test
        PRIVATE ModernGekko::LegacyRuntime
    )
    target_compile_definitions(moderngekko_runtime_test
        PRIVATE
            MODERNGEKKO_RUNTIME_TEST_MODULE_PATH="$<TARGET_FILE:moderngekko_runtime_test_module>"
    )
    add_dependencies(moderngekko_runtime_test moderngekko_runtime_test_module)
    add_test(NAME moderngekko.runtime
             COMMAND moderngekko_runtime_test)

    add_executable(moderngekko_dol_loader_test
        tests/dol_loader_test.cpp
    )
    target_link_libraries(moderngekko_dol_loader_test
        PRIVATE ModernGekko::LegacyRuntime
    )
    add_test(NAME moderngekko.dol_loader
             COMMAND moderngekko_dol_loader_test)

    add_executable(moderngekko_boot_environment_test
        tests/boot_environment_test.cpp
    )
    target_link_libraries(moderngekko_boot_environment_test
        PRIVATE ModernGekko::LegacyRuntime
    )
    add_test(NAME moderngekko.boot_environment
             COMMAND moderngekko_boot_environment_test)

    add_executable(moderngekko_gekko_definitions_test
        tests/gekko_definitions_test.cpp
    )
    target_link_libraries(moderngekko_gekko_definitions_test
        PRIVATE ModernGekko::LegacyRuntime
    )
    target_include_directories(moderngekko_gekko_definitions_test
        PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/vendor/dolphin_legacy"
    )
    add_test(NAME moderngekko.gekko_definitions
             COMMAND moderngekko_gekko_definitions_test)

    add_executable(moderngekko_interpreter_test
        tests/interpreter_test.cpp
    )
    target_link_libraries(moderngekko_interpreter_test
        PRIVATE ModernGekko::LegacyRuntime
    )
    add_test(NAME moderngekko.interpreter
             COMMAND moderngekko_interpreter_test)

    add_executable(moderngekko_hardware_core_test
        tests/hardware_core_test.cpp
    )
    target_link_libraries(moderngekko_hardware_core_test
        PRIVATE ModernGekko::LegacyRuntime
    )
    add_test(NAME moderngekko.hardware_core
             COMMAND moderngekko_hardware_core_test)

    add_executable(moderngekko_io_services_test
        tests/io_services_test.cpp
    )
    target_link_libraries(moderngekko_io_services_test
        PRIVATE ModernGekko::LegacyRuntime
    )
    add_test(NAME moderngekko.io_services
             COMMAND moderngekko_io_services_test)

    add_executable(moderngekko_audio_system_test
        tests/audio_system_test.cpp
    )
    target_link_libraries(moderngekko_audio_system_test
        PRIVATE ModernGekko::LegacyRuntime
    )
    add_test(NAME moderngekko.audio_system
             COMMAND moderngekko_audio_system_test)

    add_executable(moderngekko_gx_commands_test
        tests/gx_commands_test.cpp
    )
    target_link_libraries(moderngekko_gx_commands_test
        PRIVATE ModernGekko::LegacyRuntime
    )
    add_test(NAME moderngekko.gx_commands
             COMMAND moderngekko_gx_commands_test)

    add_executable(moderngekko_gx_state_test
        tests/gx_state_test.cpp
    )
    target_link_libraries(moderngekko_gx_state_test
        PRIVATE ModernGekko::LegacyRuntime
    )
    add_test(NAME moderngekko.gx_state
             COMMAND moderngekko_gx_state_test)

    add_executable(moderngekko_gx_vertex_test
        tests/gx_vertex_test.cpp
    )
    target_link_libraries(moderngekko_gx_vertex_test
        PRIVATE ModernGekko::LegacyRuntime
    )
    add_test(NAME moderngekko.gx_vertex
             COMMAND moderngekko_gx_vertex_test)

    add_executable(moderngekko_gx_conformance_test
        tests/gx_conformance_test.cpp
    )
    target_link_libraries(moderngekko_gx_conformance_test
        PRIVATE ModernGekko::LegacyRuntime
    )
    add_test(NAME moderngekko.gx_conformance
             COMMAND moderngekko_gx_conformance_test)

    add_executable(moderngekko_gx_texture_test
        tests/gx_texture_test.cpp
    )
    target_link_libraries(moderngekko_gx_texture_test
        PRIVATE ModernGekko::LegacyRuntime
    )
    add_test(NAME moderngekko.gx_texture
             COMMAND moderngekko_gx_texture_test)

    add_executable(moderngekko_gx_pipeline_test
        tests/gx_pipeline_test.cpp
    )
    target_link_libraries(moderngekko_gx_pipeline_test
        PRIVATE ModernGekko::LegacyRuntime
    )
    add_test(NAME moderngekko.gx_pipeline
             COMMAND moderngekko_gx_pipeline_test)

    add_executable(moderngekko_dolphin_shader_test
        tests/dolphin_shader_test.cpp
    )
    target_link_libraries(moderngekko_dolphin_shader_test
        PRIVATE ModernGekko::DolphinVideo
    )
    add_test(NAME moderngekko.dolphin_shader
             COMMAND moderngekko_dolphin_shader_test)
endif()
