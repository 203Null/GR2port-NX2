add_library(gr2port_horizon_host OBJECT
    direct.c
    gr2_app0.c
    gr2_archive.c
    gr2_direct.c
    pad/gr2_pad.c
    pad/ps4_pad_motion.c
)

set_target_properties(gr2port_horizon_host PROPERTIES
    C_STANDARD 11
    C_STANDARD_REQUIRED YES
    POSITION_INDEPENDENT_CODE YES
)

target_compile_definitions(gr2port_horizon_host PRIVATE __SWITCH__ __SWITCH2__)
target_include_directories(gr2port_horizon_host
    PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}"
    PRIVATE "${GR2PORT_LIBOUNCE_INCLUDE_DIR}"
)


# Link this separately for applications that need physical pages outside the SDK heap.
add_library(gr2port_horizon_heap OBJECT heap-budget.c)
set_target_properties(gr2port_horizon_heap PROPERTIES C_STANDARD 11 C_STANDARD_REQUIRED YES POSITION_INDEPENDENT_CODE YES)
target_compile_definitions(gr2port_horizon_heap PRIVATE __SWITCH__ __SWITCH2__)
target_include_directories(gr2port_horizon_heap PRIVATE "${GR2PORT_LIBOUNCE_INCLUDE_DIR}")
