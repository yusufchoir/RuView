#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "mini_dashboard_json.h"

static void test_wrapped_ring_and_fields(void)
{
    const float ring[8] = {1.0f, 2.0f, 3.0f, 4.0f, 5.0f, 6.0f, 7.0f, 8.0f};
    const float vars[3] = {0.125f, 0.500f, 1.250f};

    mini_dashboard_snapshot_t snap = {
        .ready          = true,
        .node_id        = 3,
        .edge_tier      = 2,
        .flags          = 0x07,
        .n_persons      = 1,
        .rssi           = -54,
        .breathing_bpm  = 15.50f,
        .heart_rate_bpm = 72.25f,
        .motion_energy  = 0.4321f,
        .presence_score = 3.2100f,
        .sample_rate_hz = 20.00f,
        .uptime_ms      = 123456,
        .fw_version     = "0.8.18",
        .phase_ring     = ring,
        .phase_ring_cap = 8,
        .phase_len      = 8,
        .phase_idx      = 3,
        .phase_max_out  = 4,
        .variances      = vars,
        .variance_count = 3,
    };

    char buf[1024];
    int len = mini_dashboard_format_vitals_json(buf, sizeof(buf), &snap);
    assert(len > 0);
    assert(strlen(buf) == (size_t)len);

    assert(strstr(buf, "\"ready\":true") != NULL);
    assert(strstr(buf, "\"node_id\":3") != NULL);
    assert(strstr(buf, "\"edge_tier\":2") != NULL);
    assert(strstr(buf, "\"fw_version\":\"0.8.18\"") != NULL);
    assert(strstr(buf, "\"presence\":true") != NULL);
    assert(strstr(buf, "\"fall\":true") != NULL);
    assert(strstr(buf, "\"motion\":true") != NULL);
    assert(strstr(buf, "\"n_persons\":1") != NULL);
    assert(strstr(buf, "\"rssi\":-54") != NULL);
    assert(strstr(buf, "\"breathing_bpm\":15.50") != NULL);
    assert(strstr(buf, "\"heart_rate_bpm\":72.25") != NULL);
    assert(strstr(buf, "\"vitals_experimental\":true") != NULL);
    /* Ring cap=8, idx=3, count=4 => elements at 7,0,1,2 => 8.000,1.000,2.000,3.000 */
    assert(strstr(buf, "\"phase_history\":[8.000,1.000,2.000,3.000]") != NULL);
    assert(strstr(buf, "\"subcarrier_variances\":[0.1250,0.5000,1.2500]") != NULL);
}

static void test_warmup_and_presence_invariant(void)
{
    mini_dashboard_snapshot_t snap = {
        .ready          = false,
        .node_id        = 1,
        .edge_tier      = 2,
        .flags          = 0x04, /* motion=1, presence=0 */
        .n_persons      = 3,    /* must clamp to 0 when presence is false */
        .rssi           = -60,
        .breathing_bpm  = 0.0f,
        .heart_rate_bpm = 0.0f,
        .motion_energy  = 0.0f,
        .presence_score = 0.0f,
        .sample_rate_hz = 0.0f,
        .uptime_ms      = 500,
        .fw_version     = NULL,
        .phase_ring     = NULL,
        .phase_ring_cap = 0,
        .phase_len      = 0,
        .phase_idx      = 0,
        .phase_max_out  = 0,
        .variances      = NULL,
        .variance_count = 0,
    };

    char buf[1024];
    int len = mini_dashboard_format_vitals_json(buf, sizeof(buf), &snap);
    assert(len > 0);
    assert(strstr(buf, "\"ready\":false") != NULL);
    assert(strstr(buf, "\"fw_version\":\"unknown\"") != NULL);
    assert(strstr(buf, "\"presence\":false") != NULL);
    assert(strstr(buf, "\"motion\":true") != NULL);
    assert(strstr(buf, "\"n_persons\":0") != NULL);
    assert(strstr(buf, "\"phase_history\":[]") != NULL);
    assert(strstr(buf, "\"subcarrier_variances\":[]") != NULL);
}

static void test_non_finite_and_string_sanitization(void)
{
    const float ring[2] = {NAN, INFINITY};
    const float vars[2] = {-INFINITY, 0.25f};

    mini_dashboard_snapshot_t snap = {
        .ready          = true,
        .node_id        = 2,
        .edge_tier      = 2,
        .flags          = 0x01,
        .n_persons      = 1,
        .rssi           = -45,
        .breathing_bpm  = NAN,
        .heart_rate_bpm = INFINITY,
        .motion_energy  = -INFINITY,
        .presence_score = NAN,
        .sample_rate_hz = INFINITY,
        .uptime_ms      = 99,
        .fw_version     = "0.8\"18\\test\n",
        .phase_ring     = ring,
        .phase_ring_cap = 2,
        .phase_len      = 2,
        .phase_idx      = 0,
        .phase_max_out  = 2,
        .variances      = vars,
        .variance_count = 2,
    };

    char buf[1024];
    int len = mini_dashboard_format_vitals_json(buf, sizeof(buf), &snap);
    assert(len > 0);
    assert(strstr(buf, "nan") == NULL);
    assert(strstr(buf, "NaN") == NULL);
    assert(strstr(buf, "inf") == NULL);
    assert(strstr(buf, "\"fw_version\":\"0.818test\"") != NULL);
    assert(strstr(buf, "\"phase_history\":[0.000,0.000]") != NULL);
    assert(strstr(buf, "\"subcarrier_variances\":[0.0000,0.2500]") != NULL);
}

static void test_truncation_safety(void)
{
    mini_dashboard_snapshot_t snap = {
        .ready      = false,
        .fw_version = "0.8.18",
    };

    char tiny[33];
    memset(tiny, 0x5A, sizeof(tiny));
    tiny[32] = (char)0xAA;

    assert(mini_dashboard_format_vitals_json(tiny, 32, &snap) == -1);
    assert((unsigned char)tiny[32] == 0xAA);
    assert(mini_dashboard_format_vitals_json(NULL, 32, &snap) == -1);
    assert(mini_dashboard_format_vitals_json(tiny, 0, &snap) == -1);
    assert(mini_dashboard_format_vitals_json(tiny, 32, NULL) == -1);
}

static void dump_sample_json(void)
{
    const float ring[6] = {-0.210f, 0.145f, 0.420f, 0.310f, -0.050f, -0.180f};
    const float vars[4] = {0.0123f, 0.0456f, 0.2345f, 0.0890f};
    mini_dashboard_snapshot_t snap = {
        .ready          = true,
        .node_id        = 1,
        .edge_tier      = 2,
        .flags          = 0x05,
        .n_persons      = 1,
        .rssi           = -52,
        .breathing_bpm  = 14.20f,
        .heart_rate_bpm = 68.50f,
        .motion_energy  = 0.1942f,
        .presence_score = 2.8500f,
        .sample_rate_hz = 20.15f,
        .uptime_ms      = 42000,
        .fw_version     = "0.8.18",
        .phase_ring     = ring,
        .phase_ring_cap = 6,
        .phase_len      = 6,
        .phase_idx      = 2,
        .phase_max_out  = 6,
        .variances      = vars,
        .variance_count = 4,
    };

    char buf[1024];
    int len = mini_dashboard_format_vitals_json(buf, sizeof(buf), &snap);
    assert(len > 0);
    printf("%s\n", buf);
}

int main(int argc, char **argv)
{
    if (argc == 2 && strcmp(argv[1], "--dump") == 0) {
        dump_sample_json();
        return 0;
    }

    test_wrapped_ring_and_fields();
    test_warmup_and_presence_invariant();
    test_non_finite_and_string_sanitization();
    test_truncation_safety();

    printf("test_mini_dashboard_json: ALL PASSED\n");
    return 0;
}
