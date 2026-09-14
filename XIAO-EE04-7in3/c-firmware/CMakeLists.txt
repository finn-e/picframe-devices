# CMakeLists.txt for ESP-IDF Project
cmake_minimum_required(VERSION 3.16)

set(EXTRA_COMPONENT_DIRS ${CMAKE_CURRENT_LIST_DIR}/../../c-common)

include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(picframe_xiao_ee04_7in3)
