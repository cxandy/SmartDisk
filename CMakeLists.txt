cmake_minimum_required(VERSION 3.16)
# Exact vendored dependencies; no implicit downloads or global SDK modifications.
set(ENV{IDF_COMPONENT_MANAGER} "0")
set(PROJECT_VER "1.10.0")
include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(wireless_tf_reader)
