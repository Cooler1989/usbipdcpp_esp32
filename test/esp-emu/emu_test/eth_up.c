#include "esp_eth.h"
#include "esp_eth_netif_glue.h"
#include "esp_netif.h"
#include "esp_event.h"
#include "esp_log.h"
static const char *TAG = "emu_eth";
static void on_ip(void *a, esp_event_base_t b, int32_t id, void *d) {
    ip_event_got_ip_t *e = d; ESP_LOGI(TAG, "ETH got ip " IPSTR, IP2STR(&e->ip_info.ip));
}
void emu_eth_start(void) {
    esp_netif_config_t nc = ESP_NETIF_DEFAULT_ETH();
    esp_netif_t *n = esp_netif_new(&nc);
    eth_mac_config_t mc = ETH_MAC_DEFAULT_CONFIG();
    eth_phy_config_t pc = ETH_PHY_DEFAULT_CONFIG();
    pc.phy_addr = ESP_ETH_PHY_ADDR_AUTO; pc.reset_gpio_num = 51;
    eth_esp32_emac_config_t ec = ETH_ESP32_EMAC_DEFAULT_CONFIG();
    esp_eth_mac_t *mac = esp_eth_mac_new_esp32(&ec, &mc);
    esp_eth_phy_t *phy = esp_eth_phy_new_ip101(&pc);
    esp_eth_config_t cfg = ETH_DEFAULT_CONFIG(mac, phy);
    esp_eth_handle_t h = NULL;
    ESP_ERROR_CHECK(esp_eth_driver_install(&cfg, &h));
    ESP_ERROR_CHECK(esp_netif_attach(n, esp_eth_new_netif_glue(h)));
    ESP_ERROR_CHECK(esp_event_handler_register(IP_EVENT, IP_EVENT_ETH_GOT_IP, on_ip, NULL));
    ESP_ERROR_CHECK(esp_eth_start(h));
    ESP_LOGI(TAG, "EMAC started");
}
