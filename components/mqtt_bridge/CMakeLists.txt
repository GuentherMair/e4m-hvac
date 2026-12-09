include(${CMAKE_CURRENT_LIST_DIR}/../../cmake/e4m.cmake)
e4m_component(REQUIRES app_events e4m_json units outdoor sensors settings net
              PRIV_REQUIRES board mqtt esp_netif esp_wifi esp_timer esp_system
                            esp_app_format app_update esp_hw_support heap
                            freertos log)
