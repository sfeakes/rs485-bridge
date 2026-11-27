/* Web UI + JSON API.  GET / serves the embedded page; everything else is /api/... */
#include "webui.h"
#include "config.h"
#include "bridge_core.h"
#include "bridge_hw.h"
#include "logbuf.h"
#include "wifi_mgr.h"
#include "esp_http_server.h"
#include "esp_log.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "esp_ota_ops.h"
#include "esp_mac.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "cJSON.h"
#include <string.h>
#include <stdlib.h>
#include <stdio.h>

static const char *TAG = "web";
extern const uint8_t index_html_start[] asm("_binary_index_html_start");
extern const uint8_t index_html_end[]   asm("_binary_index_html_end");

/* ------------------------------------------------------------- helpers */

static int b64val(int c)
{
    if (c >= 'A' && c <= 'Z') return c - 'A';
    if (c >= 'a' && c <= 'z') return c - 'a' + 26;
    if (c >= '0' && c <= '9') return c - '0' + 52;
    if (c == '+') return 62;
    if (c == '/') return 63;
    return -1;
}

/* Minimal base64 decoder (avoids depending on mbedtls headers, which changed in IDF 6). */
static int b64_decode(const char *in, unsigned char *out, size_t cap)
{
    unsigned acc = 0; int bits = 0; size_t n = 0;
    for (; *in && *in != '='; in++) {
        int v = b64val((unsigned char)*in);
        if (v < 0) return -1;
        acc = (acc << 6) | (unsigned)v; bits += 6;
        if (bits >= 8) {
            bits -= 8;
            if (n >= cap) return -1;
            out[n++] = (unsigned char)((acc >> bits) & 0xFF);
            acc &= (1u << bits) - 1;
        }
    }
    return (int)n;
}

static bool authorized(httpd_req_t *req)
{
    const char *pw = config_net()->web_pass;
    if (!pw[0]) return true;
    char hdr[160];
    if (httpd_req_get_hdr_value_str(req, "Authorization", hdr, sizeof hdr) != ESP_OK) return false;
    if (strncmp(hdr, "Basic ", 6) != 0) return false;
    unsigned char dec[100];
    int olen = b64_decode(hdr + 6, dec, sizeof dec - 1);
    if (olen < 0) return false;
    dec[olen] = 0;
    char want[48];
    snprintf(want, sizeof want, "admin:%s", pw);
    size_t wl = strlen(want);
    if ((size_t)olen != wl) return false;
    unsigned char diff = 0;
    for (size_t i = 0; i < wl; i++) diff |= dec[i] ^ (unsigned char)want[i];
    return diff == 0;
}

static esp_err_t send_401(httpd_req_t *req)
{
    httpd_resp_set_status(req, "401 Unauthorized");
    httpd_resp_set_hdr(req, "WWW-Authenticate", "Basic realm=\"RS485Bridge\"");
    return httpd_resp_send(req, "login required (user: admin)", HTTPD_RESP_USE_STRLEN);
}
#define REQUIRE_AUTH(req) do { if (!authorized(req)) return send_401(req); } while (0)

static esp_err_t send_json(httpd_req_t *req, cJSON *j)
{
    char *s = cJSON_PrintUnformatted(j);
    cJSON_Delete(j);
    if (!s) return httpd_resp_send_500(req);
    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    esp_err_t e = httpd_resp_send(req, s, HTTPD_RESP_USE_STRLEN);
    free(s);
    return e;
}

static esp_err_t send_error(httpd_req_t *req, const char *msg)
{
    cJSON *j = cJSON_CreateObject();
    cJSON_AddStringToObject(j, "error", msg);
    httpd_resp_set_status(req, "400 Bad Request");
    return send_json(req, j);
}

static cJSON *read_json(httpd_req_t *req)
{
    if (req->content_len == 0 || req->content_len > 1024) return NULL;
    char *buf = malloc(req->content_len + 1);
    if (!buf) return NULL;
    size_t got = 0;
    while (got < req->content_len) {
        int r = httpd_req_recv(req, buf + got, req->content_len - got);
        if (r == HTTPD_SOCK_ERR_TIMEOUT) continue;
        if (r <= 0) { free(buf); return NULL; }
        got += r;
    }
    buf[got] = 0;
    cJSON *j = cJSON_Parse(buf);
    free(buf);
    return j;
}

static void num(const cJSON *o, const char *k, void *dst, int size)
{
    const cJSON *i = cJSON_GetObjectItemCaseSensitive(o, k);
    if (!i) return;
    double v;
    if (cJSON_IsNumber(i)) v = i->valuedouble;
    else if (cJSON_IsBool(i)) v = cJSON_IsTrue(i) ? 1 : 0;
    else return;
    if (v < 0) v = 0;
    if (size == 1) *(uint8_t *)dst  = v > 255 ? 255 : (uint8_t)v;
    else           *(uint16_t *)dst = v > 65535 ? 65535 : (uint16_t)v;
}
#define N8(o,k,f)  num(o, k, &(f), 1)
#define N16(o,k,f) num(o, k, &(f), 2)

/* ---------------------------------------------------------- bridge config */

static cJSON *policy_json(const br_policy_t *p)
{
    cJSON *j = cJSON_CreateObject();
    cJSON_AddNumberToObject(j, "drop_late", p->drop_late);
    cJSON_AddNumberToObject(j, "cutoff_ms", p->cutoff_ms);
    cJSON_AddNumberToObject(j, "reply_timeout_ms", p->reply_timeout_ms);
    return j;
}

static cJSON *cfg_json(const br_cfg_t *c)
{
    cJSON *j = cJSON_CreateObject();
    cJSON_AddNumberToObject(j, "proto", c->proto);
    cJSON_AddNumberToObject(j, "id", c->id);
    cJSON_AddNumberToObject(j, "mode", c->mode);
    cJSON_AddNumberToObject(j, "log_all", c->log_all);
    cJSON_AddNumberToObject(j, "bus2_idle_gap_ms", c->bus2_idle_gap_ms);
    cJSON_AddNumberToObject(j, "reply_lead_bytes", c->reply_lead_bytes);
    cJSON_AddNumberToObject(j, "reply_delay_ms", c->reply_delay_ms);
    cJSON_AddItemToObject(j, "jandy",   policy_json(&c->pol[PROTO_JANDY]));
    cJSON_AddItemToObject(j, "pentair", policy_json(&c->pol[PROTO_PENTAIR]));
    return j;
}

static void policy_from_json(const cJSON *o, br_policy_t *p)
{
    if (!cJSON_IsObject(o)) return;
    N8(o, "drop_late", p->drop_late);
    N16(o, "cutoff_ms", p->cutoff_ms);
    N16(o, "reply_timeout_ms", p->reply_timeout_ms);
}

static esp_err_t cfg_get(httpd_req_t *req)
{
    REQUIRE_AUTH(req);
    br_cfg_t c; config_get(&c);
    return send_json(req, cfg_json(&c));
}

static esp_err_t cfg_post(httpd_req_t *req)
{
    REQUIRE_AUTH(req);
    cJSON *in = read_json(req);
    if (!in) return send_error(req, "invalid JSON");
    br_cfg_t c; config_get(&c);
    N8(in, "proto", c.proto); N8(in, "id", c.id); N8(in, "mode", c.mode); N8(in, "log_all", c.log_all);
    N16(in, "bus2_idle_gap_ms", c.bus2_idle_gap_ms);
    N8(in, "reply_lead_bytes", c.reply_lead_bytes);
    N16(in, "reply_delay_ms", c.reply_delay_ms);
    policy_from_json(cJSON_GetObjectItemCaseSensitive(in, "jandy"),   &c.pol[PROTO_JANDY]);
    policy_from_json(cJSON_GetObjectItemCaseSensitive(in, "pentair"), &c.pol[PROTO_PENTAIR]);
    cJSON_Delete(in);

    const char *err = br_cfg_validate(&c);
    if (err) return send_error(req, err);
    if (config_set(&c) != ESP_OK) return send_error(req, "could not save to flash");
    bridge_hw_apply(&c);
    return send_json(req, cfg_json(&c));
}

/* --------------------------------------------------------------- status */

static esp_err_t status_get(httpd_req_t *req)
{
    REQUIRE_AUTH(req);
    bridge_stats_t s; core_get_stats(&s);
    wifi_info_t w; wifi_mgr_info(&w);
    cJSON *j = cJSON_CreateObject();
    cJSON_AddStringToObject(j, "state", core_state_name());
    cJSON_AddNumberToObject(j, "uptime_s", (double)(esp_timer_get_time() / 1000000));
    cJSON_AddNumberToObject(j, "heap", (double)esp_get_free_heap_size());
    cJSON_AddStringToObject(j, "version", esp_ota_get_app_description()->version);

    cJSON *wj = cJSON_AddObjectToObject(j, "wifi");
    cJSON_AddBoolToObject(wj, "sta", w.sta_connected);
    cJSON_AddBoolToObject(wj, "ap", w.ap_active);
    cJSON_AddStringToObject(wj, "ip", w.ip);
    cJSON_AddStringToObject(wj, "ap_ssid", w.ap_ssid);
    cJSON_AddNumberToObject(wj, "rssi", w.rssi);

    cJSON *sj = cJSON_AddObjectToObject(j, "stats");
    cJSON_AddNumberToObject(sj, "m_bytes", s.m_bytes);
    cJSON_AddNumberToObject(sj, "v_bytes", s.v_bytes);
    cJSON_AddNumberToObject(sj, "m_frames", s.m_frames);
    cJSON_AddNumberToObject(sj, "m_dropped", s.m_dropped);
    cJSON_AddNumberToObject(sj, "req_match", s.req_match);
    cJSON_AddNumberToObject(sj, "req_fwd", s.req_fwd);
    cJSON_AddNumberToObject(sj, "req_drop_busy", s.req_drop_busy);
    cJSON_AddNumberToObject(sj, "req_aborted", s.req_aborted);
    cJSON_AddNumberToObject(sj, "replies_relayed", s.replies_relayed);
    cJSON_AddNumberToObject(sj, "replies_late", s.replies_late);
    cJSON_AddNumberToObject(sj, "no_reply", s.no_reply);
    cJSON_AddNumberToObject(sj, "unsol_bytes", s.unsol_bytes);
    cJSON_AddNumberToObject(sj, "uart_errors", s.uart_errors);
    cJSON_AddNumberToObject(sj, "echo_ignored", s.echo_ignored);
    cJSON_AddNumberToObject(sj, "lat_n", s.lat_n);
    cJSON_AddNumberToObject(sj, "lat_last_us", s.lat_last_us);
    cJSON_AddNumberToObject(sj, "lat_min_us", s.lat_min_us);
    cJSON_AddNumberToObject(sj, "lat_max_us", s.lat_max_us);
    cJSON_AddNumberToObject(sj, "lat_avg_us", s.lat_n ? (double)(s.lat_sum_us / s.lat_n) : 0);
    cJSON_AddNumberToObject(sj, "lag_last_us", s.lag_last_us);
    cJSON_AddNumberToObject(sj, "lag_max_us", s.lag_max_us);
    return send_json(req, j);
}

static esp_err_t stats_reset_post(httpd_req_t *req)
{
    REQUIRE_AUTH(req);
    core_reset_stats();
    return send_json(req, cJSON_CreateObject());
}

/* ------------------------------------------------------------------ log */

static esp_err_t log_get(httpd_req_t *req)
{
    REQUIRE_AUTH(req);
    uint32_t since = 0; int max = 40;
    char q[64], v[16];
    if (httpd_req_get_url_query_str(req, q, sizeof q) == ESP_OK) {
        if (httpd_query_key_value(q, "since", v, sizeof v) == ESP_OK) since = strtoul(v, NULL, 10);
        if (httpd_query_key_value(q, "max", v, sizeof v) == ESP_OK) { max = atoi(v); if (max < 1) max = 1; if (max > 60) max = 60; }
    }
    log_rec_t *recs = malloc(sizeof(log_rec_t) * max);
    if (!recs) return httpd_resp_send_500(req);
    uint32_t last = since;
    size_t n = logbuf_read(since, recs, max, &last);

    cJSON *j = cJSON_CreateObject();
    cJSON_AddNumberToObject(j, "last", last);
    cJSON *arr = cJSON_AddArrayToObject(j, "recs");
    for (size_t i = 0; i < n; i++) {
        const log_rec_t *r = &recs[i];
        char hex[LOG_DATA_MAX * 3 + 1]; int p = 0;
        size_t dl = r->len < LOG_DATA_MAX ? r->len : LOG_DATA_MAX;
        for (size_t k = 0; k < dl; k++) p += snprintf(hex + p, sizeof hex - p, k ? " %02x" : "%02x", r->data[k]);
        hex[p] = 0;
        cJSON *o = cJSON_CreateObject();
        cJSON_AddNumberToObject(o, "seq", r->seq);
        cJSON_AddNumberToObject(o, "t_us", (double)r->t_us);
        cJSON_AddNumberToObject(o, "dur_us", r->dur_us);
        cJSON_AddNumberToObject(o, "gap_us", r->gap_us);
        cJSON_AddNumberToObject(o, "bus", r->bus);
        cJSON_AddNumberToObject(o, "act", r->act);
        cJSON_AddNumberToObject(o, "len", r->len);
        cJSON_AddBoolToObject(o, "trunc", r->trunc);
        cJSON_AddStringToObject(o, "hex", hex);
        cJSON_AddItemToArray(arr, o);
    }
    free(recs);
    return send_json(req, j);
}

/* -------------------------------------------------------- network + admin */

static esp_err_t net_get(httpd_req_t *req)
{
    REQUIRE_AUTH(req);
    const net_cfg_t *n = config_net();
    cJSON *j = cJSON_CreateObject();
    cJSON_AddStringToObject(j, "ssid", n->ssid);
    cJSON_AddStringToObject(j, "hostname", n->hostname);
    cJSON_AddBoolToObject(j, "has_pass", n->pass[0] != 0);
    cJSON_AddBoolToObject(j, "has_web_pass", n->web_pass[0] != 0);
    return send_json(req, j);
}

static void restart_later(void *arg)
{
    vTaskDelay(pdMS_TO_TICKS(800));
    esp_restart();
}

static void copy_str(const cJSON *o, const char *k, char *dst, size_t cap, bool allow_empty)
{
    const cJSON *i = cJSON_GetObjectItemCaseSensitive(o, k);
    if (!cJSON_IsString(i) || !i->valuestring) return;
    if (!allow_empty && !i->valuestring[0]) return;
    strlcpy(dst, i->valuestring, cap);
}

static esp_err_t net_post(httpd_req_t *req)
{
    REQUIRE_AUTH(req);
    cJSON *in = read_json(req);
    if (!in) return send_error(req, "invalid JSON");
    net_cfg_t *n = config_net();
    copy_str(in, "ssid", n->ssid, sizeof n->ssid, true);
    copy_str(in, "pass", n->pass, sizeof n->pass, false);          /* blank = keep */
    copy_str(in, "hostname", n->hostname, sizeof n->hostname, false);
    copy_str(in, "web_pass", n->web_pass, sizeof n->web_pass, false);
    const cJSON *c1 = cJSON_GetObjectItemCaseSensitive(in, "clear_pass");
    const cJSON *c2 = cJSON_GetObjectItemCaseSensitive(in, "clear_web_pass");
    if (cJSON_IsTrue(c1)) n->pass[0] = 0;
    if (cJSON_IsTrue(c2)) n->web_pass[0] = 0;
    cJSON_Delete(in);
    if (config_net_save() != ESP_OK) return send_error(req, "could not save to flash");
    cJSON *j = cJSON_CreateObject();
    cJSON_AddStringToObject(j, "note", "saved, restarting");
    esp_err_t e = send_json(req, j);
    xTaskCreate(restart_later, "restart", 2048, NULL, 5, NULL);
    return e;
}

static esp_err_t reboot_post(httpd_req_t *req)
{
    REQUIRE_AUTH(req);
    esp_err_t e = send_json(req, cJSON_CreateObject());
    xTaskCreate(restart_later, "restart", 2048, NULL, 5, NULL);
    return e;
}

static esp_err_t ota_post(httpd_req_t *req)
{
    REQUIRE_AUTH(req);
    const esp_partition_t *part = esp_ota_get_next_update_partition(NULL);
    if (!part) return send_error(req, "no OTA partition");
    esp_ota_handle_t h;
    if (esp_ota_begin(part, OTA_WITH_SEQUENTIAL_WRITES, &h) != ESP_OK) return send_error(req, "OTA begin failed");

    char *buf = malloc(2048);
    if (!buf) { esp_ota_abort(h); return httpd_resp_send_500(req); }
    size_t remaining = req->content_len;
    bool ok = remaining > 0;
    while (ok && remaining > 0) {
        int r = httpd_req_recv(req, buf, remaining > 2048 ? 2048 : remaining);
        if (r == HTTPD_SOCK_ERR_TIMEOUT) continue;
        if (r <= 0 || esp_ota_write(h, buf, r) != ESP_OK) ok = false;
        else remaining -= r;
    }
    free(buf);
    if (!ok) { esp_ota_abort(h); return send_error(req, "upload failed"); }
    if (esp_ota_end(h) != ESP_OK) return send_error(req, "image rejected (wrong target or corrupt)");
    if (esp_ota_set_boot_partition(part) != ESP_OK) return send_error(req, "could not set boot partition");

    cJSON *j = cJSON_CreateObject();
    cJSON_AddStringToObject(j, "note", "update installed, restarting");
    esp_err_t e = send_json(req, j);
    xTaskCreate(restart_later, "restart", 2048, NULL, 5, NULL);
    return e;
}

static esp_err_t index_get(httpd_req_t *req)
{
    REQUIRE_AUTH(req);
    httpd_resp_set_type(req, "text/html; charset=utf-8");
    return httpd_resp_send(req, (const char *)index_html_start, index_html_end - index_html_start);
}

void webui_start(void)
{
    httpd_config_t cfg = HTTPD_DEFAULT_CONFIG();
    cfg.stack_size = 8192;
    cfg.max_uri_handlers = 16;
    cfg.lru_purge_enable = true;
    cfg.recv_wait_timeout = 10;
    httpd_handle_t srv;
    if (httpd_start(&srv, &cfg) != ESP_OK) { ESP_LOGE(TAG, "http server failed to start"); return; }

    const httpd_uri_t uris[] = {
        { "/",                 HTTP_GET,  index_get,       NULL },
        { "/api/status",       HTTP_GET,  status_get,      NULL },
        { "/api/config",       HTTP_GET,  cfg_get,         NULL },
        { "/api/config",       HTTP_POST, cfg_post,        NULL },
        { "/api/log",          HTTP_GET,  log_get,         NULL },
        { "/api/stats/reset",  HTTP_POST, stats_reset_post,NULL },
        { "/api/net",          HTTP_GET,  net_get,         NULL },
        { "/api/net",          HTTP_POST, net_post,        NULL },
        { "/api/reboot",       HTTP_POST, reboot_post,     NULL },
        { "/api/ota",          HTTP_POST, ota_post,        NULL },
    };
    for (size_t i = 0; i < sizeof uris / sizeof uris[0]; i++) httpd_register_uri_handler(srv, &uris[i]);
    ESP_LOGI(TAG, "web UI on port 80");
}
