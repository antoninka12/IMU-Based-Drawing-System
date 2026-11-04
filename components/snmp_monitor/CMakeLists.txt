idf_component_register(
    SRCS "snmp_monitor.c" "snmp_protocol.c"
    INCLUDE_DIRS "include"
    PRIV_REQUIRES diagnostics esp_wifi esp_event esp_netif lwip esp_timer
)
