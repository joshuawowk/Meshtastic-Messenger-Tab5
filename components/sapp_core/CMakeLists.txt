idf_component_register(SRCS "sapp.c" "console.c" "settings.c" "crashlog.c" "sn_logring.c" "cmds_core.c" "auth.c" "sdcfg.c" "app_info.c" "sentinel_leave.c" "sentinel_bus.c"
                       INCLUDE_DIRS "include"
                       REQUIRES esp_system
                       PRIV_REQUIRES nvs_flash esp_partition spi_flash esp_driver_usb_serial_jtag esp_timer
                                     esp_app_format app_update heap esp_hw_support esp_rom riscv
                                     esp_mm hal soc)
# sentinel_bus.c arms the RTC watchdog: its functions have their own component in ESP-IDF 6.
if(IDF_VERSION_MAJOR GREATER_EQUAL 6)
    idf_component_optional_requires(PRIVATE esp_hal_wdt)
endif()

# Record the panic reason and PC in the RTC crash block before ESP-IDF's handler resets.
target_link_libraries(${COMPONENT_LIB} INTERFACE "-Wl,--wrap=esp_panic_handler")
# The way back to the launcher ends in a core reset of the app's own (sentinel_leave.c).
target_link_libraries(${COMPONENT_LIB} INTERFACE "-Wl,--wrap=esp_restart_noos")
# The DMA bus is quiet before every restart, and tested at every start (sentinel_bus.c). Nothing else needs to refer to
# its constructor.
target_link_libraries(${COMPONENT_LIB} INTERFACE "-u sentinel_bus_quiet" "-Wl,--wrap=esp_reset_reason")

# Sentinel app information (app_info.c): the asset defaults to "<project name>.bin" (a string
# literal is needed, so it is chosen here), and the linker must keep the struct although
# nothing refers to it.
idf_build_get_property(project_name PROJECT_NAME)
if("${CONFIG_SAPP_ASSET}" STREQUAL "")
    set(sapp_asset "${project_name}.bin")
else()
    set(sapp_asset "${CONFIG_SAPP_ASSET}")
endif()
target_compile_definitions(${COMPONENT_LIB} PRIVATE SAPP_ASSET_NAME="${sapp_asset}")
target_link_libraries(${COMPONENT_LIB} INTERFACE "-u sentinel_app_info")
