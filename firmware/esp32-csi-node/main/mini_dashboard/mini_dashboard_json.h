/**
 * @file mini_dashboard_json.h
 * @brief Pure C99 bounded JSON formatter for the standalone mini web dashboard.
 *
 * Zero ESP-IDF dependencies so host unit tests can exercise the exact formatter
 * compiled into the firmware without requiring cJSON or target SDK headers.
 */

#ifndef MINI_DASHBOARD_JSON_H
#define MINI_DASHBOARD_JSON_H

#include <math.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

/** Snapshot of edge DSP and node state rendered by GET /api/vitals. */
typedef struct {
    bool        ready;
    uint8_t     node_id;
    uint8_t     edge_tier;
    uint8_t     flags;           /**< bit0=presence, bit1=fall, bit2=motion. */
    uint8_t     n_persons;       /**< Heuristic subcarrier slot count. */
    int8_t      rssi;
    float       breathing_bpm;
    float       heart_rate_bpm;
    float       motion_energy;
    float       presence_score;
    float       sample_rate_hz;
    uint32_t    uptime_ms;
    const char *fw_version;
    const float *phase_ring;
    uint16_t    phase_ring_cap;
    uint16_t    phase_len;
    uint16_t    phase_idx;
    uint16_t    phase_max_out;
    const float *variances;
    uint16_t    variance_count;
} mini_dashboard_snapshot_t;

static inline float mini_dash_safe_float(float v)
{
    return isfinite(v) ? v : 0.0f;
}

static inline int mini_dash_append_fmt(char **cursor, size_t *rem, const char *fmt, ...)
    __attribute__((format(printf, 3, 4)));

static inline int mini_dash_append_fmt(char **cursor, size_t *rem, const char *fmt, ...)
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

static inline int mini_dash_append_sanitized_str(char **cursor, size_t *rem,
                                                 const char *s, size_t max_chars)
{
    const char *src = (s != NULL && s[0] != '\0') ? s : "unknown";
    char clean[48];
    size_t out_len = 0;
    size_t limit = max_chars < (sizeof(clean) - 1) ? max_chars : (sizeof(clean) - 1);

    for (size_t i = 0; src[i] != '\0' && out_len < limit; i++) {
        unsigned char c = (unsigned char)src[i];
        if (c >= 0x20 && c <= 0x7E && c != '"' && c != '\\') {
            clean[out_len++] = (char)c;
        }
    }
    if (out_len == 0) {
        const char *fallback = "unknown";
        for (size_t i = 0; fallback[i] != '\0' && out_len < limit; i++) {
            clean[out_len++] = fallback[i];
        }
    }
    clean[out_len] = '\0';
    return mini_dash_append_fmt(cursor, rem, "\"%s\"", clean);
}

/**
 * Format a mini_dashboard_snapshot_t into a valid JSON object.
 *
 * @return Total byte length written (excluding NUL) on success, or -1 on error/truncation.
 */
static inline int mini_dashboard_format_vitals_json(char *out, size_t out_size,
                                                    const mini_dashboard_snapshot_t *snap)
{
    if (out == NULL || out_size == 0 || snap == NULL) {
        return -1;
    }

    char *cur = out;
    size_t rem = out_size;

    bool presence = (snap->flags & 0x01U) != 0;
    bool fall     = (snap->flags & 0x02U) != 0;
    bool motion   = (snap->flags & 0x04U) != 0;
    uint8_t safe_persons = presence ? snap->n_persons : 0U;

    if (mini_dash_append_fmt(
            &cur, &rem,
            "{\"ready\":%s,\"node_id\":%u,\"edge_tier\":%u,\"fw_version\":",
            snap->ready ? "true" : "false",
            (unsigned)snap->node_id,
            (unsigned)snap->edge_tier) != 0) {
        return -1;
    }

    if (mini_dash_append_sanitized_str(&cur, &rem, snap->fw_version, 32) != 0) {
        return -1;
    }

    if (mini_dash_append_fmt(
            &cur, &rem,
            ",\"uptime_ms\":%lu,\"presence\":%s,\"fall\":%s,\"motion\":%s,"
            "\"n_persons\":%u,\"breathing_bpm\":%.2f,\"heart_rate_bpm\":%.2f,"
            "\"motion_energy\":%.4f,\"presence_score\":%.4f,\"rssi\":%d,"
            "\"sample_rate_hz\":%.2f,\"vitals_experimental\":true,\"phase_history\":[",
            (unsigned long)snap->uptime_ms,
            presence ? "true" : "false",
            fall ? "true" : "false",
            motion ? "true" : "false",
            (unsigned)safe_persons,
            (double)mini_dash_safe_float(snap->breathing_bpm),
            (double)mini_dash_safe_float(snap->heart_rate_bpm),
            (double)mini_dash_safe_float(snap->motion_energy),
            (double)mini_dash_safe_float(snap->presence_score),
            (int)snap->rssi,
            (double)mini_dash_safe_float(snap->sample_rate_hz)) != 0) {
        return -1;
    }

    if (snap->phase_ring != NULL && snap->phase_ring_cap > 0 &&
        snap->phase_len > 0 && snap->phase_max_out > 0) {
        uint16_t valid = (snap->phase_len < snap->phase_ring_cap)
                         ? snap->phase_len
                         : snap->phase_ring_cap;
        uint16_t count = (valid < snap->phase_max_out) ? valid : snap->phase_max_out;
        uint32_t cap = (uint32_t)snap->phase_ring_cap;
        uint32_t idx = (uint32_t)(snap->phase_idx % snap->phase_ring_cap);

        for (uint16_t i = 0; i < count; i++) {
            uint16_t ri = (uint16_t)((idx + cap - (uint32_t)count + (uint32_t)i) % cap);
            if (mini_dash_append_fmt(&cur, &rem, "%s%.3f",
                                     (i == 0) ? "" : ",",
                                     (double)mini_dash_safe_float(snap->phase_ring[ri])) != 0) {
                return -1;
            }
        }
    }

    if (mini_dash_append_fmt(&cur, &rem, "],\"subcarrier_variances\":[") != 0) {
        return -1;
    }

    if (snap->variances != NULL && snap->variance_count > 0) {
        for (uint16_t i = 0; i < snap->variance_count; i++) {
            if (mini_dash_append_fmt(&cur, &rem, "%s%.4f",
                                     (i == 0) ? "" : ",",
                                     (double)mini_dash_safe_float(snap->variances[i])) != 0) {
                return -1;
            }
        }
    }

    if (mini_dash_append_fmt(&cur, &rem, "]}") != 0) {
        return -1;
    }

    return (int)(cur - out);
}

#endif /* MINI_DASHBOARD_JSON_H */
