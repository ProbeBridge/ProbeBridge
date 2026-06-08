idf_component_register(
    SRCS
        "main.c"
        "usb_descriptors.c"
        "hbprobe_dap.c"
        "hbprobe_swo.c"
        "cmsis_dap/DAP.c"
        "cmsis_dap/SW_DP.c"
        "cmsis_dap/DAP_vendor_stub.c"
    INCLUDE_DIRS "." "cmsis_dap"
)
