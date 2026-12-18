include(${CMAKE_CURRENT_LIST_DIR}/../../e4x-modules/cmake/e4m.cmake)
e4m_component(REQUIRES product app_events e4m_json mqtt_link settings net units
                       outdoor sensors
              PRIV_REQUIRES log)
