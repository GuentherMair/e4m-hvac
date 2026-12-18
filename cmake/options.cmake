# Build options of this firmware: -DE4M_SENSOR=bme688|env4, -DE4M_BSEC2=ON.
set(E4M_PROJECT ${CMAKE_CURRENT_LIST_DIR}/..)

function(e4m_build_options)
    if(NOT E4M_SENSOR MATCHES "^(bme688|env4)$")
        message(FATAL_ERROR
                "E4M_SENSOR must be bme688 or env4 (got '${E4M_SENSOR}')")
    endif()
    if(NOT PYTHON)
        set(PYTHON python3)
    endif()

    if(E4M_SENSOR STREQUAL "bme688")
        idf_build_set_property(COMPILE_OPTIONS "-DE4M_SENSOR_BME688" APPEND)
        execute_process(COMMAND ${PYTHON} ${E4M_PROJECT}/tools/fetch_bme68x.py
                        RESULT_VARIABLE rc)
        if(rc)
            message(FATAL_ERROR "tools/fetch_bme68x.py failed")
        endif()
    else()
        idf_build_set_property(COMPILE_OPTIONS "-DE4M_SENSOR_ENV4" APPEND)
    endif()

    if(E4M_BSEC2)
        idf_build_set_property(COMPILE_OPTIONS "-DE4M_BSEC2" APPEND)
        execute_process(COMMAND ${PYTHON} ${E4M_PROJECT}/tools/fetch_bsec2.py
                        RESULT_VARIABLE rc)
        if(rc)
            message(FATAL_ERROR "tools/fetch_bsec2.py failed")
        endif()
    endif()
endfunction()
