include(${CMAKE_CURRENT_LIST_DIR}/../e4x-modules/cmake/e4m.cmake)

# env `hwcheck` swaps in the bring-up diagnostic (tools/hwcheck/).
if(E4M_HWCHECK)
    idf_component_register(
        SRCS ${CMAKE_CURRENT_LIST_DIR}/../tools/hwcheck/hwcheck.cpp
        PRIV_REQUIRES board product sensors esp_driver_gpio esp_driver_i2c
                      esp_driver_rmt esp_system esp_hw_support heap log)
else()
    set(e4m_main_srcs main.cpp)
    if(E4M_SELFTEST)
        list(APPEND e4m_main_srcs selftest.cpp)
    endif()
    idf_component_register(
        SRCS ${e4m_main_srcs}
        PRIV_REQUIRES board app_events logbus settings ota system status_led
                      ui_button hvac sensors outdoor api product_api
                      product mqtt_bridge mqtt_link net auth
                      esp_timer esp_system esp_app_format app_update
                      esp_partition esp_hw_support esp_event spi_flash nvs_flash heap
                      freertos log)
    if(E4M_SELFTEST AND TARGET ${COMPONENT_LIB})
        target_compile_definitions(${COMPONENT_LIB} PRIVATE E4M_SELFTEST)
    endif()
    if(E4M_TEST_CRASH_AFTER_BOOT_MS AND TARGET ${COMPONENT_LIB})
        target_compile_definitions(${COMPONENT_LIB} PRIVATE
            E4M_TEST_CRASH_AFTER_BOOT_MS=${E4M_TEST_CRASH_AFTER_BOOT_MS})
    endif()
endif()
e4m_warnings()
