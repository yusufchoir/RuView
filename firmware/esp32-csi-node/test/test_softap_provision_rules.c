#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "softap_provision_rules.h"

static void test_ssid_validation(void)
{
    assert(!softap_validate_ssid(NULL));
    assert(!softap_validate_ssid(""));
    assert(!softap_validate_ssid("bad\nssid"));
    assert(!softap_validate_ssid("bad\x7fssid"));
    assert(!softap_validate_ssid("123456789012345678901234567890123")); /* 33 */

    assert(softap_validate_ssid("A"));
    assert(softap_validate_ssid("Home WiFi 2.4GHz"));
    assert(softap_validate_ssid("12345678901234567890123456789012")); /* 32 */
}

static void test_password_validation(void)
{
    assert(!softap_validate_password(NULL));
    assert(softap_validate_password("")); /* Open WiFi */
    assert(!softap_validate_password("1234567")); /* 7 chars */
    assert(softap_validate_password("12345678")); /* 8 chars */
    assert(!softap_validate_password("bad\npassword"));

    char max63[64];
    memset(max63, 'a', 63);
    max63[63] = '\0';
    assert(softap_validate_password(max63));

    char over64[65];
    memset(over64, 'a', 64);
    over64[64] = '\0';
    assert(!softap_validate_password(over64));
}

static void test_private_ipv4_validation(void)
{
    assert(softap_validate_private_ipv4(NULL));
    assert(softap_validate_private_ipv4(""));
    assert(softap_validate_private_ipv4("10.0.0.1"));
    assert(softap_validate_private_ipv4("172.16.0.10"));
    assert(softap_validate_private_ipv4("172.31.255.254"));
    assert(softap_validate_private_ipv4("192.168.1.20"));

    assert(!softap_validate_private_ipv4("8.8.8.8"));
    assert(!softap_validate_private_ipv4("172.15.0.1"));
    assert(!softap_validate_private_ipv4("172.32.0.1"));
    assert(!softap_validate_private_ipv4("192.169.1.1"));
    assert(!softap_validate_private_ipv4("192.168.01.1"));
    assert(!softap_validate_private_ipv4("192.168.1.256"));
    assert(!softap_validate_private_ipv4("192.168.1"));
    assert(!softap_validate_private_ipv4("192.168.1.1 "));
}

static void test_consttime_and_cookies(void)
{
    assert(softap_consttime_eq("ruview123", "ruview123"));
    assert(!softap_consttime_eq("ruview123", "ruview124"));
    assert(!softap_consttime_eq("ruview123", "ruview12"));
    assert(!softap_consttime_eq(NULL, "a"));

    const char *hdr = "foo=bar; rv_setup=deadbeef1234; other=1";
    assert(softap_cookie_has_token(hdr, "rv_setup", "deadbeef1234"));
    assert(!softap_cookie_has_token(hdr, "rv_setup", "deadbeef123"));
    assert(!softap_cookie_has_token(hdr, "rv_setup", "wrong"));
    assert(!softap_cookie_has_token("rv_setup_extra=deadbeef1234", "rv_setup", "deadbeef1234"));
}

static void test_url_decode_and_form(void)
{
    char out[64];
    const char *body = "ssid=My+Home%20WiFi&pass=p%40ss%2B123%21&target_ip=192.168.1.50";

    assert(softap_form_get_field(body, strlen(body), "ssid", out, sizeof(out)));
    assert(strcmp(out, "My Home WiFi") == 0);

    assert(softap_form_get_field(body, strlen(body), "pass", out, sizeof(out)));
    assert(strcmp(out, "p@ss+123!") == 0);

    assert(softap_form_get_field(body, strlen(body), "target_ip", out, sizeof(out)));
    assert(strcmp(out, "192.168.1.50") == 0);

    assert(!softap_form_get_field(body, strlen(body), "missing", out, sizeof(out)));
    assert(softap_url_decode("%ZZ", 3, out, sizeof(out)) == -1);
    assert(softap_url_decode("abc", 3, out, 3) == -1);
}

static void test_scan_json_formatter(void)
{
    softap_scan_entry_t aps[2] = {
        { .ssid = "Home\"Net\\1\n", .rssi = -48, .channel = 6, .open = false },
        { .ssid = "GuestFree",     .rssi = -71, .channel = 11, .open = true },
    };

    char buf[512];
    int len = softap_format_scan_json(buf, sizeof(buf), aps, 2);
    assert(len > 0);
    assert(strstr(buf, "\"ssid\":\"HomeNet1\"") != NULL);
    assert(strstr(buf, "\"rssi\":-48") != NULL);
    assert(strstr(buf, "\"open\":false") != NULL);
    assert(strstr(buf, "\"ssid\":\"GuestFree\"") != NULL);
    assert(strstr(buf, "\"open\":true") != NULL);

    char tiny[17];
    memset(tiny, 0x55, sizeof(tiny));
    tiny[16] = (char)0xCC;
    assert(softap_format_scan_json(tiny, 16, aps, 2) == -1);
    assert((unsigned char)tiny[16] == 0xCC);
}

static void dump_scan_json(void)
{
    softap_scan_entry_t aps[2] = {
        { .ssid = "Kantor_2.4G", .rssi = -45, .channel = 1, .open = false },
        { .ssid = "Tamu_Open",   .rssi = -67, .channel = 6, .open = true },
    };
    char buf[512];
    int len = softap_format_scan_json(buf, sizeof(buf), aps, 2);
    assert(len > 0);
    printf("%s\n", buf);
}

int main(int argc, char **argv)
{
    if (argc == 2 && strcmp(argv[1], "--dump") == 0) {
        dump_scan_json();
        return 0;
    }

    test_ssid_validation();
    test_password_validation();
    test_private_ipv4_validation();
    test_consttime_and_cookies();
    test_url_decode_and_form();
    test_scan_json_formatter();

    printf("test_softap_provision_rules: ALL PASSED\n");
    return 0;
}
