lsfg_require_saltynx()

find_program(LSFG_UAM_TOOL NAMES uam REQUIRED)
find_program(LSFG_PYTHON NAMES python3 python REQUIRED)
# What every shader goes through once compiled: some of the instruction pairs
# this uam makes go wrong on the console.
set(_settle_script "${PROJECT_SOURCE_DIR}/scripts/settle-shader-timing.py")

set(_coexistence_shader "${CMAKE_CURRENT_SOURCE_DIR}/shaders/coexistence.comp")
set(_coexistence_dksh "${CMAKE_CURRENT_BINARY_DIR}/coexistence.dksh")
add_custom_command(
    OUTPUT "${_coexistence_dksh}"
    COMMAND "${LSFG_UAM_TOOL}" -s comp -o "${_coexistence_dksh}" "${_coexistence_shader}"
    COMMAND "${LSFG_PYTHON}" "${_settle_script}" "${_coexistence_dksh}"
    DEPENDS "${_coexistence_shader}" "${_settle_script}"
    COMMENT "Compiling deko3d coexistence probe shader"
    VERBATIM
)
add_custom_target(lsfg_coexistence_dksh DEPENDS "${_coexistence_dksh}")
dkp_set_target_file(lsfg_coexistence_dksh "${_coexistence_dksh}")
dkp_add_embedded_binary_library(lsfg_coexistence_shader lsfg_coexistence_dksh)

# The runtime's own shaders (GPL, shipped compiled inside the plugin).
set(LSFG_UAM_H2OP_TOOL "" CACHE FILEPATH
    "A uam with renut's patches 15 and 19 (dk_h2op), to build Mako's FP16 form")
set(_runtime_shader_libraries "")
# --all: every pair apart, for the shaders asked to.
set(_settle_arguments "")
function(lsfg_runtime_shader name stage source)
    # Again: the app calls this from its own directory.
    set(_settle_script "${PROJECT_SOURCE_DIR}/scripts/settle-shader-timing.py")
    set(_dksh "${CMAKE_CURRENT_BINARY_DIR}/${name}.dksh")
    set(_tool "${LSFG_UAM_TOOL}")
    if(ARGN)
        set(_tool "${ARGN}")
    endif()
    add_custom_command(
        OUTPUT "${_dksh}"
        COMMAND "${_tool}" -s ${stage} -o "${_dksh}" "${source}"
        COMMAND "${LSFG_PYTHON}" "${_settle_script}" ${_settle_arguments} "${_dksh}"
        DEPENDS "${source}" "${_settle_script}"
        COMMENT "Compiling ${name}"
        VERBATIM
    )
    add_custom_target(lsfg_${name}_dksh DEPENDS "${_dksh}")
    dkp_set_target_file(lsfg_${name}_dksh "${_dksh}")
    dkp_add_embedded_binary_library(lsfg_${name}_shader lsfg_${name}_dksh)
    set(_runtime_shader_libraries ${_runtime_shader_libraries} lsfg_${name}_shader PARENT_SCOPE)
endfunction()

# A shader whose //@include lines and defines (the names after its source) are
# put in first: uam has neither.
function(lsfg_expanded_shader name source)
    set(_script "${PROJECT_SOURCE_DIR}/cmake/LsfgShaderExpand.cmake")
    set(_expanded "${CMAKE_CURRENT_BINARY_DIR}/${name}.comp")
    string(JOIN " " _defines ${ARGN})
    add_custom_command(
        OUTPUT "${_expanded}"
        COMMAND "${CMAKE_COMMAND}" "-DIN=${source}" "-DOUT=${_expanded}" "-DDEFINES=${_defines}" -P "${_script}"
        DEPENDS
            "${source}"
            "${PROJECT_SOURCE_DIR}/shaders/upscale/common.glsl"
            "${PROJECT_SOURCE_DIR}/shaders/upscale/walk.glsl"
            "${PROJECT_SOURCE_DIR}/shaders/mako/mako_at.glsl"
            "${PROJECT_SOURCE_DIR}/shaders/fsr/fsr1_at.glsl"
            "${PROJECT_SOURCE_DIR}/shaders/aa/common.glsl"
            "${PROJECT_SOURCE_DIR}/shaders/aa/jobs.glsl"
            "${_script}"
        COMMENT "Expanding ${name}"
        VERBATIM
    )
    lsfg_runtime_shader(${name} comp "${_expanded}")
    set(_runtime_shader_libraries ${_runtime_shader_libraries} PARENT_SCOPE)
endfunction()

lsfg_runtime_shader(present_vert vert "${PROJECT_SOURCE_DIR}/shaders/present/present.vert")
lsfg_runtime_shader(present_frag frag "${PROJECT_SOURCE_DIR}/shaders/present/present.frag")
lsfg_runtime_shader(light_frag frag "${PROJECT_SOURCE_DIR}/shaders/lsfg/light.frag")
lsfg_runtime_shader(agree_frag frag "${PROJECT_SOURCE_DIR}/shaders/lsfg/agree.frag")
lsfg_runtime_shader(light_agree_frag frag "${PROJECT_SOURCE_DIR}/shaders/lsfg/light_agree.frag")
lsfg_runtime_shader(bilinear comp "${PROJECT_SOURCE_DIR}/shaders/mako/bilinear.comp")
# FSR's gathers were what those pairs broke. Every pair apart costs these 1 %.
set(_settle_arguments --all)
lsfg_expanded_shader(mako "${PROJECT_SOURCE_DIR}/shaders/mako/mako.comp")
lsfg_expanded_shader(mako_flat "${PROJECT_SOURCE_DIR}/shaders/mako/mako.comp" LSFG_FLAT)
lsfg_expanded_shader(fsr1 "${PROJECT_SOURCE_DIR}/shaders/fsr/fsr1.comp")
# "Smooth edges": the same leaving their marks, and the pass that follows.
lsfg_expanded_shader(mako_marks "${PROJECT_SOURCE_DIR}/shaders/mako/mako.comp" LSFG_EDGES)
lsfg_expanded_shader(mako_flat_marks "${PROJECT_SOURCE_DIR}/shaders/mako/mako.comp" LSFG_EDGES LSFG_FLAT)
lsfg_expanded_shader(mako_edges "${PROJECT_SOURCE_DIR}/shaders/upscale/edges.comp")
lsfg_expanded_shader(fsr1_marks "${PROJECT_SOURCE_DIR}/shaders/fsr/fsr1.comp" LSFG_EDGES)
lsfg_expanded_shader(fsr1_edges "${PROJECT_SOURCE_DIR}/shaders/upscale/edges.comp" LSFG_FSR)
# "Antialiasing".
lsfg_expanded_shader(fxaa "${PROJECT_SOURCE_DIR}/shaders/aa/fxaa.comp")
lsfg_expanded_shader(fxaa_put "${PROJECT_SOURCE_DIR}/shaders/aa/fxaa_put.comp")
lsfg_expanded_shader(smaa_edges "${PROJECT_SOURCE_DIR}/shaders/aa/smaa_edges.comp")
lsfg_expanded_shader(smaa "${PROJECT_SOURCE_DIR}/shaders/aa/smaa.comp")
lsfg_expanded_shader(smaa_late "${PROJECT_SOURCE_DIR}/shaders/aa/late.comp")
set(_settle_arguments "")
set(_have_mako_fp16 0)
if(LSFG_UAM_H2OP_TOOL)
    lsfg_runtime_shader(mako_fp16 comp "${PROJECT_SOURCE_DIR}/shaders/mako/mako_fp16.comp" "${LSFG_UAM_H2OP_TOOL}")
    set(_have_mako_fp16 1)
endif()
# What framegen/gpu.cpp and antialias.cpp need, for the app too (apps/prepare).
add_library(lsfg_framegen_shaders INTERFACE)
target_link_libraries(lsfg_framegen_shaders INTERFACE ${_runtime_shader_libraries})
# Object libraries give what they hold only to who links them directly.
foreach(_library IN LISTS _runtime_shader_libraries)
    target_sources(lsfg_framegen_shaders INTERFACE "$<TARGET_OBJECTS:${_library}>")
endforeach()
target_compile_definitions(lsfg_framegen_shaders INTERFACE LSFG_HAVE_MAKO_FP16=${_have_mako_fp16})

# The toolchain links every executable with libnx's specs.
string(
    REGEX REPLACE
    "-specs=[^ ]*switch\\.specs"
    # Quoted: the link line goes through a shell and the source path may hold
    # a space.
    "-specs=\"${CMAKE_CURRENT_SOURCE_DIR}/plugin.specs\""
    CMAKE_EXE_LINKER_FLAGS
    "${CMAKE_EXE_LINKER_FLAGS}"
)

if(NOT CMAKE_EXE_LINKER_FLAGS MATCHES "plugin\\.specs")
    message(FATAL_ERROR "could not replace libnx's specs in the link flags for the plugin")
endif()

add_executable(
    lsfg_plugin
    source/crt0/_crt0.s
    source/crt0/dynamic.cpp
    source/coexistence.cpp
    source/deferred.cpp
    source/deferred_thunk.s
    source/framegen/antialias.cpp
    source/framegen/frame_gen.cpp
    source/framegen/gpu.cpp
    source/framegen/nvn_bridge.cpp
    source/framegen/presenter.cpp
    source/framegen/virtual_window.cpp
    source/framegen/window_images.cpp
    source/framegen/within.cpp
    source/game_heap.cpp
    source/imports.cpp
    source/keeper.cpp
    source/limiter.cpp
    source/sd_card.cpp
    source/start_log.cpp
    source/startup_heap.cpp
    source/runtime_log.cpp
    source/sync.cpp
    source/symbols.cpp
    source/salty_session.cpp
    source/preload.cpp
    source/link.cpp
    source/main.cpp
    source/no_syscalls.s
    source/nv_service.c
    source/nv_channel.cpp
    source/nv_fence.cpp
    source/nv_memory.cpp
    source/nv_session.cpp
    source/nv_session_thunk.s
    source/nvn_hooks.cpp
    source/observations.cpp
    source/report.cpp
)

set_target_properties(
    lsfg_plugin
    PROPERTIES
        OUTPUT_NAME leaven_nx
        SUFFIX .elf
)

target_compile_definitions(lsfg_plugin PRIVATE SWITCH)
target_include_directories(lsfg_plugin SYSTEM PRIVATE "${LSFG_SALTYNX_INCLUDE_DIR}")
target_link_libraries(
    lsfg_plugin
    PRIVATE
        lsfg::backend
        lsfg::cache_pack
        lsfg::dksh_format
        lsfg::instrument
        lsfg::logging
        lsfg::policy
        lsfg::profile
        lsfg::protocol
        lsfg::version
        lsfg::deko3d_interop
        lsfg_coexistence_shader
        lsfg_framegen_shaders
        $<IF:$<CONFIG:Debug>,deko3dd,deko3d>
)

# The loader resolves the SaltySD_* imports by walking this ELF's dynamic
# relocations.
target_link_options(
    lsfg_plugin
    PRIVATE
        -Wl,-z,max-page-size=0x1000
        # game_heap.cpp: the plugin's allocations go to the game's allocator.
        -Wl,--wrap=_malloc_r,--wrap=_free_r,--wrap=_realloc_r,--wrap=_calloc_r,--wrap=_memalign_r
        -Wl,--wrap=mutexLock,--wrap=mutexTryLock,--wrap=mutexUnlock,--wrap=mutexIsLockedByCurrentThread,--wrap=condvarWaitTimeout
        # nv_fence.cpp: deko3d's fence waits hold no event of the game's session.
        -Wl,--wrap=nvFenceWait,--wrap=nvMultiFenceWait
        "-Wl,--dynamic-list=${CMAKE_CURRENT_SOURCE_DIR}/dynamic_symbols.txt"
)

add_custom_command(
    TARGET lsfg_plugin
    POST_BUILD
    COMMAND "${CMAKE_STRIP}" --strip-debug "$<TARGET_FILE:lsfg_plugin>"
    COMMAND
        "${CMAKE_COMMAND}"
        "-DPLUGIN_ELF=$<TARGET_FILE:lsfg_plugin>"
        "-DREADELF=${CMAKE_READELF}"
        -P "${PROJECT_SOURCE_DIR}/cmake/CheckPluginElf.cmake"
    VERBATIM
)
