/**
 * @file softap_provision_rules.h
 * @brief Pure C99 validators, URL/form/cookie parsers, and scan JSON formatter
 *        for the opt-in SoftAP WiFi provisioning portal.
 *
 * Zero ESP-IDF dependencies so host unit tests exercise the exact code
 * compiled into the firmware.
 */

#ifndef SOFTAP_PROVISION_RULES_H
#define SOFTAP_PROVISION_RULES_H

#include <stdarg.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

typedef struct {
    char    ssid[33];
    int8_t  rssi;
    uint8_t channel;
    bool    open;
} softap_scan_entry_t;

static inline bool softap_validate_ssid(const char *ssid)
{
    if (ssid == NULL) {
        return false;
    }
    size_t len = 0;
    while (ssid[len] != '\0') {
        unsigned char c = (unsigned char)ssid[len];
        if (c < 0x20 || c == 0x7F) {
            return false;
        }
        len++;
        if (len > 32) {
            return false;
        }
    }
    return len >= 1;
}

static inline bool softap_validate_password(const char *pass)
{
    if (pass == NULL) {
        return false;
    }
    size_t len = strlen(pass);
    if (len == 0) {
        return true; /* Open WiFi allowed */
    }
    if (len < 8 || len > 63) {
        return false;
    }
    for (size_t i = 0; i < len; i++) {
        unsigned char c = (unsigned char)pass[i];
        if (c < 0x20 || c > 0x7E) {
            return false;
        }
    }
    return true;
}

static inline bool softap_validate_private_ipv4(const char *ip)
{
    if (ip == NULL || ip[0] == '\0') {
        return true; /* Optional field */
    }

    uint32_t octets[4] = {0, 0, 0, 0};
    const char *p = ip;
    for (int idx = 0; idx < 4; idx++) {
        if (*p < '0' || *p > '9') {
            return false;
        }
        /* Reject leading zeros on multi-digit octets (e.g. 01). */
        if (p[0] == '0' && p[1] >= '0' && p[1] <= '9') {
            return false;
        }
        uint32_t val = 0;
        while (*p >= '0' && *p <= '9') {
            val = val * 10U + (uint32_t)(*p - '0');
            if (val > 255U) {
                return false;
            }
            p++;
        }
        octets[idx] = val;
        if (idx < 3) {
            if (*p != '.') {
                return false;
            }
            p++;
        }
    }
    if (*p != '\0') {
        return false;
    }

    if (octets[0] == 10U) {
        return true;
    }
    if (octets[0] == 172U && octets[1] >= 16U && octets[1] <= 31U) {
        return true;
    }
    if (octets[0] == 192U && octets[1] == 168U) {
        return true;
    }
    return false;
}

static inline bool softap_consttime_eq(const char *a, const char *b)
{
    if (a == NULL || b == NULL) {
        return false;
    }
    size_t la = strlen(a);
    size_t lb = strlen(b);
    size_t max_len = (la > lb) ? la : lb;
    volatile uint8_t diff = (la == lb) ? 0U : 1U;
    for (size_t i = 0; i < max_len; i++) {
        uint8_t ca = (i < la) ? (uint8_t)a[i] : 0U;
        uint8_t cb = (i < lb) ? (uint8_t)b[i] : 0U;
        diff |= (uint8_t)(ca ^ cb);
    }
    return diff == 0U;
}

static inline int softap_hex_val(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return 10 + (c - 'a');
    if (c >= 'A' && c <= 'F') return 10 + (c - 'A');
    return -1;
}

static inline int softap_url_decode(const char *src, size_t src_len,
                                    char *dst, size_t dst_size)
{
    if (src == NULL || dst == NULL || dst_size == 0) {
        return -1;
    }
    size_t out = 0;
    for (size_t i = 0; i < src_len; i++) {
        char ch = src[i];
        if (ch == '+') {
            ch = ' ';
        } else if (ch == '%') {
            if (i + 2 >= src_len) {
                return -1;
            }
            int hi = softap_hex_val(src[i + 1]);
            int lo = softap_hex_val(src[i + 2]);
            if (hi < 0 || lo < 0) {
                return -1;
            }
            unsigned char decoded = (unsigned char)((hi << 4) | lo);
            if (decoded == 0) {
                return -1; /* Reject embedded NUL */
            }
            ch = (char)decoded;
            i += 2;
        }
        if (out + 1 >= dst_size) {
            return -1;
        }
        dst[out++] = ch;
    }
    dst[out] = '\0';
    return (int)out;
}

static inline bool softap_form_get_field(const char *body, size_t body_len,
                                         const char *key, char *out,
                                         size_t out_size)
{
    if (body == NULL || key == NULL || out == NULL || out_size == 0) {
        return false;
    }
    size_t key_len = strlen(key);
    if (key_len == 0) {
        return false;
    }

    size_t pos = 0;
    while (pos <= body_len) {
        size_t amp = pos;
        while (amp < body_len && body[amp] != '&') {
            amp++;
        }
        size_t pair_len = amp - pos;
        const char *pair = body + pos;

        const char *eq = NULL;
        for (size_t i = 0; i < pair_len; i++) {
            if (pair[i] == '=') {
                eq = pair + i;
                break;
            }
        }
        if (eq != NULL) {
            size_t klen = (size_t)(eq - pair);
            if (klen == key_len && strncmp(pair, key, key_len) == 0) {
                const char *val = eq + 1;
                size_t vlen = pair_len - klen - 1;
                return softap_url_decode(val, vlen, out, out_size) >= 0;
            }
        }

        if (amp >= body_len) {
            break;
        }
        pos = amp + 1;
    }
    return false;
}

static inline bool softap_cookie_has_token(const char *cookie_hdr,
                                           const char *cookie_name,
                                           const char *expected_token)
{
    if (cookie_hdr == NULL || cookie_name == NULL ||
        expected_token == NULL || expected_token[0] == '\0') {
        return false;
    }
    size_t name_len = strlen(cookie_name);
    const char *p = cookie_hdr;

    while (*p != '\0') {
        while (*p == ' ' || *p == '\t' || *p == ';') {
            p++;
        }
        if (*p == '\0') {
            break;
        }
        const char *end = p;
        while (*end != '\0' && *end != ';') {
            end++;
        }
        const char *eq = NULL;
        for (const char *c = p; c < end; c++) {
            if (*c == '=') {
                eq = c;
                break;
            }
        }
        if (eq != NULL && (size_t)(eq - p) == name_len &&
            strncmp(p, cookie_name, name_len) == 0) {
            const char *val = eq + 1;
            const char *val_end = end;
            while (val_end > val && (val_end[-1] == ' ' || val_end[-1] == '\t')) {
                val_end--;
            }
            size_t vlen = (size_t)(val_end - val);
            if (vlen < 128) {
                char buf[128];
                memcpy(buf, val, vlen);
                buf[vlen] = '\0';
                if (softap_consttime_eq(buf, expected_token)) {
                    return true;
                }
            }
        }
        p = (*end == ';') ? (end + 1) : end;
    }
    return false;
}

static inline int softap_append_fmt(char **cursor, size_t *rem, const char *fmt, ...)
    __attribute__((format(printf, 3, 4)));

static inline int softap_append_fmt(char **cursor, size_t *rem, const char *fmt, ...)
{
    va_list args;
    if (*rem == 0) {
        return -1;
    }
    va_start(args, fmt);
    int written = vsnprintf(*cursor, *rem, fmt, args);
    va_end(args);
    if (written < 0 || (size_t)written >= *rem) {
        return -1;
    }
    *cursor += written;
    *rem -= (size_t)written;
    return 0;
}

static inline int softap_append_json_str(char **cursor, size_t *rem, const char *s)
{
    const char *src = (s != NULL) ? s : "";
    char clean[65];
    size_t n = 0;
    for (size_t i = 0; src[i] != '\0' && n + 1 < sizeof(clean); i++) {
        unsigned char c = (unsigned char)src[i];
        if (c < 0x20 || c == 0x7F || c == '"' || c == '\\') {
            continue;
        }
        clean[n++] = (char)c;
    }
    clean[n] = '\0';
    return softap_append_fmt(cursor, rem, "\"%s\"", clean);
}

static inline int softap_format_scan_json(char *out, size_t out_size,
                                          const softap_scan_entry_t *entries,
                                          size_t count)
{
    if (out == NULL || out_size == 0) {
        return -1;
    }
    char *cur = out;
    size_t rem = out_size;

    if (softap_append_fmt(&cur, &rem, "{\"aps\":[") != 0) {
        return -1;
    }
    if (entries != NULL) {
        for (size_t i = 0; i < count; i++) {
            if (softap_append_fmt(&cur, &rem, "%s{\"ssid\":",
                                  (i == 0) ? "" : ",") != 0) {
                return -1;
            }
            if (softap_append_json_str(&cur, &rem, entries[i].ssid) != 0) {
                return -1;
            }
            if (softap_append_fmt(&cur, &rem,
                                  ",\"rssi\":%d,\"channel\":%u,\"open\":%s}",
                                  (int)entries[i].rssi,
                                  (unsigned)entries[i].channel,
                                  entries[i].open ? "true" : "false") != 0) {
                return -1;
            }
        }
    }
    if (softap_append_fmt(&cur, &rem, "]}") != 0) {
        return -1;
    }
    return (int)(cur - out);
}

#endif /* SOFTAP_PROVISION_RULES_H */
