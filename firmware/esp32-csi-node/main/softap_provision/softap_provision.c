/**
 * @file softap_provision.c
 * @brief Opt-in SoftAP WiFi provisioning portal for standalone ESP32-S3 nodes.
 *
 * Activated ONLY when NVS has no provisioned WiFi SSID or when BOOT (GPIO0) is
 * held low for 3 seconds at startup. Once valid WiFi credentials are saved to
 * NVS ("csi_cfg"), the chip restarts into normal WIFI_MODE_STA with SoftAP off.
 */

#include "softap_provision/softap_provision.h"
#include "softap_provision/softap_provision_rules.h"

#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "driver/gpio.h"
#include "esp_event.h"
#include "esp_http_server.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "esp_netif.h"
#include "esp_random.h"
#include "esp_system.h"
#include "esp_wifi.h"
#include "lwip/sockets.h"
#include "nvs.h"
#include "nvs_flash.h"
#include "sdkconfig.h"

static const char *TAG = "softap_prov";

#define SOFTAP_BOOT_GPIO        GPIO_NUM_0
#define SOFTAP_BOOT_HOLD_MS     3000
#define SOFTAP_BOOT_POLL_MS     50
#define SOFTAP_SCAN_MAX_APS     16
#define SOFTAP_COOKIE_NAME      "rv_setup"

/* Static buffers kept off the httpd / DNS task stacks. */
static char                 s_session_token[33];
static char                 s_ap_ssid[33];
static char                 s_req_buf[512];
static char                 s_cookie_hdr[256];
static char                 s_resp_buf[2048];
static wifi_ap_record_t     s_ap_records[SOFTAP_SCAN_MAX_APS];
static softap_scan_entry_t  s_scan_entries[SOFTAP_SCAN_MAX_APS];

static const char SOFTAP_PORTAL_HTML[] =
"<!DOCTYPE html><html lang=\"id\"><head><meta charset=\"utf-8\">"
"<meta name=\"viewport\" content=\"width=device-width,initial-scale=1\">"
"<title>RuView WiFi Setup</title><style>"
":root{--bg:#0b1117;--card:#131c24;--bd:#22303c;--txt:#e6edf3;--mut:#8b9bb0;--ok:#2ea043;--bad:#f85149;--acc:#38bdf8}"
"*{box-sizing:border-box}body{margin:0;padding:16px;font-family:system-ui,-apple-system,sans-serif;background:var(--bg);color:var(--txt);line-height:1.4}"
".wrap{max-width:460px;margin:0 auto}.card{background:var(--card);border:1px solid var(--bd);border-radius:12px;padding:16px;margin-bottom:12px}"
"h1{font-size:1.15rem;margin:0 0 4px}.sub{font-size:.82rem;color:var(--mut);margin-bottom:12px}"
"label{display:block;font-size:.8rem;color:var(--mut);margin:10px 0 4px}"
"input{width:100%;padding:10px;border-radius:8px;border:1px solid var(--bd);background:#090e13;color:var(--txt);font-size:.95rem}"
"button{width:100%;margin-top:12px;padding:10px 12px;border:0;border-radius:8px;background:var(--acc);color:#041018;font-weight:700;font-size:.95rem;cursor:pointer}"
"button.sec{background:#1e293b;color:var(--txt);border:1px solid var(--bd)}"
".msg{margin-top:10px;padding:8px 10px;border-radius:8px;font-size:.85rem;display:none}"
".msg.ok{display:block;background:rgba(46,160,67,.2);color:#56d364;border:1px solid var(--ok)}"
".msg.bad{display:block;background:rgba(248,81,73,.2);color:#ff7b72;border:1px solid var(--bad)}"
".aps{margin-top:10px;max-height:210px;overflow:auto;border:1px solid var(--bd);border-radius:8px}"
".ap{display:flex;justify-content:space-between;align-items:center;padding:8px 10px;border-bottom:1px solid rgba(255,255,255,.06);cursor:pointer;font-size:.88rem}"
".ap:last-child{border-bottom:0}.ap:hover{background:#18242f}.ap span{color:var(--mut);font-size:.78rem}"
".hide{display:none}"
"</style></head><body><div class=\"wrap\">"
"<div class=\"card\"><h1>RuView ESP32-S3 WiFi Setup</h1>"
"<div class=\"sub\">Hubungkan node ke jaringan WiFi 2.4 GHz setempat.</div>"
"<div id=\"loginBox\">"
"<label for=\"admPass\">Password Admin Portal</label>"
"<input id=\"admPass\" type=\"password\" placeholder=\"Masukkan password portal\" autocomplete=\"current-password\">"
"<button id=\"loginBtn\" type=\"button\">Masuk</button>"
"<div class=\"msg\" id=\"loginMsg\"></div>"
"</div>"
"<div id=\"setupBox\" class=\"hide\">"
"<button id=\"scanBtn\" class=\"sec\" type=\"button\">Pindai WiFi 2.4 GHz Sekitar</button>"
"<div id=\"apList\" class=\"aps hide\"></div>"
"<label for=\"ssid\">Nama WiFi (SSID 2.4 GHz)</label>"
"<input id=\"ssid\" type=\"text\" maxlength=\"32\" placeholder=\"Pilih dari daftar atau ketik SSID\">"
"<label for=\"wifiPass\">Password WiFi (kosongkan jika Open)</label>"
"<input id=\"wifiPass\" type=\"password\" maxlength=\"63\" placeholder=\"Password WiFi\">"
"<label for=\"targetIp\">Target IP Server RuView (opsional, untuk Mini Dashboard biarkan kosong)</label>"
"<input id=\"targetIp\" type=\"text\" maxlength=\"15\" placeholder=\"mis. 192.168.1.20\">"
"<button id=\"saveBtn\" type=\"button\">Simpan &amp; Hubungkan</button>"
"<div class=\"msg\" id=\"saveMsg\"></div>"
"</div></div>"
"<div class=\"sub\">Setelah tersimpan, ESP32-S3 akan restart dan mematikan AP ini. "
"Tahan tombol BOOT 3 detik saat menyala jika ingin kembali ke portal setup.</div>"
"</div><script>"
"(function(){var el=function(id){return document.getElementById(id);};"
"function showMsg(id,txt,ok){var m=el(id);m.textContent=txt;m.className='msg '+(ok?'ok':'bad');}"
"function enc(obj){return Object.keys(obj).map(function(k){return encodeURIComponent(k)+'='+encodeURIComponent(obj[k]);}).join('&');}"
"function doScan(){var b=el('scanBtn');b.disabled=true;b.textContent='Memindai...';"
"fetch('/api/scan',{cache:'no-store'}).then(function(r){if(r.status===401){throw new Error('auth');}return r.json();})"
".then(function(d){var box=el('apList');box.innerHTML='';"
"if(!d.aps||!d.aps.length){var emp=document.createElement('div');emp.className='ap';emp.textContent='Tidak ada AP 2.4 GHz ditemukan';box.appendChild(emp);}"
"else{d.aps.forEach(function(a){var row=document.createElement('div');row.className='ap';"
"var nm=document.createElement('strong');nm.textContent=a.ssid;"
"var inf=document.createElement('span');inf.textContent=(a.open?'Open':'WPA')+' • Ch '+a.channel+' • '+a.rssi+' dBm';"
"row.appendChild(nm);row.appendChild(inf);"
"row.onclick=function(){el('ssid').value=a.ssid;el('wifiPass').focus();};box.appendChild(row);});}"
"box.className='aps';}).catch(function(e){if(e.message==='auth'){el('setupBox').className='hide';el('loginBox').className='';}"
"else{showMsg('saveMsg','Gagal scan WiFi.',false);}}).finally(function(){b.disabled=false;b.textContent='Pindai WiFi 2.4 GHz Sekitar';});}"
"el('loginBtn').onclick=function(){var p=el('admPass').value;"
"fetch('/api/login',{method:'POST',headers:{'Content-Type':'application/x-www-form-urlencoded'},body:enc({pass:p})})"
".then(function(r){if(!r.ok)throw new Error('bad');return r.json();})"
".then(function(){el('loginBox').className='hide';el('setupBox').className='';doScan();})"
".catch(function(){showMsg('loginMsg','Password portal salah.',false);});};"
"el('scanBtn').onclick=doScan;"
"el('saveBtn').onclick=function(){var s=el('ssid').value.trim(),p=el('wifiPass').value,t=el('targetIp').value.trim();"
"if(!s){showMsg('saveMsg','SSID wajib diisi.',false);return;}"
"el('saveBtn').disabled=true;"
"fetch('/api/save',{method:'POST',headers:{'Content-Type':'application/x-www-form-urlencoded'},body:enc({ssid:s,pass:p,target_ip:t})})"
".then(function(r){return r.json().then(function(j){return{ok:r.ok,j:j};});})"
".then(function(res){if(!res.ok){throw new Error((res.j&&res.j.error)||'invalid_input');}"
"showMsg('saveMsg','Tersimpan! ESP32-S3 restart dan menyambung ke WiFi...',true);})"
".catch(function(e){el('saveBtn').disabled=false;showMsg('saveMsg','Gagal menyimpan: '+e.message,false);});};"
"})();</script></body></html>";

bool softap_provision_boot_button_held(void)
{
    gpio_config_t io_conf = {
        .pin_bit_mask = (1ULL << SOFTAP_BOOT_GPIO),
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_ENABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    gpio_config(&io_conf);

    if (gpio_get_level(SOFTAP_BOOT_GPIO) != 0) {
        return false;
    }

    ESP_LOGI(TAG, "BOOT button pressed at startup — hold %d ms for SoftAP setup",
             SOFTAP_BOOT_HOLD_MS);
    for (int elapsed = 0; elapsed < SOFTAP_BOOT_HOLD_MS; elapsed += SOFTAP_BOOT_POLL_MS) {
        vTaskDelay(pdMS_TO_TICKS(SOFTAP_BOOT_POLL_MS));
        if (gpio_get_level(SOFTAP_BOOT_GPIO) != 0) {
            ESP_LOGI(TAG, "BOOT released early (%d ms) — continuing normal boot", elapsed);
            return false;
        }
    }

    ESP_LOGW(TAG, "BOOT held 3s — entering SoftAP WiFi provisioning mode");
    return true;
}

esp_err_t softap_provision_clear_wifi_nvs(void)
{
    nvs_handle_t nvs;
    esp_err_t err = nvs_open("csi_cfg", NVS_READWRITE, &nvs);
    if (err != ESP_OK) {
        return err;
    }

    esp_err_t e1 = nvs_erase_key(nvs, "ssid");
    if (e1 == ESP_ERR_NVS_NOT_FOUND) e1 = ESP_OK;

    esp_err_t e2 = nvs_erase_key(nvs, "password");
    if (e2 == ESP_ERR_NVS_NOT_FOUND) e2 = ESP_OK;

    esp_err_t ec = (e1 == ESP_OK && e2 == ESP_OK) ? nvs_commit(nvs) : ESP_FAIL;
    nvs_close(nvs);

    if (e1 != ESP_OK) return e1;
    if (e2 != ESP_OK) return e2;
    return ec;
}

static void softap_reset_monitor_task(void *arg)
{
    (void)arg;
    gpio_config_t io_conf = {
        .pin_bit_mask = (1ULL << SOFTAP_BOOT_GPIO),
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_ENABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    gpio_config(&io_conf);

    int held_ms = 0;
    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(100));
        if (gpio_get_level(SOFTAP_BOOT_GPIO) == 0) {
            held_ms += 100;
            if (held_ms >= SOFTAP_BOOT_HOLD_MS) {
                ESP_LOGW(TAG, "BOOT held 3s while running — clearing WiFi NVS and restarting into SoftAP setup");
                softap_provision_clear_wifi_nvs();
                vTaskDelay(pdMS_TO_TICKS(300));
                esp_restart();
            }
        } else {
            held_ms = 0;
        }
    }
}

void softap_provision_start_reset_monitor(void)
{
    xTaskCreate(softap_reset_monitor_task, "softap_rst_mon", 2560, NULL, 2, NULL);
}

#ifdef CONFIG_SOFTAP_PROVISION_CAPTIVE_DNS
static uint8_t s_dns_rx[256];
static uint8_t s_dns_tx[300];

static void captive_dns_task(void *arg)
{
    (void)arg;
    int sock = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (sock < 0) {
        ESP_LOGW(TAG, "Captive DNS socket failed");
        vTaskDelete(NULL);
        return;
    }

    struct sockaddr_in addr = {
        .sin_family = AF_INET,
        .sin_port = htons(53),
        .sin_addr.s_addr = htonl(INADDR_ANY),
    };
    if (bind(sock, (struct sockaddr *)&addr, sizeof(addr)) != 0) {
        ESP_LOGW(TAG, "Captive DNS bind :53 failed");
        close(sock);
        vTaskDelete(NULL);
        return;
    }

    ESP_LOGI(TAG, "Captive portal DNS responder active on UDP :53 -> 192.168.4.1");
    for (;;) {
        struct sockaddr_in src_addr;
        socklen_t src_len = sizeof(src_addr);
        int len = recvfrom(sock, s_dns_rx, sizeof(s_dns_rx), 0,
                           (struct sockaddr *)&src_addr, &src_len);
        if (len < 12) {
            continue;
        }

        /* Walk QNAME labels safely within received packet. */
        int pos = 12;
        while (pos < len) {
            uint8_t lab_len = s_dns_rx[pos];
            if (lab_len == 0) {
                pos++;
                break;
            }
            if (lab_len >= 0xC0) {
                pos = -1;
                break;
            }
            pos += 1 + (int)lab_len;
        }
        if (pos < 0 || (pos + 4) > len) {
            continue;
        }
        int q_end = pos + 4;
        if ((size_t)(q_end + 16) > sizeof(s_dns_tx)) {
            continue;
        }

        memcpy(s_dns_tx, s_dns_rx, (size_t)q_end);
        s_dns_tx[2] = 0x81; /* Standard query response, RD=1 */
        s_dns_tx[3] = 0x80; /* RA=1, RCODE=0 */
        s_dns_tx[4] = 0x00;
        s_dns_tx[5] = 0x01; /* QDCOUNT=1 */
        s_dns_tx[6] = 0x00;
        s_dns_tx[7] = 0x01; /* ANCOUNT=1 */
        s_dns_tx[8] = 0x00;
        s_dns_tx[9] = 0x00;
        s_dns_tx[10] = 0x00;
        s_dns_tx[11] = 0x00;

        /* Answer: pointer to QNAME (0xC00C), Type A, Class IN, TTL 60s, 192.168.4.1 */
        static const uint8_t ans[16] = {
            0xC0, 0x0C, 0x00, 0x01, 0x00, 0x01,
            0x00, 0x00, 0x00, 0x3C, 0x00, 0x04,
            192, 168, 4, 1
        };
        memcpy(s_dns_tx + q_end, ans, sizeof(ans));

        sendto(sock, s_dns_tx, (size_t)(q_end + 16), 0,
               (struct sockaddr *)&src_addr, src_len);
    }
}
#endif /* CONFIG_SOFTAP_PROVISION_CAPTIVE_DNS */

static bool softap_check_session(httpd_req_t *req)
{
    memset(s_cookie_hdr, 0, sizeof(s_cookie_hdr));
    if (httpd_req_get_hdr_value_str(req, "Cookie", s_cookie_hdr,
                                    sizeof(s_cookie_hdr)) != ESP_OK) {
        return false;
    }
    return softap_cookie_has_token(s_cookie_hdr, SOFTAP_COOKIE_NAME,
                                   s_session_token);
}

static int softap_read_body(httpd_req_t *req, char *buf, size_t buf_size)
{
    if (req->content_len <= 0 || (size_t)req->content_len >= buf_size) {
        return -1;
    }
    size_t received = 0;
    while (received < (size_t)req->content_len) {
        int r = httpd_req_recv(req, buf + received,
                               (size_t)req->content_len - received);
        if (r <= 0) {
            if (r == HTTPD_SOCK_ERR_TIMEOUT) {
                continue;
            }
            return -1;
        }
        received += (size_t)r;
    }
    buf[received] = '\0';
    return (int)received;
}

static esp_err_t softap_send_json(httpd_req_t *req, const char *status,
                                  const char *json, int len)
{
    if (status != NULL) {
        httpd_resp_set_status(req, status);
    }
    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    return httpd_resp_send(req, json, len);
}

static esp_err_t softap_index_handler(httpd_req_t *req)
{
    httpd_resp_set_type(req, "text/html; charset=utf-8");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    return httpd_resp_send(req, SOFTAP_PORTAL_HTML, HTTPD_RESP_USE_STRLEN);
}

static esp_err_t softap_login_handler(httpd_req_t *req)
{
    int body_len = softap_read_body(req, s_req_buf, sizeof(s_req_buf));
    if (body_len < 0) {
        return softap_send_json(req, "400 Bad Request",
                                "{\"error\":\"invalid_body\"}",
                                HTTPD_RESP_USE_STRLEN);
    }

    char pass[65];
    if (!softap_form_get_field(s_req_buf, (size_t)body_len, "pass",
                               pass, sizeof(pass))) {
        return softap_send_json(req, "400 Bad Request",
                                "{\"error\":\"missing_password\"}",
                                HTTPD_RESP_USE_STRLEN);
    }

    if (!softap_consttime_eq(pass, CONFIG_SOFTAP_PROVISION_ADMIN_PASS)) {
        memset(pass, 0, sizeof(pass));
        return softap_send_json(req, "401 Unauthorized",
                                "{\"error\":\"invalid_password\"}",
                                HTTPD_RESP_USE_STRLEN);
    }
    memset(pass, 0, sizeof(pass));

    char set_cookie[128];
    snprintf(set_cookie, sizeof(set_cookie),
             SOFTAP_COOKIE_NAME "=%s; Path=/; HttpOnly; SameSite=Strict",
             s_session_token);
    httpd_resp_set_hdr(req, "Set-Cookie", set_cookie);
    return softap_send_json(req, "200 OK", "{\"ok\":true}",
                            HTTPD_RESP_USE_STRLEN);
}

static esp_err_t softap_scan_handler(httpd_req_t *req)
{
    if (!softap_check_session(req)) {
        return softap_send_json(req, "401 Unauthorized",
                                "{\"error\":\"unauthorized\"}",
                                HTTPD_RESP_USE_STRLEN);
    }

    wifi_scan_config_t scan_cfg = {
        .ssid = NULL,
        .bssid = NULL,
        .channel = 0,
        .show_hidden = false,
        .scan_type = WIFI_SCAN_TYPE_ACTIVE,
    };
    esp_err_t err = esp_wifi_scan_start(&scan_cfg, true);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "WiFi scan failed: %s", esp_err_to_name(err));
        return softap_send_json(req, "500 Internal Server Error",
                                "{\"error\":\"scan_failed\"}",
                                HTTPD_RESP_USE_STRLEN);
    }

    uint16_t ap_num = SOFTAP_SCAN_MAX_APS;
    memset(s_ap_records, 0, sizeof(s_ap_records));
    if (esp_wifi_scan_get_ap_records(&ap_num, s_ap_records) != ESP_OK) {
        ap_num = 0;
    }

    size_t valid_count = 0;
    for (uint16_t i = 0; i < ap_num && valid_count < SOFTAP_SCAN_MAX_APS; i++) {
        if (s_ap_records[i].ssid[0] == '\0') {
            continue;
        }
        memcpy(s_scan_entries[valid_count].ssid, s_ap_records[i].ssid, 32);
        s_scan_entries[valid_count].ssid[32] = '\0';
        s_scan_entries[valid_count].rssi = s_ap_records[i].rssi;
        s_scan_entries[valid_count].channel = s_ap_records[i].primary;
        s_scan_entries[valid_count].open = (s_ap_records[i].authmode == WIFI_AUTH_OPEN);
        valid_count++;
    }

    int json_len = softap_format_scan_json(s_resp_buf, sizeof(s_resp_buf),
                                           s_scan_entries, valid_count);
    if (json_len < 0) {
        return softap_send_json(req, "500 Internal Server Error",
                                "{\"error\":\"format_failed\"}",
                                HTTPD_RESP_USE_STRLEN);
    }
    return softap_send_json(req, "200 OK", s_resp_buf, json_len);
}

static esp_err_t softap_save_handler(httpd_req_t *req)
{
    if (!softap_check_session(req)) {
        return softap_send_json(req, "401 Unauthorized",
                                "{\"error\":\"unauthorized\"}",
                                HTTPD_RESP_USE_STRLEN);
    }

    int body_len = softap_read_body(req, s_req_buf, sizeof(s_req_buf));
    if (body_len < 0) {
        return softap_send_json(req, "400 Bad Request",
                                "{\"error\":\"invalid_body\"}",
                                HTTPD_RESP_USE_STRLEN);
    }

    char ssid[34] = {0};
    char pass[65] = {0};
    char target_ip[16] = {0};

    if (!softap_form_get_field(s_req_buf, (size_t)body_len, "ssid",
                               ssid, sizeof(ssid)) ||
        !softap_validate_ssid(ssid)) {
        memset(s_req_buf, 0, sizeof(s_req_buf));
        return softap_send_json(req, "400 Bad Request",
                                "{\"error\":\"invalid_ssid\"}",
                                HTTPD_RESP_USE_STRLEN);
    }

    if (!softap_form_get_field(s_req_buf, (size_t)body_len, "pass",
                               pass, sizeof(pass))) {
        pass[0] = '\0';
    }
    if (!softap_validate_password(pass)) {
        memset(pass, 0, sizeof(pass));
        memset(s_req_buf, 0, sizeof(s_req_buf));
        return softap_send_json(req, "400 Bad Request",
                                "{\"error\":\"invalid_password_length\"}",
                                HTTPD_RESP_USE_STRLEN);
    }

    if (!softap_form_get_field(s_req_buf, (size_t)body_len, "target_ip",
                               target_ip, sizeof(target_ip))) {
        target_ip[0] = '\0';
    }
    if (!softap_validate_private_ipv4(target_ip)) {
        memset(pass, 0, sizeof(pass));
        memset(s_req_buf, 0, sizeof(s_req_buf));
        return softap_send_json(req, "400 Bad Request",
                                "{\"error\":\"invalid_private_target_ip\"}",
                                HTTPD_RESP_USE_STRLEN);
    }

    memset(s_req_buf, 0, sizeof(s_req_buf));

    nvs_handle_t nvs;
    esp_err_t err = nvs_open("csi_cfg", NVS_READWRITE, &nvs);
    if (err != ESP_OK) {
        memset(pass, 0, sizeof(pass));
        return softap_send_json(req, "500 Internal Server Error",
                                "{\"error\":\"nvs_open_failed\"}",
                                HTTPD_RESP_USE_STRLEN);
    }

    err = nvs_set_str(nvs, "ssid", ssid);
    if (err == ESP_OK) {
        err = nvs_set_str(nvs, "password", pass);
    }
    memset(pass, 0, sizeof(pass));
    if (err == ESP_OK && target_ip[0] != '\0') {
        err = nvs_set_str(nvs, "target_ip", target_ip);
    }
    if (err == ESP_OK) {
        err = nvs_commit(nvs);
    }
    nvs_close(nvs);

    if (err != ESP_OK) {
        return softap_send_json(req, "500 Internal Server Error",
                                "{\"error\":\"nvs_commit_failed\"}",
                                HTTPD_RESP_USE_STRLEN);
    }

    ESP_LOGI(TAG, "WiFi provisioned via SoftAP (ssid=<configured>, password=***) — restarting");
    softap_send_json(req, "200 OK", "{\"ok\":true,\"restarting\":true}",
                     HTTPD_RESP_USE_STRLEN);

    vTaskDelay(pdMS_TO_TICKS(1200));
    esp_restart();
    return ESP_OK;
}

static esp_err_t softap_404_redirect(httpd_req_t *req, httpd_err_code_t err)
{
    (void)err;
    httpd_resp_set_status(req, "302 Found");
    httpd_resp_set_hdr(req, "Location", "http://192.168.4.1/");
    return httpd_resp_send(req, NULL, 0);
}

void softap_provision_run_blocking(void)
{
    uint8_t tok_raw[16];
    esp_fill_random(tok_raw, sizeof(tok_raw));
    for (size_t i = 0; i < sizeof(tok_raw); i++) {
        snprintf(s_session_token + (i * 2), 3, "%02x", tok_raw[i]);
    }
    s_session_token[32] = '\0';

    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());
    esp_netif_create_default_wifi_ap();
    esp_netif_create_default_wifi_sta();

    wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&cfg));

    uint8_t mac[6] = {0};
    esp_read_mac(mac, ESP_MAC_WIFI_SOFTAP);
    snprintf(s_ap_ssid, sizeof(s_ap_ssid), "%s-%02X%02X",
             CONFIG_SOFTAP_PROVISION_SSID_PREFIX, mac[4], mac[5]);

    wifi_config_t ap_cfg = {
        .ap = {
            .channel = 6,
            .max_connection = 2,
            .authmode = WIFI_AUTH_OPEN,
        },
    };
    strlcpy((char *)ap_cfg.ap.ssid, s_ap_ssid, sizeof(ap_cfg.ap.ssid));
    ap_cfg.ap.ssid_len = (uint8_t)strlen(s_ap_ssid);

    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_APSTA));
    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_AP, &ap_cfg));
    ESP_ERROR_CHECK(esp_wifi_start());

#ifdef CONFIG_SOFTAP_PROVISION_CAPTIVE_DNS
    xTaskCreate(captive_dns_task, "softap_dns", 3072, NULL, 3, NULL);
#endif

    httpd_config_t http_cfg = HTTPD_DEFAULT_CONFIG();
    http_cfg.server_port = 80;
    http_cfg.stack_size = 8192;
    http_cfg.max_uri_handlers = 8;
    http_cfg.lru_purge_enable = true;

    httpd_handle_t server = NULL;
    ESP_ERROR_CHECK(httpd_start(&server, &http_cfg));

    static const httpd_uri_t uri_index = {
        .uri = "/", .method = HTTP_GET, .handler = softap_index_handler
    };
    static const httpd_uri_t uri_login = {
        .uri = "/api/login", .method = HTTP_POST, .handler = softap_login_handler
    };
    static const httpd_uri_t uri_scan = {
        .uri = "/api/scan", .method = HTTP_GET, .handler = softap_scan_handler
    };
    static const httpd_uri_t uri_save = {
        .uri = "/api/save", .method = HTTP_POST, .handler = softap_save_handler
    };

    httpd_register_uri_handler(server, &uri_index);
    httpd_register_uri_handler(server, &uri_login);
    httpd_register_uri_handler(server, &uri_scan);
    httpd_register_uri_handler(server, &uri_save);
    httpd_register_err_handler(server, HTTPD_404_NOT_FOUND, softap_404_redirect);

    ESP_LOGI(TAG, "SoftAP provisioning active: SSID=%s (Open) IP=192.168.4.1 http://192.168.4.1/",
             s_ap_ssid);

    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(1000));
    }
}
