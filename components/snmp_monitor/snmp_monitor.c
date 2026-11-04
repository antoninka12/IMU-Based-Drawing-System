#include "snmp_monitor.h"
#include "snmp_protocol.h"
#include "diagnostics.h"

#include <string.h>
#include <errno.h>

#include "esp_event.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "lwip/sockets.h"
#include "sdkconfig.h"

#define SNMP_PORT 161
#define SNMP_BUFFER_SIZE 1500

static const char *TAG = "SNMP";
static bool (*connected_callback)(void);
static uint32_t sampling_rate_hz;

static void wifi_event_handler(void *arg, esp_event_base_t base,
                               int32_t id, void *data)
{
    (void)arg;
    if (base == WIFI_EVENT &&
        (id == WIFI_EVENT_STA_START || id == WIFI_EVENT_STA_DISCONNECTED)) {
        if (id == WIFI_EVENT_STA_DISCONNECTED)
            ESP_LOGW(TAG, "Wi-Fi disconnected; reconnecting");
        esp_err_t err = esp_wifi_connect();
        if (err != ESP_OK) ESP_LOGW(TAG, "Wi-Fi connect: %s", esp_err_to_name(err));
    } else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        const ip_event_got_ip_t *event = (const ip_event_got_ip_t *)data;
        ESP_LOGI(TAG, "Wi-Fi IP: " IPSTR "; SNMP v2c UDP/%d available",
                 IP2STR(&event->ip_info.ip), SNMP_PORT);
    }
}

static void snmp_task(void *argument)
{
    (void)argument;
    int sock = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (sock < 0) {
        ESP_LOGE(TAG, "UDP socket failed: errno=%d", errno);
        vTaskDelete(NULL);
        return;
    }
    struct sockaddr_in listen_address = {0};
    listen_address.sin_family = AF_INET;
    listen_address.sin_port = htons(SNMP_PORT);
    listen_address.sin_addr.s_addr = htonl(INADDR_ANY);
    if (bind(sock, (struct sockaddr *)&listen_address, sizeof(listen_address)) < 0) {
        ESP_LOGE(TAG, "UDP/161 bind failed: errno=%d", errno);
        close(sock);
        vTaskDelete(NULL);
        return;
    }

    uint8_t request[SNMP_BUFFER_SIZE];
    uint8_t response[SNMP_BUFFER_SIZE];
    while (true) {
        struct sockaddr_storage peer;
        socklen_t peer_length = sizeof(peer);
        int length = recvfrom(sock, request, sizeof(request), 0,
                              (struct sockaddr *)&peer, &peer_length);
        if (length <= 0) continue;

        /* Each packet gets a non-blocking atomic snapshot; never touches I2C. */
        snmp_diagnostics_t snapshot = {
            .uptime_centiseconds = (uint32_t)(esp_timer_get_time() / 10000),
            .imu_samples = diagnostics_imu_samples(),
            .i2c_errors = diagnostics_i2c_errors(),
            .ble_notifications = diagnostics_ble_notifications(),
            .ble_connected = connected_callback(),
            .imu_sampling_rate_hz = sampling_rate_hz,
        };
        size_t output = snmp_process_packet(request, (size_t)length,
                                            response, sizeof(response),
                                            CONFIG_SNMP_MONITOR_COMMUNITY,
                                            &snapshot,
                                            diagnostics_reset_statistics);
        if (output)
            sendto(sock, response, output, 0, (struct sockaddr *)&peer, peer_length);
    }
}

esp_err_t snmp_monitor_start(bool (*ble_is_connected_fn)(void),
                             uint32_t nominal_imu_rate_hz)
{
    if (!ble_is_connected_fn || nominal_imu_rate_hz == 0) return ESP_ERR_INVALID_ARG;
    if (CONFIG_SNMP_MONITOR_WIFI_SSID[0] == '\0') {
        ESP_LOGW(TAG, "Wi-Fi SSID not configured; BLE remains available (run configure_snmp.ps1)");
        return ESP_OK;
    }
    connected_callback = ble_is_connected_fn;
    sampling_rate_hz = nominal_imu_rate_hz;

    esp_err_t err = esp_netif_init();
    if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) return err;
    err = esp_event_loop_create_default();
    if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) return err;
    if (!esp_netif_create_default_wifi_sta()) return ESP_FAIL;

    wifi_init_config_t init = WIFI_INIT_CONFIG_DEFAULT();
    if ((err = esp_wifi_init(&init)) != ESP_OK) return err;
    if ((err = esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID,
                                          wifi_event_handler, NULL)) != ESP_OK) return err;
    if ((err = esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP,
                                          wifi_event_handler, NULL)) != ESP_OK) return err;
    wifi_config_t config = {0};
    /* Kconfig strings have the same bounds as the Wi-Fi driver fields. */
    if (strlen(CONFIG_SNMP_MONITOR_WIFI_SSID) > 32 ||
        strlen(CONFIG_SNMP_MONITOR_WIFI_PASSWORD) > 63) return ESP_ERR_INVALID_ARG;
    memcpy(config.sta.ssid, CONFIG_SNMP_MONITOR_WIFI_SSID,
           strlen(CONFIG_SNMP_MONITOR_WIFI_SSID));
    memcpy(config.sta.password, CONFIG_SNMP_MONITOR_WIFI_PASSWORD,
           strlen(CONFIG_SNMP_MONITOR_WIFI_PASSWORD));
    if ((err = esp_wifi_set_storage(WIFI_STORAGE_RAM)) != ESP_OK) return err;
    if ((err = esp_wifi_set_mode(WIFI_MODE_STA)) != ESP_OK) return err;
    if ((err = esp_wifi_set_config(WIFI_IF_STA, &config)) != ESP_OK) return err;
    if ((err = esp_wifi_start()) != ESP_OK) return err;

    /* BER response work buffers and bounded varbind arrays require >4 KiB. */
    if (xTaskCreate(snmp_task, "snmp_v2c", 10240, NULL, 4, NULL) != pdPASS)
        return ESP_ERR_NO_MEM;
    ESP_LOGI(TAG, "SNMP agent started in the background; Wi-Fi connection pending");
    return ESP_OK;
}
