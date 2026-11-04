#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

/* The callback queries the original NimBLE connection state; no duplicate flag. */
esp_err_t snmp_monitor_start(bool (*ble_is_connected_callback)(void),
                             uint32_t nominal_imu_rate_hz);

#ifdef __cplusplus
}
#endif
