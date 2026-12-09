include(${CMAKE_CURRENT_LIST_DIR}/../../cmake/e4m.cmake)
e4m_component(REQUIRES app_events e4m_json units
              PRIV_REQUIRES board esp_http_client esp-tls esp_netif esp_timer
                            log)
