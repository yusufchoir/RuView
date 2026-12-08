/**
 * @file mini_dashboard.h
 * @brief Standalone read-only mini web dashboard for ESP32-S3 CSI Node.
 *
 * Registers two read-only endpoints on the existing OTA HTTP server (port 8032):
 *   GET /           — Self-contained offline HTML/CSS/JS dashboard
 *   GET /api/vitals — Live JSON snapshot from edge_processing
 */

#ifndef MINI_DASHBOARD_H
#define MINI_DASHBOARD_H

#include "esp_err.h"
#include "esp_http_server.h"

/**
 * Register the standalone mini web dashboard endpoints on the given HTTP server.
 *
 * @param server  HTTP server handle (from ota_update_init_ex).
 * @return ESP_OK on success, ESP_ERR_INVALID_ARG if server is NULL, or httpd error.
 */
esp_err_t mini_dashboard_register(httpd_handle_t server);

#endif /* MINI_DASHBOARD_H */
