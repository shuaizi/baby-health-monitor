cmake_minimum_required(VERSION 3.22)

# Select the profile before ESP-IDF loads and rewrites the local sdkconfig.
include(cmake/transport.cmake)
include($ENV{IDF_PATH}/tools/cmake/project.cmake)
# "Trim" the build. Include the minimal set of components, main, and anything it depends on.
idf_build_set_property(MINIMAL_BUILD ON)
project(esp-base)
