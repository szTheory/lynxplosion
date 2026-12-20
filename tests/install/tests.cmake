# Installed-package consumers. Each case builds and installs into its own
# owned scratch directory, so the cases stay independent and can run in
# parallel. The consumer itself is portable C17; the driver is POSIX.
if(WIN32)
  return()
endif()

lynx_add_test(NAME install.consumer
  COMMAND ${CMAKE_COMMAND}
    "-DSOURCE_DIR=${PROJECT_SOURCE_DIR}"
    "-DBUILD_DIR=${PROJECT_BINARY_DIR}"
    "-DWORK=${LYNX_SCRATCH_DIR}/install/consumer"
    -DMODE=consumer
    -P ${CMAKE_CURRENT_LIST_DIR}/install_driver.cmake
  LABELS install TIMEOUT 300)

lynx_add_test(NAME install.consumer.version_refusal
  COMMAND ${CMAKE_COMMAND}
    "-DSOURCE_DIR=${PROJECT_SOURCE_DIR}"
    "-DBUILD_DIR=${PROJECT_BINARY_DIR}"
    "-DWORK=${LYNX_SCRATCH_DIR}/install/version_refusal"
    -DMODE=version_refusal
    -P ${CMAKE_CURRENT_LIST_DIR}/install_driver.cmake
  LABELS install TIMEOUT 300)
