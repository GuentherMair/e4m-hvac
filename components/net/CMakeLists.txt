include(${CMAKE_CURRENT_LIST_DIR}/../../cmake/e4m.cmake)
e4m_component(REQUIRES app_events settings
              PRIV_REQUIRES board mdns nvs_flash esp_wifi esp_netif esp_event esp_timer
                            esp_hw_support lwip freertos log)

# Wi-Fi power save: MIN_MODEM unless the build sets -DE4M_WIFI_PS_NONE=ON.
if(TARGET ${COMPONENT_LIB} AND E4M_WIFI_PS_NONE)
    target_compile_definitions(${COMPONENT_LIB} PRIVATE E4M_WIFI_PS_NONE)
endif()
