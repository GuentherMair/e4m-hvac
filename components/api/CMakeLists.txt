include(${CMAKE_CURRENT_LIST_DIR}/../../cmake/e4m.cmake)
e4m_component(REQUIRES app_events e4m_json auth settings ota system units net
                       sensors hvac
              PRIV_REQUIRES board esp_http_server esp_netif esp_timer esp_system
                            esp_app_format app_update lwip heap freertos log)

# The web UI as one blob (tools/build_web.py --pack-cpp), rebuilt whenever
# web/ or the UI language (custom_ui_lang in platformio.ini) changes.
if(NOT CMAKE_BUILD_EARLY_EXPANSION AND TARGET ${COMPONENT_LIB})
    e4m_embed_web(${COMPONENT_LIB})
endif()
