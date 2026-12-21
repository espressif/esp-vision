set(IDF_TARGET esp32p4)

set(SDKCONFIG_DEFAULTS
    boards/sdkconfig.base
    boards/EQUES_EQ5M/sdkconfig.eques_eq5m
    boards/EQUES_EQ5M/sdkconfig.defaults.board
    boards/EQUES_EQ5M/sdkconfig.board
)

# Keep the first bring-up independent of optional MicroPython submodules.
set(MICROPY_PY_BTREE OFF)
