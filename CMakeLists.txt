# Sticky Vault - ESP-IDF project for the Seeed Studio reTerminal Sticky.
cmake_minimum_required(VERSION 3.16)

# components/        our own components (board, vault, totp, ble, ui)
# components/drivers vendored chip drivers from Seeed's official repo (MIT)
set(EXTRA_COMPONENT_DIRS "${CMAKE_CURRENT_LIST_DIR}/components/drivers")

# Firmware version comes from the VERSION file (one line, e.g. 0.1.0).
file(STRINGS "${CMAKE_CURRENT_LIST_DIR}/VERSION" STICKY_VAULT_VERSION LIMIT_COUNT 1)
set(PROJECT_VER "${STICKY_VAULT_VERSION}")

include($ENV{IDF_PATH}/tools/cmake/project.cmake)
# A new VERSION is noticed without a clean build.
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${CMAKE_CURRENT_LIST_DIR}/VERSION")
project(sticky_vault)
