add_executable(lsfg_prepare source/main.cpp)
target_link_libraries(
    lsfg_prepare
    PRIVATE
        lsfg::backend
        lsfg::cache_store
        lsfg::hash
        lsfg::image_graph
        lsfg::logging
        lsfg::prepare
        lsfg::version
        lsfg_project_options
)

# The name the homebrew menu shows.
nx_generate_nacp(
    OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/lsfg-prepare.nacp"
    NAME "Preparar shaders LSFG"
    AUTHOR "leaven_nx"
    VERSION "${PROJECT_VERSION}"
)

nx_create_nro(
    lsfg_prepare_nro
    TARGET lsfg_prepare
    NACP "${CMAKE_CURRENT_BINARY_DIR}/lsfg-prepare.nacp"
    OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/lsfg-prepare.nro"
)

