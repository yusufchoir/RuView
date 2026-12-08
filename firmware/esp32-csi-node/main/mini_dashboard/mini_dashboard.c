/**
 * @file mini_dashboard.c
 * @brief Standalone read-only mini web dashboard served directly from ESP32-S3.
 *
 * Shares the existing port 8032 httpd instance without touching OTA, config,
 * or core CSI/DSP logic. All buffers live in static storage so the httpd task
 * stack is never burdened.
 */

#include "mini_dashboard/mini_dashboard.h"
#include "mini_dashboard/mini_dashboard_json.h"

#include <string.h>
#include "esp_app_desc.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "lwip/sockets.h"

#include "edge_processing.h"
#include "nvs_config.h"
#include "sdkconfig.h"

#ifdef CONFIG_SOFTAP_PROVISION_ENABLE
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_system.h"
#include "softap_provision/softap_provision.h"
#include "softap_provision/softap_provision_rules.h"
#endif

static const char *TAG = "mini_dashboard";

#define MINI_DASH_PHASE_POINTS 48
#define MINI_DASH_VAR_BINS     32

/* Static buffers kept off the httpd stack (RuView httpd stack safety rule). */
static float s_variances[MINI_DASH_VAR_BINS];
static char  s_json_buf[3072];
#ifdef CONFIG_SOFTAP_PROVISION_ENABLE
static char  s_reset_req_buf[128];
#endif

static const char MINI_DASH_HTML[] =
"<!DOCTYPE html><html lang=\"id\"><head><meta charset=\"utf-8\">"
"<meta name=\"viewport\" content=\"width=device-width,initial-scale=1\">"
"<title>RuView Mini Dashboard (ESP32-S3)</title><style>"
":root{--bg:#0b1117;--card:#131c24;--bd:#22303c;--txt:#e6edf3;--mut:#8b9bb0;"
"--ok:#2ea043;--warn:#d29922;--bad:#f85149;--acc:#38bdf8}"
"*{box-sizing:border-box}body{margin:0;padding:16px;font-family:system-ui,-apple-system,sans-serif;"
"background:var(--bg);color:var(--txt);line-height:1.4}"
".wrap{max-width:920px;margin:0 auto}.hdr{display:flex;flex-wrap:wrap;gap:10px;"
"align-items:center;justify-content:space-between;margin-bottom:14px}"
"h1{font-size:1.15rem;margin:0}.sub{font-size:.8rem;color:var(--mut)}"
".bar{display:flex;gap:8px;align-items:center}.pill{padding:4px 10px;border-radius:999px;"
"font-size:.75rem;font-weight:700;background:#1f2937;color:var(--mut)}"
".pill.ok{background:rgba(46,160,67,.2);color:#56d364}"
".pill.warn{background:rgba(210,153,34,.2);color:#e3b341}"
".pill.bad{background:rgba(248,81,73,.22);color:#ff7b72}"
"button{background:var(--card);color:var(--txt);border:1px solid var(--bd);border-radius:8px;"
"padding:6px 12px;font-size:.8rem;cursor:pointer}button:hover{border-color:var(--acc)}"
".grid{display:grid;grid-template-columns:repeat(auto-fit,minmax(240px,1fr));gap:12px;margin-bottom:12px}"
".card{background:var(--card);border:1px solid var(--bd);border-radius:12px;padding:14px}"
".lbl{font-size:.75rem;text-transform:uppercase;letter-spacing:.04em;color:var(--mut);margin-bottom:6px}"
".big{font-size:1.6rem;font-weight:700;margin:2px 0 8px}"
".kv{display:flex;justify-content:space-between;font-size:.86rem;padding:4px 0;border-top:1px solid rgba(255,255,255,.05)}"
".kv:first-of-type{border-top:0}.v{font-weight:600;font-variant-numeric:tabular-nums}"
".fall{display:none;margin-top:8px;padding:8px 10px;border-radius:8px;background:rgba(248,81,73,.2);"
"border:1px solid var(--bad);color:#ff7b72;font-weight:700;font-size:.85rem;text-align:center}"
".fall.on{display:block}.charts{display:grid;grid-template-columns:repeat(auto-fit,minmax(280px,1fr));gap:12px}"
"canvas{width:100%;height:160px;display:block;background:#090e13;border-radius:8px;border:1px solid var(--bd)}"
".note{margin-top:12px;font-size:.75rem;color:var(--mut)}"
".wbox{display:none;margin-bottom:12px;background:var(--card);border:1px solid var(--bd);border-radius:12px;padding:14px}"
".wbox.on{display:block}.wrow{display:flex;flex-wrap:wrap;gap:8px;margin-top:8px}"
".wrow input{flex:1;min-width:180px;padding:8px 10px;border-radius:8px;border:1px solid var(--bd);background:#090e13;color:var(--txt)}"
".btn-warn{border-color:var(--bad);color:#ff7b72}.wmsg{margin-top:8px;font-size:.82rem;color:var(--mut)}"
"</style></head><body><div class=\"wrap\">"
"<div class=\"hdr\"><div><h1>RuView Mini Dashboard (ESP32-S3)</h1>"
"<div class=\"sub\" id=\"meta\">Menghubungkan ke node...</div></div>"
"<div class=\"bar\"><span class=\"pill\" id=\"statusPill\">INIT</span>"
"<button id=\"toggleBtn\" type=\"button\">Pause</button>"
"<button id=\"wifiBtn\" type=\"button\">Ganti WiFi</button></div></div>"
"<div class=\"wbox\" id=\"wifiBox\"><div class=\"lbl\">Reset &amp; Scan Ulang WiFi</div>"
"<div class=\"sub\">Masukkan password admin portal untuk masuk kembali ke mode SoftAP (RuView-Setup-XXXX).</div>"
"<div class=\"wrow\"><input id=\"admPass\" type=\"password\" placeholder=\"Password portal (default: ruview123)\">"
"<button id=\"rstBtn\" class=\"btn-warn\" type=\"button\">Reset &amp; Scan WiFi Baru</button></div>"
"<div class=\"wmsg\" id=\"wifiMsg\"></div></div>"
"<div class=\"grid\">"
"<div class=\"card\"><div class=\"lbl\">Kehadiran (Presence)</div>"
"<div class=\"big\" id=\"presText\">--</div>"
"<div class=\"kv\"><span>Gerak (Motion)</span><span class=\"v\" id=\"motionVal\">--</span></div>"
"<div class=\"kv\"><span>Presence Score</span><span class=\"v\" id=\"scoreVal\">--</span></div>"
"<div class=\"kv\"><span>Motion Energy</span><span class=\"v\" id=\"energyVal\">--</span></div>"
"<div class=\"fall\" id=\"fallBanner\">JATUH TERDETEKSI (FALL ALERT)</div></div>"
"<div class=\"card\"><div class=\"lbl\">Estimasi Vital (Eksperimental / Non-Medis)</div>"
"<div class=\"kv\"><span>Breathing Rate</span><span class=\"v\" id=\"brVal\">--</span></div>"
"<div class=\"kv\"><span>Heart Rate</span><span class=\"v\" id=\"hrVal\">--</span></div>"
"<div class=\"kv\"><span>Slot Heuristik (n_persons)</span><span class=\"v\" id=\"npVal\">--</span></div></div>"
"<div class=\"card\"><div class=\"lbl\">Telemetri Node</div>"
"<div class=\"kv\"><span>Node ID / Tier</span><span class=\"v\" id=\"nodeVal\">--</span></div>"
"<div class=\"kv\"><span>RSSI</span><span class=\"v\" id=\"rssiVal\">--</span></div>"
"<div class=\"kv\"><span>CSI Rate</span><span class=\"v\" id=\"rateVal\">--</span></div>"
"<div class=\"kv\"><span>Uptime</span><span class=\"v\" id=\"upVal\">--</span></div></div>"
"</div>"
"<div class=\"charts\">"
"<div class=\"card\"><div class=\"lbl\">Gelombang Fase CSI (Terbaru)</div><canvas id=\"phaseCv\" width=\"420\" height=\"160\"></canvas></div>"
"<div class=\"card\"><div class=\"lbl\">Varians Subcarrier (32 Bin)</div><canvas id=\"varCv\" width=\"420\" height=\"160\"></canvas></div>"
"</div>"
"<div class=\"note\">Mode standalone langsung dari ESP32-S3 (port 8032, read-only). "
"Estimasi napas, detak jantung, dan jumlah slot bersifat heuristik eksperimental — bukan alat ukur medis.</div>"
"</div><script>"
"(function(){var paused=false,timer=null;"
"var el=function(id){return document.getElementById(id);};"
"el('toggleBtn').onclick=function(){paused=!paused;el('toggleBtn').textContent=paused?'Resume':'Pause';"
"if(!paused){poll();}else if(timer){clearTimeout(timer);timer=null;}};"
"el('wifiBtn').onclick=function(){el('wifiBox').classList.toggle('on');};"
"el('rstBtn').onclick=function(){var p=el('admPass').value,m=el('wifiMsg');"
"if(!p){m.textContent='Masukkan password portal.';m.style.color='#ff7b72';return;}"
"el('rstBtn').disabled=true;m.textContent='Mereset konfigurasi WiFi...';m.style.color='#8b9bb0';"
"fetch('/api/wifi/reset',{method:'POST',headers:{'Content-Type':'application/x-www-form-urlencoded'},"
"body:'pass='+encodeURIComponent(p)}).then(function(r){return r.json().then(function(j){return{st:r.status,ok:r.ok,j:j};});})"
".then(function(res){if(!res.ok){var msg=res.st===404?'Fitur SoftAP belum diaktifkan pada firmware ini.':(res.st===401?'Password portal salah.':'Gagal reset.');throw new Error(msg);}"
"m.textContent='WiFi direset! ESP32 restart — hubungkan HP ke SSID RuView-Setup-XXXX lalu buka http://192.168.4.1/';m.style.color='#56d364';})"
".catch(function(e){el('rstBtn').disabled=false;m.textContent=e.message;m.style.color='#ff7b72';});};"
"function fmtUp(ms){var s=Math.floor(ms/1000),m=Math.floor(s/60),h=Math.floor(m/60);"
"return h+'j '+(m%60)+'m '+(s%60)+'d';}"
"function drawLine(cv,arr){var c=cv.getContext('2d'),w=cv.width,h=cv.height;c.clearRect(0,0,w,h);"
"if(!arr||arr.length<2){return;}var mn=arr[0],mx=arr[0];"
"for(var i=1;i<arr.length;i++){if(arr[i]<mn)mn=arr[i];if(arr[i]>mx)mx=arr[i];}"
"var span=(mx-mn)<1e-4?1:(mx-mn);c.strokeStyle='#38bdf8';c.lineWidth=2;c.beginPath();"
"for(var i=0;i<arr.length;i++){var x=(i/(arr.length-1))*(w-12)+6;"
"var y=h-10-((arr[i]-mn)/span)*(h-20);if(i===0)c.moveTo(x,y);else c.lineTo(x,y);}c.stroke();}"
"function drawBars(cv,arr){var c=cv.getContext('2d'),w=cv.width,h=cv.height;c.clearRect(0,0,w,h);"
"if(!arr||!arr.length){return;}var mx=1e-4;for(var i=0;i<arr.length;i++){if(arr[i]>mx)mx=arr[i];}"
"var bw=(w-12)/arr.length;c.fillStyle='#56d364';"
"for(var i=0;i<arr.length;i++){var bh=(arr[i]/mx)*(h-18);"
"c.fillRect(6+i*bw,h-6-bh,Math.max(2,bw-2),bh);}}"
"function render(d){var pill=el('statusPill');"
"if(!d.ready){pill.textContent='KALIBRASI';pill.className='pill warn';}"
"else{pill.textContent='LIVE';pill.className='pill ok';}"
"el('meta').textContent='FW '+d.fw_version+' • Node #'+d.node_id+' • Tier '+d.edge_tier;"
"el('presText').textContent=d.ready?(d.presence?'ADA ORANG':'KOSONG'):'Menunggu CSI...';"
"el('presText').style.color=d.presence?'#56d364':'#8b9bb0';"
"el('motionVal').textContent=d.motion?'Aktif':'Tenang';"
"el('scoreVal').textContent=Number(d.presence_score).toFixed(3);"
"el('energyVal').textContent=Number(d.motion_energy).toFixed(4);"
"el('fallBanner').className=d.fall?'fall on':'fall';"
"el('brVal').textContent=Number(d.breathing_bpm).toFixed(1)+' BPM';"
"el('hrVal').textContent=Number(d.heart_rate_bpm).toFixed(1)+' BPM';"
"el('npVal').textContent=String(d.n_persons);"
"el('nodeVal').textContent='#'+d.node_id+' / Tier '+d.edge_tier;"
"el('rssiVal').textContent=d.rssi+' dBm';"
"el('rateVal').textContent=Number(d.sample_rate_hz).toFixed(1)+' Hz';"
"el('upVal').textContent=fmtUp(d.uptime_ms);"
"drawLine(el('phaseCv'),d.phase_history);drawBars(el('varCv'),d.subcarrier_variances);}"
"function poll(){if(paused){return;}var ctrl=typeof AbortController!=='undefined'?new AbortController():null;"
"var tid=ctrl?setTimeout(function(){ctrl.abort();},4000):null;"
"fetch('/api/vitals',{cache:'no-store',signal:ctrl?ctrl.signal:undefined})"
".then(function(r){if(tid)clearTimeout(tid);if(!r.ok)throw new Error('HTTP '+r.status);return r.json();})"
".then(function(d){render(d);if(!paused)timer=setTimeout(poll,1500);})"
".catch(function(){if(tid)clearTimeout(tid);var p=el('statusPill');p.textContent='TERPUTUS';p.className='pill bad';"
"if(!paused)timer=setTimeout(poll,2500);});}"
"poll();})();</script></body></html>";

static void mini_dash_set_nodelay(httpd_req_t *req)
{
    int sock = httpd_req_to_sockfd(req);
    if (sock >= 0) {
        int one = 1;
        setsockopt(sock, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
    }
}

static esp_err_t mini_dash_close_after(httpd_req_t *req, esp_err_t err)
{
    int sock = httpd_req_to_sockfd(req);
    if (sock >= 0) {
        httpd_sess_trigger_close(req->handle, sock);
    }
    return err;
}

static esp_err_t mini_dash_favicon_handler(httpd_req_t *req)
{
    mini_dash_set_nodelay(req);
    httpd_resp_set_status(req, "204 No Content");
    httpd_resp_set_hdr(req, "Connection", "close");
    return mini_dash_close_after(req, httpd_resp_send(req, NULL, 0));
}

static esp_err_t mini_dash_index_handler(httpd_req_t *req)
{
    mini_dash_set_nodelay(req);
    httpd_resp_set_type(req, "text/html; charset=utf-8");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    httpd_resp_set_hdr(req, "Connection", "close");
    return mini_dash_close_after(req, httpd_resp_send(req, MINI_DASH_HTML, HTTPD_RESP_USE_STRLEN));
}

static esp_err_t mini_dash_vitals_handler(httpd_req_t *req)
{
    mini_dash_set_nodelay(req);
    edge_vitals_pkt_t pkt;
    memset(&pkt, 0, sizeof(pkt));
    bool has_vitals = edge_get_vitals(&pkt);

    const float *phase_buf = NULL;
    uint16_t phase_len = 0;
    uint16_t phase_idx = 0;
    edge_get_phase_history(&phase_buf, &phase_len, &phase_idx);

    memset(s_variances, 0, sizeof(s_variances));
    edge_get_variances(s_variances, MINI_DASH_VAR_BINS);

    const esp_app_desc_t *app = esp_app_get_description();
    uint32_t uptime_ms = (uint32_t)(esp_timer_get_time() / 1000LL);

    mini_dashboard_snapshot_t snap = {
        .ready          = has_vitals,
        .node_id        = has_vitals ? pkt.node_id : g_nvs_config.node_id,
        .edge_tier      = g_nvs_config.edge_tier,
        .flags          = has_vitals ? pkt.flags : 0,
        .n_persons      = has_vitals ? pkt.n_persons : 0,
        .rssi           = has_vitals ? pkt.rssi : 0,
        .breathing_bpm  = has_vitals ? ((float)pkt.breathing_rate / 100.0f) : 0.0f,
        .heart_rate_bpm = has_vitals ? ((float)pkt.heartrate / 10000.0f) : 0.0f,
        .motion_energy  = has_vitals ? pkt.motion_energy : 0.0f,
        .presence_score = has_vitals ? pkt.presence_score : 0.0f,
        .sample_rate_hz = edge_get_sample_rate_hz(),
        .uptime_ms      = uptime_ms,
        .fw_version     = (app != NULL) ? app->version : "unknown",
        .phase_ring     = phase_buf,
        .phase_ring_cap = EDGE_PHASE_HISTORY_LEN,
        .phase_len      = phase_len,
        .phase_idx      = phase_idx,
        .phase_max_out  = MINI_DASH_PHASE_POINTS,
        .variances      = s_variances,
        .variance_count = MINI_DASH_VAR_BINS,
    };

    int json_len = mini_dashboard_format_vitals_json(s_json_buf, sizeof(s_json_buf), &snap);
    if (json_len < 0) {
        httpd_resp_set_status(req, "500 Internal Server Error");
        httpd_resp_set_type(req, "application/json");
        httpd_resp_set_hdr(req, "Cache-Control", "no-store");
        httpd_resp_set_hdr(req, "Connection", "close");
        return mini_dash_close_after(req,
            httpd_resp_send(req, "{\"error\":\"format_failed\"}", HTTPD_RESP_USE_STRLEN));
    }

    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    httpd_resp_set_hdr(req, "Connection", "close");
    return mini_dash_close_after(req, httpd_resp_send(req, s_json_buf, json_len));
}

#ifdef CONFIG_SOFTAP_PROVISION_ENABLE
static esp_err_t mini_dash_wifi_reset_handler(httpd_req_t *req)
{
    if (req->content_len <= 0 || (size_t)req->content_len >= sizeof(s_reset_req_buf)) {
        httpd_resp_set_status(req, "400 Bad Request");
        httpd_resp_set_type(req, "application/json");
        httpd_resp_set_hdr(req, "Cache-Control", "no-store");
        return httpd_resp_send(req, "{\"error\":\"invalid_body\"}", HTTPD_RESP_USE_STRLEN);
    }

    size_t received = 0;
    while (received < (size_t)req->content_len) {
        int r = httpd_req_recv(req, s_reset_req_buf + received,
                               (size_t)req->content_len - received);
        if (r <= 0) {
            if (r == HTTPD_SOCK_ERR_TIMEOUT) {
                continue;
            }
            memset(s_reset_req_buf, 0, sizeof(s_reset_req_buf));
            return ESP_FAIL;
        }
        received += (size_t)r;
    }
    s_reset_req_buf[received] = '\0';

    char pass[65] = {0};
    bool has_pass = softap_form_get_field(s_reset_req_buf, received, "pass",
                                          pass, sizeof(pass));
    memset(s_reset_req_buf, 0, sizeof(s_reset_req_buf));

    bool ok = has_pass && softap_consttime_eq(pass, CONFIG_SOFTAP_PROVISION_ADMIN_PASS);
    memset(pass, 0, sizeof(pass));

    if (!ok) {
        httpd_resp_set_status(req, "401 Unauthorized");
        httpd_resp_set_type(req, "application/json");
        httpd_resp_set_hdr(req, "Cache-Control", "no-store");
        return httpd_resp_send(req, "{\"error\":\"invalid_password\"}", HTTPD_RESP_USE_STRLEN);
    }

    if (softap_provision_clear_wifi_nvs() != ESP_OK) {
        httpd_resp_set_status(req, "500 Internal Server Error");
        httpd_resp_set_type(req, "application/json");
        httpd_resp_set_hdr(req, "Cache-Control", "no-store");
        return httpd_resp_send(req, "{\"error\":\"nvs_clear_failed\"}", HTTPD_RESP_USE_STRLEN);
    }

    ESP_LOGW(TAG, "WiFi reset requested from Mini Dashboard — restarting into SoftAP setup");
    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    httpd_resp_send(req, "{\"ok\":true,\"restarting\":true}", HTTPD_RESP_USE_STRLEN);

    vTaskDelay(pdMS_TO_TICKS(1000));
    esp_restart();
    return ESP_OK;
}
#endif

esp_err_t mini_dashboard_register(httpd_handle_t server)
{
    if (server == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    httpd_uri_t index_uri = {
        .uri      = "/",
        .method   = HTTP_GET,
        .handler  = mini_dash_index_handler,
        .user_ctx = NULL,
    };
    esp_err_t err = httpd_register_uri_handler(server, &index_uri);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "Failed to register GET /: %s", esp_err_to_name(err));
        return err;
    }

    httpd_uri_t vitals_uri = {
        .uri      = "/api/vitals",
        .method   = HTTP_GET,
        .handler  = mini_dash_vitals_handler,
        .user_ctx = NULL,
    };
    err = httpd_register_uri_handler(server, &vitals_uri);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "Failed to register GET /api/vitals: %s", esp_err_to_name(err));
        return err;
    }

    httpd_uri_t favicon_uri = {
        .uri      = "/favicon.ico",
        .method   = HTTP_GET,
        .handler  = mini_dash_favicon_handler,
        .user_ctx = NULL,
    };
    (void)httpd_register_uri_handler(server, &favicon_uri);

#ifdef CONFIG_SOFTAP_PROVISION_ENABLE
    httpd_uri_t wifi_reset_uri = {
        .uri      = "/api/wifi/reset",
        .method   = HTTP_POST,
        .handler  = mini_dash_wifi_reset_handler,
        .user_ctx = NULL,
    };
    err = httpd_register_uri_handler(server, &wifi_reset_uri);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "Failed to register POST /api/wifi/reset: %s", esp_err_to_name(err));
        return err;
    }
#endif

    ESP_LOGI(TAG, "Mini web dashboard registered on port 8032 (GET /, GET /api/vitals)");
    return ESP_OK;
}
