# Asks for a version the package must not satisfy. The configure is expected
# to fail; install_driver.cmake requires a non-zero result that names the
# version as unsuitable or missing.
cmake_minimum_required(VERSION 3.25)
project(lynx_install_version_probe LANGUAGES C)

set(CMAKE_C_STANDARD 17)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)

find_package(Lynxplosion 99.0 CONFIG REQUIRED)
