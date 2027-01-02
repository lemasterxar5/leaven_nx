add_executable(lsfg_common_tests common_tests.cpp)
target_link_libraries(
    lsfg_common_tests
    PRIVATE
        lsfg::logging
        lsfg::protocol
        lsfg::cache_format
        lsfg_project_options
)
add_test(NAME lsfg_common_tests COMMAND lsfg_common_tests)

add_executable(lsfg_instrumentation_tests instrumentation_tests.cpp)
target_link_libraries(
    lsfg_instrumentation_tests
    PRIVATE
        lsfg::instrument
        lsfg::profile
        lsfg_project_options
)
target_compile_definitions(
    lsfg_instrumentation_tests
    PRIVATE "LSFG_PROFILES_DIR=\"${PROJECT_SOURCE_DIR}/profiles\""
)
add_test(NAME lsfg_instrumentation_tests COMMAND lsfg_instrumentation_tests)

add_executable(lsfg_extraction_tests extraction_tests.cpp)
target_link_libraries(
    lsfg_extraction_tests
    PRIVATE
        lsfg::cache_format
        lsfg::hash
        lsfg::pe
        lsfg::shader_set
        lsfg::spirv
        lsfg_project_options
)
add_test(NAME lsfg_extraction_tests COMMAND lsfg_extraction_tests)

add_executable(lsfg_dxbc_tests dxbc_tests.cpp)
target_link_libraries(
    lsfg_dxbc_tests
    PRIVATE
        lsfg::dxbc
        lsfg::pe
        lsfg::shader_set
        lsfg::spirv
        lsfg::translate
        lsfg_project_options
)
add_test(NAME lsfg_dxbc_tests COMMAND lsfg_dxbc_tests)

add_executable(lsfg_graph_tests graph_tests.cpp)
target_link_libraries(
    lsfg_graph_tests
    PRIVATE
        lsfg::image_graph
        lsfg::shader_set
        lsfg_project_options
)
add_test(NAME lsfg_graph_tests COMMAND lsfg_graph_tests)

add_executable(lsfg_cache_tests cache_tests.cpp)
target_link_libraries(
    lsfg_cache_tests
    PRIVATE
        lsfg::cache_store
        lsfg::image_graph
        lsfg::shader_set
        lsfg_project_options
)
add_test(NAME lsfg_cache_tests COMMAND lsfg_cache_tests)

add_executable(lsfg_pack_tests pack_tests.cpp)
target_link_libraries(lsfg_pack_tests PRIVATE lsfg::cache_pack lsfg::policy lsfg_project_options)
add_test(NAME lsfg_pack_tests COMMAND lsfg_pack_tests)

add_executable(lsfg_image_tests image_tests.cpp)
target_link_libraries(
    lsfg_image_tests
    PRIVATE
        lsfg::image_compare
        lsfg::image_file
        lsfg::image_graph
        lsfg_project_options
)
add_test(NAME lsfg_image_tests COMMAND lsfg_image_tests)

add_executable(lsfg_backend_tests backend_tests.cpp)
target_link_libraries(
    lsfg_backend_tests
    PRIVATE
        lsfg::backend
        lsfg::dksh
        lsfg::image_graph
        lsfg::shader_set
        lsfg_project_options
)
add_test(NAME lsfg_backend_tests COMMAND lsfg_backend_tests)

add_executable(lsfg_translation_tests translation_tests.cpp)
target_link_libraries(
    lsfg_translation_tests
    PRIVATE
        lsfg::dksh
        lsfg::spirv
        lsfg::translate
        lsfg_project_options
)
add_test(NAME lsfg_translation_tests COMMAND lsfg_translation_tests)

add_executable(lsfg_order_tests order_tests.cpp)
target_link_libraries(lsfg_order_tests PRIVATE lsfg::backend lsfg_project_options)
add_test(NAME lsfg_order_tests COMMAND lsfg_order_tests)

add_executable(lsfg_light_tests light_tests.cpp)
target_link_libraries(lsfg_light_tests PRIVATE lsfg::backend lsfg::policy lsfg::shader_set lsfg_project_options)
add_test(NAME lsfg_light_tests COMMAND lsfg_light_tests)

add_executable(lsfg_policy_tests policy_tests.cpp)
target_link_libraries(lsfg_policy_tests PRIVATE lsfg::policy lsfg_project_options)
add_test(NAME lsfg_policy_tests COMMAND lsfg_policy_tests)

add_executable(lsfg_mako_tests mako_tests.cpp)
target_link_libraries(lsfg_mako_tests PRIVATE lsfg_project_options)
target_compile_definitions(lsfg_mako_tests PRIVATE "LSFG_SHADERS_DIR=\"${PROJECT_SOURCE_DIR}/shaders\"")
target_include_directories(
    lsfg_mako_tests
    PRIVATE "${PROJECT_SOURCE_DIR}/runtime/plugin/source" "${CMAKE_CURRENT_BINARY_DIR}/shaders"
)
# It runs whole pictures through them: a minute and a half unoptimized.
if(NOT MSVC)
    target_compile_options(lsfg_mako_tests PRIVATE -O2)
endif()
# The upscaler's shaders as C++, each way the plugin builds them.
set(_upscaler_pieces mako/mako_at.glsl fsr/fsr1_at.glsl upscale/common.glsl upscale/walk.glsl)
list(TRANSFORM _upscaler_pieces PREPEND "${PROJECT_SOURCE_DIR}/shaders/")
function(lsfg_shader_for_tests name source)
    set(_shader "${PROJECT_SOURCE_DIR}/shaders/${source}")
    set(_inc "${CMAKE_CURRENT_BINARY_DIR}/shaders/${name}.inc")
    string(REPLACE ";" " " _defines "${ARGN}")
    add_custom_command(
        OUTPUT "${_inc}"
        COMMAND "${CMAKE_COMMAND}" -E make_directory "${CMAKE_CURRENT_BINARY_DIR}/shaders"
        COMMAND
            "${CMAKE_COMMAND}" "-DIN=${_shader}" "-DOUT=${_inc}" "-DDEFINES=${_defines}" "-DCPLUSPLUS=${name}"
            -P "${PROJECT_SOURCE_DIR}/cmake/LsfgShaderExpand.cmake"
        DEPENDS "${_shader}" ${_upscaler_pieces} "${PROJECT_SOURCE_DIR}/cmake/LsfgShaderExpand.cmake"
        VERBATIM
    )
    target_sources(lsfg_mako_tests PRIVATE "${_inc}")
endfunction()
lsfg_shader_for_tests(walk_mako mako/mako.comp)
lsfg_shader_for_tests(walk_mako_flat mako/mako.comp LSFG_FLAT)
lsfg_shader_for_tests(walk_mako_marks mako/mako.comp LSFG_EDGES)
lsfg_shader_for_tests(walk_mako_flat_marks mako/mako.comp LSFG_EDGES LSFG_FLAT)
lsfg_shader_for_tests(walk_fsr1 fsr/fsr1.comp)
lsfg_shader_for_tests(walk_fsr1_marks fsr/fsr1.comp LSFG_EDGES)
lsfg_shader_for_tests(edges_mako upscale/edges.comp)
lsfg_shader_for_tests(edges_fsr1 upscale/edges.comp LSFG_FSR)
add_test(NAME lsfg_mako_tests COMMAND lsfg_mako_tests)

add_executable(lsfg_antialias_tests antialias_tests.cpp)
target_link_libraries(lsfg_antialias_tests PRIVATE lsfg::protocol lsfg_project_options)
target_include_directories(lsfg_antialias_tests PRIVATE "${PROJECT_SOURCE_DIR}/runtime/plugin/source")
add_test(NAME lsfg_antialias_tests COMMAND lsfg_antialias_tests)

# The app's portable half.
set(_app_source "${PROJECT_SOURCE_DIR}/apps/prepare/source")
add_executable(
    lsfg_app_tests
    app_tests.cpp
    "${_app_source}/app/community.cpp"
    "${_app_source}/app/culture.cpp"
    "${_app_source}/app/install.cpp"
    "${_app_source}/app/json.cpp"
    "${_app_source}/app/options.cpp"
    "${_app_source}/app/packed.cpp"
    "${_app_source}/app/release.cpp"
    "${_app_source}/console/profiles.cpp"
    "${PROJECT_SOURCE_DIR}/third_party/qrcodegen/qrcodegen.cpp"
)
target_include_directories(lsfg_app_tests PRIVATE "${_app_source}")
target_include_directories(
    lsfg_app_tests SYSTEM PRIVATE "${PROJECT_SOURCE_DIR}/third_party/qrcodegen" "${PROJECT_SOURCE_DIR}/third_party/stb"
)
target_link_libraries(
    lsfg_app_tests
    PRIVATE
        lsfg::cache_format
        lsfg::language
        lsfg::policy
        lsfg::profile
        lsfg::protocol
        lsfg_project_options
)
add_test(NAME lsfg_app_tests COMMAND lsfg_app_tests)

# The community's list, from GitHub's forms.
add_test(
    NAME lsfg_community_profiles
    COMMAND "${LSFG_PYTHON}" -B "${PROJECT_SOURCE_DIR}/tests/community_profiles_tests.py"
)

# The translations of the app and the overlay.
add_executable(lsfg_language_tests language_tests.cpp)
target_link_libraries(lsfg_language_tests PRIVATE lsfg::language lsfg_project_options)
lsfg_add_texts(lsfg_language_tests app_texts "${PROJECT_SOURCE_DIR}/apps/prepare/texts")
lsfg_add_texts(lsfg_language_tests overlay_texts "${PROJECT_SOURCE_DIR}/overlay/leaven_nx/texts")
add_test(NAME lsfg_language_tests COMMAND lsfg_language_tests)
add_test(
    NAME lsfg_language_files
    COMMAND "${LSFG_PYTHON}" -B "${PROJECT_SOURCE_DIR}/scripts/language-tables.py" check
)
