#include "diagnostics.h"

#include <stdatomic.h>

/* Independent monotonic Counter32 metrics. Wraparound is normal for SNMP. */
static _Atomic uint32_t imu_samples;
static _Atomic uint32_t i2c_errors;
static _Atomic uint32_t ble_notifications;

void diagnostics_imu_sample_ok(void)
{
    atomic_fetch_add_explicit(&imu_samples, 1, memory_order_relaxed);
}

void diagnostics_bmi160_i2c_error(void)
{
    atomic_fetch_add_explicit(&i2c_errors, 1, memory_order_relaxed);
}

void diagnostics_ble_notification_queued(void)
{
    atomic_fetch_add_explicit(&ble_notifications, 1, memory_order_relaxed);
}

uint32_t diagnostics_imu_samples(void)
{
    return atomic_load_explicit(&imu_samples, memory_order_relaxed);
}

uint32_t diagnostics_i2c_errors(void)
{
    return atomic_load_explicit(&i2c_errors, memory_order_relaxed);
}

uint32_t diagnostics_ble_notifications(void)
{
    return atomic_load_explicit(&ble_notifications, memory_order_relaxed);
}

void diagnostics_reset_statistics(void)
{
    atomic_store_explicit(&imu_samples, 0, memory_order_relaxed);
    atomic_store_explicit(&i2c_errors, 0, memory_order_relaxed);
    atomic_store_explicit(&ble_notifications, 0, memory_order_relaxed);
}
