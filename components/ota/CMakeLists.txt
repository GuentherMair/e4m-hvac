include(${CMAKE_CURRENT_LIST_DIR}/../../cmake/e4m.cmake)
e4m_component(REQUIRES app_events
              PRIV_REQUIRES app_update esp_app_format esp_partition
                            esp_system esp_timer log)
