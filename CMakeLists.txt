cmake_minimum_required(VERSION 3.16)

# E4M_VERSION_SUFFIX tells test builds apart from the product (OTA e2e).
set(PROJECT_VER "1.2.0${E4M_VERSION_SUFFIX}")
# The shared components: git submodule update --init
list(APPEND EXTRA_COMPONENT_DIRS
     ${CMAKE_CURRENT_LIST_DIR}/e4x-modules/components)
include($ENV{IDF_PATH}/tools/cmake/project.cmake)
include(${CMAKE_CURRENT_LIST_DIR}/cmake/options.cmake)
e4m_build_options()

# OTA accepts only images with the running project name: keep the old name, or
# deployed units refuse the update.
project(esp4mitsubishi)
