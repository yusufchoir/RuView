/**
 * @file softap_provision.h
 * @brief Opt-in SoftAP WiFi provisioning portal for standalone ESP32-S3 nodes.
 */

#ifndef SOFTAP_PROVISION_H
#define SOFTAP_PROVISION_H

#include <stdbool.h>
#include "esp_err.h"

/**
 * Check if physical BOOT button (GPIO0) is held low continuously for 3 seconds
 * at startup so an operator can force re-entry into SoftAP WiFi setup.
 */
bool softap_provision_boot_button_held(void);

/**
 * Clear stored WiFi credentials ("ssid" and "password") from NVS "csi_cfg"
 * so the next boot enters SoftAP provisioning mode.
 */
esp_err_t softap_provision_clear_wifi_nvs(void);

/**
 * Start a lightweight background task that monitors GPIO0 while running in
 * normal STA mode: holding BOOT for 3 seconds clears WiFi NVS and restarts.
 */
void softap_provision_start_reset_monitor(void);

/**
 * Start Open SoftAP (RuView-Setup-XXXX, 192.168.4.1), Captive Portal DNS,
 * and authenticated HTTP setup portal on port 80. Blocks until WiFi settings
 * are saved to NVS and restarts the chip.
 */
void softap_provision_run_blocking(void);

#endif /* SOFTAP_PROVISION_H */
