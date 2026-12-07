add_library(gr2port_horizon_media OBJECT gr2_movie.c gr2_audio.c audioout-switch.c)
set_target_properties(gr2port_horizon_media PROPERTIES C_STANDARD 11 C_STANDARD_REQUIRED YES POSITION_INDEPENDENT_CODE YES)
target_include_directories(gr2port_horizon_media
    PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}"
    PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/../host"
            "${GR2PORT_FFMPEG_ROOT}/include"
)

target_compile_definitions(gr2port_horizon_media PRIVATE __SWITCH__ __SWITCH2__)
target_include_directories(gr2port_horizon_media PRIVATE "${GR2PORT_LIBOUNCE_INCLUDE_DIR}")

