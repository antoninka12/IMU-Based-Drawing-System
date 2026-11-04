#pragma once

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

void diagnostics_imu_sample_ok(void);
void diagnostics_bmi160_i2c_error(void);
void diagnostics_ble_notification_queued(void);

uint32_t diagnostics_imu_samples(void);
uint32_t diagnostics_i2c_errors(void);
uint32_t diagnostics_ble_notifications(void);
void diagnostics_reset_statistics(void);

#ifdef __cplusplus
}
#endif
