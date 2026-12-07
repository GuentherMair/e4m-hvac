include(${CMAKE_CURRENT_LIST_DIR}/../../cmake/e4m.cmake)
e4m_component(REQUIRES app_events cn105 units
              PRIV_REQUIRES board esp_driver_gpio esp_driver_uart esp_timer log)
