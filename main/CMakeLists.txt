idf_component_register(
    SRCS
        "main.cpp"
        "board/lcd_tools.cpp"
        "board/keyboard.cpp"
        "board/keypad.cpp"
        "board/launcher.cpp"
        "board/sentinel_leave.c"
        "board/sentinel_bus.c"
        "ui/ui_shell.cpp"
        "app/app_state.cpp"
        "app/settings.cpp"
        "mesh/mesh_proto.cpp"
        "mesh/mesh_sink.cpp"
        "ble/ble_transport.cpp"
        "local/local_transport.cpp"
    INCLUDE_DIRS
        "."
        "board"
        "ui"
        "app"
        "mesh"
        "ble"
        "local"
    # esp_driver_sdmmc: esp_hosted.h transitively includes driver/sdmmc_host.h
    # but esp_hosted doesn't propagate it, so we pull it in here.
    REQUIRES
        nvs_flash
        bt
        esp_hosted
        esp_wifi_remote
        esp_driver_sdmmc
        esp_timer
        m5_tab5_component
        m5_tab5_keyboard_component
        meshtastic_protos
        mt_node
        mt_radio
        mt_core
        esp_driver_gpio
        esp_hw_support
        esp_system
        esp_partition
        app_update
        esp_mm
        esp_rom
        hal
        riscv
        soc
)

# The way back to Sentinel ends in a core reset of the app's own (board/sentinel_leave.c).
target_link_libraries(${COMPONENT_LIB} INTERFACE "-Wl,--wrap=esp_restart_noos")
# The DMA bus is quiet before every restart, and tested at every start (board/sentinel_bus.c).
target_link_libraries(${COMPONENT_LIB} INTERFACE "-u sentinel_bus_quiet" "-Wl,--wrap=esp_reset_reason")
