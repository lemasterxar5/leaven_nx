# The app (the file keeps its first name, prepare.nro): its pages are
# portable (source/app, tested on a PC), and its live example runs the
# plugin's own generator and upscalers.
lsfg_runtime_shader(scene_vert vert "${CMAKE_CURRENT_SOURCE_DIR}/shaders/scene.vert")
lsfg_runtime_shader(scene_frag frag "${CMAKE_CURRENT_SOURCE_DIR}/shaders/scene.frag")
lsfg_runtime_shader(depth_frag frag "${CMAKE_CURRENT_SOURCE_DIR}/shaders/depth.frag")
lsfg_runtime_shader(ui_vert vert "${CMAKE_CURRENT_SOURCE_DIR}/shaders/ui.vert")
lsfg_runtime_shader(ui_frag frag "${CMAKE_CURRENT_SOURCE_DIR}/shaders/ui.frag")

find_path(LSFG_CURL_INCLUDE_DIR curl/curl.h REQUIRED)
find_library(LSFG_CURL_LIBRARY curl REQUIRED)
find_library(LSFG_ZLIB_LIBRARY z REQUIRED)

add_executable(
    lsfg_prepare
    source/main.cpp
    source/app/canvas.cpp
    source/app/community.cpp
    source/app/culture.cpp
    source/app/help.cpp
    source/app/install.cpp
    source/app/json.cpp
    source/app/options.cpp
    source/app/packed.cpp
    source/app/pages.cpp
    source/app/release.cpp
    source/app/ui.cpp
    source/app/scene.cpp
    source/console/community_job.cpp
    source/console/library.cpp
    source/console/network.cpp
    source/console/preview.cpp
    source/console/profiles.cpp
    source/console/program.cpp
    source/console/screen.cpp
    source/console/shaders_job.cpp
    source/console/stand_ins.cpp
    source/console/updater.cpp
    source/console/worker.cpp
    "${PROJECT_SOURCE_DIR}/runtime/plugin/source/framegen/antialias.cpp"
    "${PROJECT_SOURCE_DIR}/runtime/plugin/source/framegen/frame_gen.cpp"
    "${PROJECT_SOURCE_DIR}/runtime/plugin/source/framegen/gpu.cpp"
    "${PROJECT_SOURCE_DIR}/third_party/qrcodegen/qrcodegen.cpp"
)
target_compile_definitions(lsfg_prepare PRIVATE "LSFG_APP_VERSION=\"${PROJECT_VERSION}\"" CURL_STATICLIB)
# As its author wrote it.
set_source_files_properties("${PROJECT_SOURCE_DIR}/third_party/qrcodegen/qrcodegen.cpp" PROPERTIES COMPILE_OPTIONS "-w")
target_include_directories(lsfg_prepare SYSTEM PRIVATE "${PROJECT_SOURCE_DIR}/third_party/qrcodegen" "${PROJECT_SOURCE_DIR}/third_party/stb" "${LSFG_CURL_INCLUDE_DIR}")
target_link_libraries(
    lsfg_prepare
    PRIVATE
        lsfg::backend
        lsfg::cache_pack
        lsfg::cache_store
        lsfg::dksh_format
        lsfg::hash
        lsfg::image_graph
        lsfg::policy
        lsfg::prepare
        lsfg::profile
        lsfg::protocol
        lsfg::version
        lsfg_framegen_shaders
        ${_runtime_shader_libraries}
        lsfg::deko3d_interop
        $<IF:$<CONFIG:Debug>,deko3dd,deko3d>
        "${LSFG_CURL_LIBRARY}"
        "${LSFG_ZLIB_LIBRARY}"
        lsfg_project_options
)

lsfg_add_texts(lsfg_prepare app_texts "${CMAKE_CURRENT_SOURCE_DIR}/texts")

# The name and picture the homebrew menu shows.
nx_generate_nacp(
    OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/lsfg-prepare.nacp"
    NAME "leaven_nx"
    AUTHOR "lemasterxar5"
    VERSION "${PROJECT_VERSION}"
)

nx_create_nro(
    lsfg_prepare_nro
    TARGET lsfg_prepare
    NACP "${CMAKE_CURRENT_BINARY_DIR}/lsfg-prepare.nacp"
    ICON "${CMAKE_CURRENT_SOURCE_DIR}/icon.jpg"
    OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/lsfg-prepare.nro"
)
