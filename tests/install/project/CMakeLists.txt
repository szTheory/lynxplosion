# An out-of-tree project that consumes the installed package. It resolves the
# package only through CMAKE_PREFIX_PATH (set by install_driver.cmake to the
# temporary prefix), never from the build tree.
cmake_minimum_required(VERSION 3.25)
project(lynx_install_consumer LANGUAGES C)

set(CMAKE_C_STANDARD 17)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)

find_package(Lynxplosion 0.2 CONFIG REQUIRED)

add_executable(consumer "${CMAKE_CURRENT_LIST_DIR}/../consumer.c")
target_link_libraries(consumer PRIVATE Lynxplosion::lynx_core)
if(NOT MSVC)
  target_compile_options(consumer PRIVATE
    -Wall -Wextra -Wpedantic -Wconversion -Wshadow -Werror)
endif()
