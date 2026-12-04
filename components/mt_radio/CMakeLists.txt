# On-board LoRa driver: RadioLib (MIT, third_party/RadioLib) with only the SX126x and LR2021 modules built.
set(RL ${CMAKE_CURRENT_LIST_DIR}/../../third_party/RadioLib/src)
set(RL_SRCS
    ${RL}/Hal.cpp
    ${RL}/Module.cpp
    ${RL}/protocols/PhysicalLayer/PhysicalLayer.cpp
    ${RL}/modules/LR11x0/LR_common.cpp   # base class (LRxxxx) of the LR2021
    ${RL}/hal/ESP-IDF/EspHal.cpp)
file(GLOB RL_UTILS ${RL}/utils/*.cpp)
file(GLOB RL_SX126X ${RL}/modules/SX126x/*.cpp)
file(GLOB RL_LR2021 ${RL}/modules/LR2021/*.cpp)

idf_component_register(
    SRCS "src/mt_radio.cpp" ${RL_SRCS} ${RL_UTILS} ${RL_SX126X} ${RL_LR2021}
    INCLUDE_DIRS "include"
    PRIV_INCLUDE_DIRS ${RL} ${RL}/hal/ESP-IDF
    REQUIRES mt_core
    PRIV_REQUIRES esp_driver_gpio esp_driver_spi esp_driver_ledc esp_timer esp_rom freertos log)

# RadioLib's own files are third-party: no warnings from them.
set_source_files_properties(${RL_SRCS} ${RL_UTILS} ${RL_SX126X} ${RL_LR2021} PROPERTIES COMPILE_OPTIONS "-w")

# Everything except the SX126x and LR2021 drivers is excluded (LR11X0 is the sibling family; only its shared base is used).
foreach(x ADSB AFSK APRS AX25 BELL CC1101 DIRECT_RECEIVE FSK4 HELLSCHREIBER LORAWAN LR11X0 MORSE NRF24 PAGER RF69 RFM2X
          RTTY SI443X SSTV SX1231 SX127X SX128X)
    target_compile_definitions(${COMPONENT_LIB} PRIVATE RADIOLIB_EXCLUDE_${x}=1)
endforeach()
