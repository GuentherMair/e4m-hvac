include(${CMAKE_CURRENT_LIST_DIR}/../../cmake/e4m.cmake)
e4m_component(REQUIRES app_events e4m_json units
              PRIV_REQUIRES esp_hw_support log nvs_flash)
