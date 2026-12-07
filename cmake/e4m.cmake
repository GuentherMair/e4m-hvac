# Shared CMake helpers for the e4m components. Include from every component
# CMakeLists.txt; must stay safe in IDF's script-mode early expansion.
get_filename_component(E4M_ROOT "${CMAKE_CURRENT_LIST_DIR}/.." ABSOLUTE)

# Warnings-as-errors apply to our C++ only; vendored C is left alone.
macro(e4m_warnings)
    if(TARGET ${COMPONENT_LIB})
        get_target_property(_e4m_type ${COMPONENT_LIB} TYPE)
        if(NOT _e4m_type STREQUAL "INTERFACE_LIBRARY")
            target_compile_options(${COMPONENT_LIB} PRIVATE
                $<$<COMPILE_LANGUAGE:CXX>:-std=c++17>
                $<$<COMPILE_LANGUAGE:CXX>:-Wall>
                $<$<COMPILE_LANGUAGE:CXX>:-Wextra>
                $<$<COMPILE_LANGUAGE:CXX>:-Werror>)
        endif()
    endif()
endmacro()

# Registers core/*.cpp + src/*.cpp; public headers live in include/.
macro(e4m_component)
    cmake_parse_arguments(E4M "" "" "REQUIRES;PRIV_REQUIRES" ${ARGN})
    # Early expansion runs in script mode: no CONFIGURE_DEPENDS, no sources.
    if(CMAKE_SCRIPT_MODE_FILE)
        set(E4M_SRCS "")
    else()
        file(GLOB E4M_SRCS CONFIGURE_DEPENDS
            "${COMPONENT_DIR}/core/*.cpp" "${COMPONENT_DIR}/src/*.cpp")
    endif()
    idf_component_register(
        SRCS ${E4M_SRCS}
        INCLUDE_DIRS include
        PRIV_INCLUDE_DIRS core src
        REQUIRES ${E4M_REQUIRES}
        PRIV_REQUIRES ${E4M_PRIV_REQUIRES})
    e4m_warnings()
endmacro()

# Links the generated web blob (kWebBlob, kWebBlobSize, kWebLang) into <lib>.
# idf.py runs the rule below; PlatformIO never runs custom commands, so its
# pre-script tools/pio_web.py writes the same file first. The language is
# E4M_UI_LANG, else custom_ui_lang of platformio.ini, else en.
function(e4m_embed_web lib)
    idf_build_get_property(py PYTHON)
    if(NOT py)
        set(py python3)
    endif()
    set(out_dir ${E4M_ROOT}/build/web)
    set(blob_cpp ${out_dir}/web_blob.cpp)
    set(lang_args "")
    if(E4M_UI_LANG)
        set(lang_args --lang ${E4M_UI_LANG})
    endif()
    file(GLOB_RECURSE web_files CONFIGURE_DEPENDS
         ${E4M_ROOT}/web/src/* ${E4M_ROOT}/web/i18n/*)
    add_custom_command(
        OUTPUT ${blob_cpp}
        COMMAND ${py} ${E4M_ROOT}/tools/build_web.py ${lang_args}
                --ini ${E4M_ROOT}/platformio.ini --out ${out_dir}
                --pack ${out_dir}/web.bin --pack-cpp ${blob_cpp}
        DEPENDS ${web_files} ${E4M_ROOT}/tools/build_web.py
                ${E4M_ROOT}/platformio.ini
        COMMENT "Building the web UI"
        VERBATIM)
    target_sources(${lib} PRIVATE ${blob_cpp})
endfunction()

# Sensor selection and vendor fetch, called once from the root CMakeLists.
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
        execute_process(COMMAND ${PYTHON} ${E4M_ROOT}/tools/fetch_bme68x.py
                        RESULT_VARIABLE rc)
        if(rc)
            message(FATAL_ERROR "tools/fetch_bme68x.py failed")
        endif()
    else()
        idf_build_set_property(COMPILE_OPTIONS "-DE4M_SENSOR_ENV4" APPEND)
    endif()

    if(E4M_BSEC2)
        idf_build_set_property(COMPILE_OPTIONS "-DE4M_BSEC2" APPEND)
        execute_process(COMMAND ${PYTHON} ${E4M_ROOT}/tools/fetch_bsec2.py
                        RESULT_VARIABLE rc)
        if(rc)
            message(FATAL_ERROR "tools/fetch_bsec2.py failed")
        endif()
    endif()
endfunction()
