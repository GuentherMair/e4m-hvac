include(${CMAKE_CURRENT_LIST_DIR}/../../e4x-modules/cmake/e4m.cmake)

# Early expansion cannot see E4M_* options: requirements stay unconditional.
e4m_component(REQUIRES product app_events units
              PRIV_REQUIRES board log esp_driver_i2c esp_timer nvs_flash)

if(TARGET ${COMPONENT_LIB})
    if(E4M_SENSOR STREQUAL "bme688")
        set(bme68x_dir ${CMAKE_CURRENT_LIST_DIR}/../../vendor/bme68x)
        target_sources(${COMPONENT_LIB} PRIVATE ${bme68x_dir}/bme68x.c)
        target_include_directories(${COMPONENT_LIB} PRIVATE ${bme68x_dir})
    endif()
    if(E4M_BSEC2)
        set(bsec_dir ${CMAKE_CURRENT_LIST_DIR}/../../vendor/bsec2)
        target_include_directories(${COMPONENT_LIB} PRIVATE ${bsec_dir}/inc)
        target_link_libraries(${COMPONENT_LIB} PUBLIC
                              ${bsec_dir}/esp32s3/libalgobsec.a)

        # BSEC configuration blob (4-byte size + data) as a generated C
        # initialiser: PlatformIO does not run IDF's embed-file build rules.
        # Override: -DE4M_BSEC_CONFIG=<path under vendor/bsec2/config>.
        if(NOT E4M_BSEC_CONFIG)
            set(E4M_BSEC_CONFIG
                bme688/bme688_sel_33v_3s_4d/bsec_selectivity.config)
        endif()
        set(bsec_cfg ${bsec_dir}/config/${E4M_BSEC_CONFIG})
        if(NOT EXISTS ${bsec_cfg})
            message(FATAL_ERROR "BSEC config not found: ${bsec_cfg}")
        endif()
        file(READ ${bsec_cfg} bsec_hex HEX)
        string(REGEX REPLACE "([0-9a-f][0-9a-f])" "0x\\1," bsec_bytes
               "${bsec_hex}")
        set(bsec_inc ${CMAKE_CURRENT_BINARY_DIR}/gen/bsec_config_blob.inc)
        set(bsec_old "")
        if(EXISTS ${bsec_inc})
            file(READ ${bsec_inc} bsec_old)
        endif()
        if(NOT bsec_old STREQUAL "${bsec_bytes}\n")
            file(WRITE ${bsec_inc} "${bsec_bytes}\n")
        endif()
        set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
                     ${bsec_cfg})
        target_include_directories(${COMPONENT_LIB} PRIVATE
                                  ${CMAKE_CURRENT_BINARY_DIR}/gen)
    endif()
endif()
