add_library(gr2port_horizon_usb OBJECT
    asset-usb.c
    bridge.c
    ouncemtp/dataset.c
    ouncemtp/mtp.c
    ouncemtp/objdb.c
    ouncemtp/status.c
    ouncemtp/usb_transport.c
)

set_target_properties(gr2port_horizon_usb PROPERTIES
    C_STANDARD 11
    C_STANDARD_REQUIRED YES
    POSITION_INDEPENDENT_CODE YES
)

target_compile_definitions(gr2port_horizon_usb PRIVATE
    __SWITCH__
    __SWITCH2__
)

target_include_directories(gr2port_horizon_usb
    PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}"
    PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/ouncemtp"
            "${GR2PORT_LIBOUNCE_INCLUDE_DIR}"
)

