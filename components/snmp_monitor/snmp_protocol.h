#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct {
    uint32_t uptime_centiseconds;
    uint32_t imu_samples;
    uint32_t i2c_errors;
    uint32_t ble_notifications;
    bool ble_connected;
    uint32_t imu_sampling_rate_hz;
} snmp_diagnostics_t;

/* Returns 0 for malformed packets or a mismatched community (no reply). */
size_t snmp_process_packet(const uint8_t *packet, size_t packet_len,
                           uint8_t *reply, size_t reply_capacity,
                           const char *community,
                           const snmp_diagnostics_t *diagnostics,
                           void (*reset_statistics)(void));
