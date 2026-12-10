# Minimal device that checks its release feed and installs a newer official build.
#
# IDF names a component after its directory. This repository's directory may be
# called nv-update (the GitHub name), so link it into the build as nv_update.
# In your own project, either do the same, clone it as components/nv_update, or
# depend on it through the IDF Component Manager.
cmake_minimum_required(VERSION 3.16)
get_filename_component(_nvu "${CMAKE_CURRENT_LIST_DIR}/../.." ABSOLUTE)
set(_links "${CMAKE_BINARY_DIR}/nvu_components")
file(MAKE_DIRECTORY "${_links}")
if(NOT EXISTS "${_links}/nv_update")
    file(CREATE_LINK "${_nvu}" "${_links}/nv_update" SYMBOLIC)
endif()
set(EXTRA_COMPONENT_DIRS "${_links}")
include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(nv_update_basic)
