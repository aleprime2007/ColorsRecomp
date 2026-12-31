cmake_minimum_required(VERSION 3.20)
project(colors_module_wrapper C)

# ---------------------------------------------------------------------------
# ColorsRecomp per-game module wrapper.
#
# The vendored ModernGekko module template owns the StaticRecomp ABI, the
# chunk tables and the GXRuntime CPU objects; duplicating that glue here would
# let the ABI drift.  Instead this wrapper adds the template as a subproject
# and injects the module-side sources: batch_dispatch.c batches several guest
# blocks per chassis dispatch, cpk_hle.c implements the game's CRI CPK file
# reading, audio_hle.c implements native game-audio decoding and mixing,
# render_hle.c implements compiled high-level scene draw rendering,
# shader_hle.c implements native vertex-transform/shader kernels,
# render2d_hle.c implements native 2D GX primitive/sprite batching,
# movie_hle.c implements native SFD movie playback, and hle_parallel.c provides
# the persistent worker pool used by large HLE hashing/vertex batches.
# The template's own export is renamed so the override can provide the real
# staticrecomp_get_module.
#
# The top-level build passes:
#   COLORS_TEMPLATE_DIR       vendored module-template directory
#   COLORS_BATCH_SOURCE       batched-dispatch override source
#   COLORS_HLE_SOURCE         game-specific HLE source (CPK reader)
#   COLORS_AUDIO_HLE_SOURCE   native game-audio HLE source
#   COLORS_RENDER_HLE_SOURCE  high-level scene renderer HLE source
#   COLORS_MODULE_TARGET      expected module target (g<game id>_recomp)
# plus the template's usual GAME_ID/GENERATED_DIR/GXRUNTIME_DIR/... settings.
# ---------------------------------------------------------------------------

set(COLORS_TEMPLATE_DIR "" CACHE PATH
    "Vendored ModernGekko module template directory")
set(COLORS_BATCH_SOURCE "" CACHE FILEPATH
    "Batched-dispatch override source")
set(COLORS_HLE_SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/cpk_hle.c" CACHE FILEPATH
    "Game-specific HLE source (CRI CPK file reading)")
set(COLORS_AUDIO_HLE_SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/audio_hle.c" CACHE FILEPATH
    "Game-specific HLE source (native game audio decoding and mixing)")
set(COLORS_RENDER_HLE_SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/render_hle.c" CACHE FILEPATH
    "High-level scene renderer HLE source")
set(COLORS_SHADER_HLE_SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/shader_hle.c" CACHE FILEPATH
    "High-level shader/vertex-transform HLE source")
set(COLORS_RENDER2D_HLE_SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/render2d_hle.c" CACHE FILEPATH
    "High-level 2D rendering HLE source")
set(COLORS_MOVIE_HLE_SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/movie_hle.c" CACHE FILEPATH
    "High-level SFD movie playback HLE source")
set(COLORS_PLAYER_HLE_SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/player_hle.c" CACHE FILEPATH
    "High-level player physics/state/flag HLE source")
set(COLORS_PARTICLE_HLE_SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/particle_hle.c" CACHE FILEPATH
    "High-level particle/effect HLE source")
set(COLORS_ARC_HLE_SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/arc_hle.c" CACHE FILEPATH
    "High-level ARC archive filesystem HLE source")
set(COLORS_HLE_PARALLEL_SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/hle_parallel.c" CACHE FILEPATH
    "Persistent worker pool for compute-heavy HLE stages")
set(COLORS_MODULE_TARGET "" CACHE STRING
    "Name of the module target to extend")

if(NOT COLORS_TEMPLATE_DIR OR
   NOT EXISTS "${COLORS_TEMPLATE_DIR}/CMakeLists.txt")
    message(FATAL_ERROR
        "COLORS_TEMPLATE_DIR must name the vendored module template "
        "(got '${COLORS_TEMPLATE_DIR}').")
endif()
if(NOT COLORS_BATCH_SOURCE OR NOT EXISTS "${COLORS_BATCH_SOURCE}")
    message(FATAL_ERROR
        "COLORS_BATCH_SOURCE must name batch_dispatch.c "
        "(got '${COLORS_BATCH_SOURCE}').")
endif()

add_subdirectory("${COLORS_TEMPLATE_DIR}"
                 "${CMAKE_CURRENT_BINARY_DIR}/template")

if(NOT COLORS_MODULE_TARGET)
    set(COLORS_MODULE_TARGET "g${GAME_ID}_recomp")
endif()
if(NOT TARGET "${COLORS_MODULE_TARGET}")
    message(FATAL_ERROR
        "Module template did not define target '${COLORS_MODULE_TARGET}'.")
endif()

# The template normally writes the shared library to its own build directory.
# Keep the file where the top-level build expects it
# (<module build dir>/g<game id>_recomp.<ext>).
set_target_properties("${COLORS_MODULE_TARGET}" PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")

# Keep the wrapper sources out of the generated-chunk unity batches so a
# change to the HLE layer does not force unrelated chunk files to be rebuilt.
if(NOT COLORS_RENDER_HLE_SOURCE OR NOT EXISTS "${COLORS_RENDER_HLE_SOURCE}")
    message(FATAL_ERROR
        "COLORS_RENDER_HLE_SOURCE must name render_hle.c "
        "(got '${COLORS_RENDER_HLE_SOURCE}').")
endif()
if(NOT COLORS_SHADER_HLE_SOURCE OR NOT EXISTS "${COLORS_SHADER_HLE_SOURCE}")
    message(FATAL_ERROR
        "COLORS_SHADER_HLE_SOURCE must name shader_hle.c "
        "(got '${COLORS_SHADER_HLE_SOURCE}').")
endif()
if(NOT COLORS_RENDER2D_HLE_SOURCE OR NOT EXISTS "${COLORS_RENDER2D_HLE_SOURCE}")
    message(FATAL_ERROR
        "COLORS_RENDER2D_HLE_SOURCE must name render2d_hle.c "
        "(got '${COLORS_RENDER2D_HLE_SOURCE}').")
endif()
if(NOT COLORS_MOVIE_HLE_SOURCE OR NOT EXISTS "${COLORS_MOVIE_HLE_SOURCE}")
    message(FATAL_ERROR
        "COLORS_MOVIE_HLE_SOURCE must name movie_hle.c "
        "(got '${COLORS_MOVIE_HLE_SOURCE}').")
endif()
if(NOT COLORS_PLAYER_HLE_SOURCE OR NOT EXISTS "${COLORS_PLAYER_HLE_SOURCE}")
    message(FATAL_ERROR
        "COLORS_PLAYER_HLE_SOURCE must name player_hle.c "
        "(got '${COLORS_PLAYER_HLE_SOURCE}').")
endif()
if(NOT COLORS_PARTICLE_HLE_SOURCE OR NOT EXISTS "${COLORS_PARTICLE_HLE_SOURCE}")
    message(FATAL_ERROR
        "COLORS_PARTICLE_HLE_SOURCE must name particle_hle.c "
        "(got '${COLORS_PARTICLE_HLE_SOURCE}').")
endif()
if(NOT COLORS_ARC_HLE_SOURCE OR NOT EXISTS "${COLORS_ARC_HLE_SOURCE}")
    message(FATAL_ERROR
        "COLORS_ARC_HLE_SOURCE must name arc_hle.c "
        "(got '${COLORS_ARC_HLE_SOURCE}').")
endif()

set_source_files_properties("${COLORS_BATCH_SOURCE}" "${COLORS_HLE_SOURCE}"
    "${COLORS_AUDIO_HLE_SOURCE}" "${COLORS_RENDER_HLE_SOURCE}"
    "${COLORS_SHADER_HLE_SOURCE}" "${COLORS_RENDER2D_HLE_SOURCE}"
    "${COLORS_MOVIE_HLE_SOURCE}" "${COLORS_HLE_PARALLEL_SOURCE}"
    "${COLORS_PLAYER_HLE_SOURCE}" "${COLORS_PARTICLE_HLE_SOURCE}"
    "${COLORS_ARC_HLE_SOURCE}"
    PROPERTIES SKIP_UNITY_BUILD_INCLUSION ON)

target_sources("${COLORS_MODULE_TARGET}" PRIVATE
    "${COLORS_BATCH_SOURCE}" "${COLORS_HLE_SOURCE}" "${COLORS_AUDIO_HLE_SOURCE}"
    "${COLORS_RENDER_HLE_SOURCE}" "${COLORS_SHADER_HLE_SOURCE}"
    "${COLORS_RENDER2D_HLE_SOURCE}" "${COLORS_MOVIE_HLE_SOURCE}"
    "${COLORS_HLE_PARALLEL_SOURCE}" "${COLORS_PLAYER_HLE_SOURCE}"
    "${COLORS_PARTICLE_HLE_SOURCE}" "${COLORS_ARC_HLE_SOURCE}")
if(NOT WIN32)
    find_package(Threads REQUIRED)
    target_link_libraries("${COLORS_MODULE_TARGET}" PRIVATE ${CMAKE_DL_LIBS} Threads::Threads)
endif()

# Rename the template's export across the target; batch_dispatch.c #undefs the
# macro at its top and defines the real, batching staticrecomp_get_module.
target_compile_definitions("${COLORS_MODULE_TARGET}" PRIVATE
    staticrecomp_get_module=colors_template_get_module)
