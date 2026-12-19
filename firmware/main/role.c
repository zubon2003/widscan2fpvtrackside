#include "role.h"

#include <ctype.h>
#include <stdio.h>
#include <string.h>
#include "config.h"
#include "esp_log.h"
#include "nvs.h"

static const char *TAG = "role";
static int s_role = WS2TRACKSIDE_ROLE_PRIMARY;
static char s_prefix[WS2TRACKSIDE_PREFIX_MAX + 1] = HOSTNAME_PREFIX;
static char s_host[WS2TRACKSIDE_PREFIX_MAX + 16];
static char s_name[16] = "Primary";

bool ws2trackside_prefix_valid(const char *p)
{
    const size_t n = p ? strlen(p) : 0;
    if (n < 1 || n > WS2TRACKSIDE_PREFIX_MAX || p[0] == '-' || p[n - 1] == '-') return false;
    for (size_t i = 0; i < n; ++i)
        if (!(islower((unsigned char)p[i]) || isdigit((unsigned char)p[i]) || p[i] == '-')) return false;
    return true;
}

void ws2trackside_role_load(void)
{
    nvs_handle_t h;
    int32_t v = 0;
    char p[WS2TRACKSIDE_PREFIX_MAX + 1] = "";
    if (nvs_open(NVS_NAMESPACE, NVS_READONLY, &h) == ESP_OK) {
        if (nvs_get_i32(h, "role", &v) != ESP_OK) v = 0;
        size_t len = sizeof p;
        if (nvs_get_str(h, "prefix", p, &len) != ESP_OK) p[0] = 0;
        nvs_close(h);
    }
    s_role = (v >= 0 && v <= WS2TRACKSIDE_ROLE_MAX_SPLIT) ? (int)v : WS2TRACKSIDE_ROLE_PRIMARY;
    snprintf(s_prefix, sizeof s_prefix, "%s", ws2trackside_prefix_valid(p) ? p : HOSTNAME_PREFIX);
    if (s_role == WS2TRACKSIDE_ROLE_PRIMARY) {
        snprintf(s_host, sizeof s_host, "%s-primary", s_prefix);
        snprintf(s_name, sizeof s_name, "Primary");
    } else {
        snprintf(s_host, sizeof s_host, "%s-split%d", s_prefix, s_role);
        snprintf(s_name, sizeof s_name, "Split %d", s_role);
    }
    ESP_LOGI(TAG, "%s (%s.local)", s_name, s_host);
}

int ws2trackside_role(void) { return s_role; }
bool ws2trackside_is_split(void) { return s_role != WS2TRACKSIDE_ROLE_PRIMARY; }
const char *ws2trackside_prefix(void) { return s_prefix; }
const char *ws2trackside_hostname(void) { return s_host; }
const char *ws2trackside_role_name(void) { return s_name; }

bool ws2trackside_role_save(int role, const char *prefix)
{
    if (role < 0 || role > WS2TRACKSIDE_ROLE_MAX_SPLIT) return false;
    if (prefix && !ws2trackside_prefix_valid(prefix)) return false;
    nvs_handle_t h;
    if (nvs_open(NVS_NAMESPACE, NVS_READWRITE, &h) != ESP_OK) return false;
    bool ok = nvs_set_i32(h, "role", role) == ESP_OK;
    if (ok && prefix) ok = nvs_set_str(h, "prefix", prefix) == ESP_OK;
    ok = ok && nvs_commit(h) == ESP_OK;
    nvs_close(h);
    return ok;
}
