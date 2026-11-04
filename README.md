# IMU drawing device firmware

ESP32-WROOM-32 + BMI160 (I²C on GPIO21/22) + BLE NimBLE. The original BLE service,
characteristic and 15-column CSV consumed by the separate Qt application are unchanged.

## SNMP diagnostics

Optional Wi-Fi station + SNMP v2c UDP/161 for device diagnostics only. IMU samples
still travel over BLE to Qt. No SNMP requests perform I²C operations. The agent
uses a small bounded BER implementation and standard lwIP sockets, without the
ESP-IDF lwIP SNMP application (not first-class supported by ESP-IDF).

1. Use an ESP-IDF 5.5.x environment. On first setup run `idf.py set-target esp32`
   **before** setting credentials (set-target recreates `sdkconfig`). Then run
   `powershell -File ./configure_snmp.ps1` (or `pwsh -File ./configure_snmp.ps1`).
   Enter Wi-Fi SSID, password and v2c community (default `public`). This updates
   **only the git-ignored local `sdkconfig`**, never C source or a tracked file.
   Alternatively configure the three values in `idf.py menuconfig` under
   **SNMP diagnostics (local Wi-Fi)**. An empty SSID disables Wi-Fi/SNMP.
2. Run `idf.py reconfigure` and `idf.py build`. Flash:
   `idf.py -p COMx flash monitor` (replace `COMx`).
3. Read the Wi-Fi IP from the ESP32 serial log; connect the normal Qt app over
   BLE as before. Run the commands below or `./scripts/snmp_demo.ps1 -Ip 192.168.1.50`.

The OID root **1.3.6.1.3.9999.1** is locally chosen under the *experimental*
subtree, not a registered PEN; change `oid_root` in `snmp_protocol.c` when an
allocated namespace becomes available. The companion MIB is in `mib/`.

| Object | Numeric OID | Type / access |
| --- | --- | --- |
| deviceUptime | .1.3.6.1.3.9999.1.1.0 | TimeTicks / GET |
| imuSampleCount | .1.3.6.1.3.9999.1.2.0 | Counter32 / GET |
| i2cErrorCount | .1.3.6.1.3.9999.1.3.0 | Counter32 / GET |
| blePacketCount | .1.3.6.1.3.9999.1.4.0 | Counter32 / GET |
| bleConnected | .1.3.6.1.3.9999.1.5.0 | INTEGER (0/1) / GET |
| imuSamplingRateHz | .1.3.6.1.3.9999.1.6.0 | Gauge32 / GET |
| resetStatistics | .1.3.6.1.3.9999.1.7.0 | INTEGER / GET, SET 1 |

```powershell
# Replace 192.168.1.50 with the ESP32 IP; replace public if configured otherwise.
snmpget -v2c -c public -On 192.168.1.50 .1.3.6.1.3.9999.1.1.0 .1.3.6.1.3.9999.1.2.0 .1.3.6.1.3.9999.1.3.0 .1.3.6.1.3.9999.1.4.0 .1.3.6.1.3.9999.1.5.0 .1.3.6.1.3.9999.1.6.0
snmpwalk -v2c -c public -On 192.168.1.50 .1.3.6.1.3.9999.1
snmpset -v2c -c public -On 192.168.1.50 .1.3.6.1.3.9999.1.7.0 i 1
```

`imuSampleCount` increments only for successful `readCalibrated` calls;
`i2cErrorCount` for failures of the underlying BMI160 sample read (not scan
probes); `blePacketCount` for `ble_gatts_notify_custom` returning success
(accepted for transmission by NimBLE, **not** guaranteed delivered over RF).
`bleConnected` reads the existing connection flag. `imuSamplingRateHz` reports
the 50 Hz configured **target**, not measured loop frequency; timing can vary
due to logging, bus latency, Wi-Fi/BLE coexistence and FreeRTOS scheduling.
SET `resetStatistics=1` clears only those three counters, not BMI160/BLE state.

SNMP v2c community strings are cleartext: use **only a trusted local lab Wi-Fi**.
Wi-Fi and BLE share the ESP32 radio; the software coexistence option is enabled
in `sdkconfig.defaults`, but actual simultaneous RF performance must be checked
on hardware.
