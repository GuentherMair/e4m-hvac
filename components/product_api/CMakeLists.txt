include(${CMAKE_CURRENT_LIST_DIR}/../../e4x-modules/cmake/e4m.cmake)
e4m_component(REQUIRES api app_events e4m_json product settings units
              PRIV_REQUIRES hvac)
