# For more information about build system see
# https://docs.espressif.com/projects/esp-idf/en/latest/api-guides/build-system.html
# The following five lines of boilerplate have to be in your project's
# CMakeLists in this exact order for cmake to work correctly
cmake_minimum_required(VERSION 3.5)
set(PROJECT_VER "23.1.9")

include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(ok_board)

# esp_audio_codec 2.5.0 adds an unquoted raw -L flag which fails in Windows
# workspaces containing spaces. Imported prebuilt targets already carry absolute
# library paths; drop only that redundant flag without modifying vendor sources.
foreach(_prop LINK_LIBRARIES INTERFACE_LINK_LIBRARIES)
    get_target_property(_codec_links __idf_espressif__esp_audio_codec ${_prop})
    if(_codec_links)
        list(FILTER _codec_links EXCLUDE REGEX "^-L ")
        list(FILTER _codec_links EXCLUDE REGEX "^\\$<LINK_ONLY:-L ")
        set_property(TARGET __idf_espressif__esp_audio_codec PROPERTY ${_prop} "${_codec_links}")
    endif()
endforeach()
