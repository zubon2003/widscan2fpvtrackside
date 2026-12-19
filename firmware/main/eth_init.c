// Waveshare ESP32-P4-ETH(-PoE) の Ethernet 初期化 (IP101GRI, RMII)
#include <string.h>
#include "esp_eth.h"
#include "esp_idf_version.h"
#if ESP_IDF_VERSION_MAJOR >= 6
#include "esp_eth_phy_ip101.h"   // v6.0 で espressif/ip101 コンポーネントに移動
#endif
#include "esp_netif.h"
#include "esp_event.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "mdns.h"
#include "config.h"
#include "role.h"

static const char *TAG = "eth";

#include "server.h"

// ---- アドレスの決め方 (config.h の DHCP_FALLBACK_MS / DHCP_RETRY_IDLE_MS) ----
// WAIT: DHCP で待っている  DHCP: DHCP のアドレス  LL: 169.254.x.x (DHCP は止めている)
typedef enum { NET_WAIT, NET_DHCP, NET_LL } net_mode_t;
static esp_netif_t *s_netif;
static volatile net_mode_t s_mode = NET_WAIT;
static volatile bool s_link;
static volatile int64_t s_since;   // 今の状態になった時刻 (WAIT はリンクアップか DHCP の再開から)

#if !USE_STATIC_IP
static void use_link_local(void)
{
    uint8_t mac[6];
    esp_netif_get_mac(s_netif, mac);
    esp_netif_dhcpc_stop(s_netif);
    esp_netif_ip_info_t ip;
    memset(&ip, 0, sizeof ip);
    // 169.254.0.x と 169.254.255.x は予約 (RFC 3927) なので 3 番目は 1〜254
    esp_netif_set_ip4_addr(&ip.ip, 169, 254, 1 + mac[4] % 254, mac[5]);
    esp_netif_set_ip4_addr(&ip.netmask, 255, 255, 0, 0);
    s_mode = NET_LL;
    s_since = esp_timer_get_time();
    esp_netif_set_ip_info(s_netif, &ip);   // IP_EVENT_ETH_GOT_IP が出る
}

static void restart_dhcp(void)
{
    s_mode = NET_WAIT;
    s_since = esp_timer_get_time();
    esp_netif_dhcpc_start(s_netif);   // アドレスは 0 に戻る
}

static void net_tick(void *arg)
{
    if (!s_link) return;
    const int64_t el = esp_timer_get_time() - s_since;
    if (s_mode == NET_WAIT && el >= DHCP_FALLBACK_MS * 1000LL) {
        ESP_LOGW(TAG, "no DHCP after %d ms, using link-local", DHCP_FALLBACK_MS);
        use_link_local();
    } else if (s_mode == NET_LL && el >= DHCP_RETRY_IDLE_MS * 1000LL && server_idle_ms() >= DHCP_RETRY_IDLE_MS) {
        ESP_LOGI(TAG, "idle on link-local, trying DHCP again");
        restart_dhcp();
    }
}
#endif

static void on_eth_event(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    if (id == ETHERNET_EVENT_CONNECTED) {
        ESP_LOGI(TAG, "Link up");
        s_since = esp_timer_get_time();
        s_link = true;
    }
    if (id == ETHERNET_EVENT_DISCONNECTED) {
        ESP_LOGW(TAG, "Link down");
        s_link = false;
        // 次のリンクアップは DHCP から (つなぎ先が変わっているかもしれない)
#if !USE_STATIC_IP
        if (s_mode == NET_LL) restart_dhcp();
        s_mode = NET_WAIT;
#endif
    }
}

static void on_got_ip(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    const ip_event_got_ip_t *e = (const ip_event_got_ip_t *)data;
#if !USE_STATIC_IP
    esp_netif_dhcp_status_t st;
    if (esp_netif_dhcpc_get_status(s_netif, &st) == ESP_OK && st == ESP_NETIF_DHCP_STARTED) s_mode = NET_DHCP;
#endif
    ESP_LOGI(TAG, "IP " IPSTR " (%s)  -> FPVTrackside: RotorHazard / host " IPSTR " (or %s.local) / port %d",
             IP2STR(&e->ip_info.ip), s_mode == NET_LL ? "link-local" : USE_STATIC_IP ? "static" : "DHCP",
             IP2STR(&e->ip_info.ip), ws2trackside_hostname(), HTTP_PORT);
}

static void on_lost_ip(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    ESP_LOGW(TAG, "IP lost");
#if !USE_STATIC_IP
    if (s_mode == NET_DHCP) {   // リースが切れた。DHCP はそのまま続くので、取れなければ 169.254 に落ちる
        s_mode = NET_WAIT;
        s_since = esp_timer_get_time();
    }
#endif
}

// mDNS: <ホスト名>.local (ws2ts-primary / ws2ts-split<N>、プレフィックスは変更可、role.c) で名前解決できるようにする。既定の ETH netif に自動で載る
static void mdns_start(void)
{
    if (mdns_init() != ESP_OK) {
        ESP_LOGW(TAG, "mDNS init failed");
        return;
    }
    mdns_hostname_set(ws2trackside_hostname());
    char inst[48];
    snprintf(inst, sizeof inst, "ws2trackside %s (Widscan58 to FPVTrackside)", ws2trackside_role_name());
    mdns_instance_name_set(inst);
    mdns_service_add(NULL, "_http", "_tcp", HTTP_PORT, NULL, 0);
    ESP_LOGI(TAG, "mDNS: %s.local", ws2trackside_hostname());
}

void eth_start(void)
{
    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());

    esp_netif_config_t ncfg = ESP_NETIF_DEFAULT_ETH();
    esp_netif_t *netif = esp_netif_new(&ncfg);
    s_netif = netif;
    esp_netif_set_hostname(netif, ws2trackside_hostname());

    eth_mac_config_t mac_config = ETH_MAC_DEFAULT_CONFIG();
    eth_esp32_emac_config_t emac = ETH_ESP32_EMAC_DEFAULT_CONFIG();
    emac.smi_gpio.mdc_num = ETH_MDC_GPIO;
    emac.smi_gpio.mdio_num = ETH_MDIO_GPIO;
    esp_eth_mac_t *mac = esp_eth_mac_new_esp32(&emac, &mac_config);

    eth_phy_config_t phy_config = ETH_PHY_DEFAULT_CONFIG();
    phy_config.phy_addr = ETH_PHY_ADDR;
    phy_config.reset_gpio_num = ETH_PHY_RST_GPIO;
    esp_eth_phy_t *phy = esp_eth_phy_new_ip101(&phy_config);

    esp_eth_config_t cfg = ETH_DEFAULT_CONFIG(mac, phy);
    esp_eth_handle_t h = NULL;
    ESP_ERROR_CHECK(esp_eth_driver_install(&cfg, &h));
    ESP_ERROR_CHECK(esp_netif_attach(netif, esp_eth_new_netif_glue(h)));

#if USE_STATIC_IP
    ESP_ERROR_CHECK(esp_netif_dhcpc_stop(netif));
    esp_netif_ip_info_t ip;
    memset(&ip, 0, sizeof ip);
    ip.ip.addr = esp_ip4addr_aton(STATIC_IP);
    ip.netmask.addr = esp_ip4addr_aton(STATIC_NETMASK);
    ip.gw.addr = esp_ip4addr_aton(STATIC_GW);
    ESP_ERROR_CHECK(esp_netif_set_ip_info(netif, &ip));
    ESP_LOGI(TAG, "Static IP %s", STATIC_IP);
#endif

    ESP_ERROR_CHECK(esp_event_handler_register(ETH_EVENT, ESP_EVENT_ANY_ID, on_eth_event, NULL));
    ESP_ERROR_CHECK(esp_event_handler_register(IP_EVENT, IP_EVENT_ETH_GOT_IP, on_got_ip, NULL));
    ESP_ERROR_CHECK(esp_event_handler_register(IP_EVENT, IP_EVENT_ETH_LOST_IP, on_lost_ip, NULL));
#if !USE_STATIC_IP
    const esp_timer_create_args_t ta = {.callback = net_tick, .name = "nettick"};
    esp_timer_handle_t t;
    ESP_ERROR_CHECK(esp_timer_create(&ta, &t));
    ESP_ERROR_CHECK(esp_timer_start_periodic(t, 1000000));
#endif
    mdns_start();
    ESP_ERROR_CHECK(esp_eth_start(h));
}
