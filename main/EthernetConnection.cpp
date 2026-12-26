#include "EthernetConnection.h"

#include <esp_log.h>

#include "sdkconfig.h"

#if CONFIG_USBIPD_ETH_ENABLE
#include <esp_eth.h>
#endif

const char *EthernetConnection::TAG = "EthernetConnection";

EthernetConnection &EthernetConnection::instance()
{
    static EthernetConnection connection;
    return connection;
}

std::string EthernetConnection::ip_str() const
{
    esp_netif_t *netif = netif_.load();
    esp_netif_ip_info_t ip_info{};
    if (netif == nullptr || !link_up_.load() ||
        esp_netif_get_ip_info(netif, &ip_info) != ESP_OK || ip_info.ip.addr == 0) {
        return {};
    }
    char buf[16] = {};
    esp_ip4addr_ntoa(&ip_info.ip, buf, sizeof(buf));
    return buf;
}

bool EthernetConnection::is_connected() const
{
    return !ip_str().empty();
}

#if CONFIG_USBIPD_ETH_ENABLE

void EthernetConnection::event_handler(void *arg, esp_event_base_t event_base,
                                       int32_t event_id, void *event_data)
{
    auto *self = static_cast<EthernetConnection *>(arg);
    if (event_base == ETH_EVENT && event_id == ETHERNET_EVENT_CONNECTED) {
        self->link_up_.store(true);
        ESP_LOGI(TAG, "网线已连接，等待 DHCP 分配地址");
    }
    else if (event_base == ETH_EVENT && event_id == ETHERNET_EVENT_DISCONNECTED) {
        self->link_up_.store(false);
        ESP_LOGW(TAG, "网线已断开");
    }
    else if (event_base == IP_EVENT && event_id == IP_EVENT_ETH_GOT_IP && event_data != nullptr) {
        auto *event = static_cast<ip_event_got_ip_t *>(event_data);
        ESP_LOGI(TAG, "ETH got ip:" IPSTR, IP2STR(&event->ip_info.ip));
    }
}

esp_err_t EthernetConnection::start()
{
    // RMII 数据/时钟脚用 IDF 给 P4 的默认值（官方 EV 板的接法，50MHz 时钟由 PHY 提供）
    eth_esp32_emac_config_t emac_config = ETH_ESP32_EMAC_DEFAULT_CONFIG();
    emac_config.smi_gpio.mdc_num = CONFIG_USBIPD_ETH_MDC_GPIO;
    emac_config.smi_gpio.mdio_num = CONFIG_USBIPD_ETH_MDIO_GPIO;
    const eth_mac_config_t mac_config = ETH_MAC_DEFAULT_CONFIG();
    eth_phy_config_t phy_config = ETH_PHY_DEFAULT_CONFIG();
    phy_config.phy_addr = CONFIG_USBIPD_ETH_PHY_ADDR;
    phy_config.reset_gpio_num = CONFIG_USBIPD_ETH_PHY_RST_GPIO;

    esp_eth_mac_t *mac = esp_eth_mac_new_esp32(&emac_config, &mac_config);
    esp_eth_phy_t *phy = esp_eth_phy_new_ip101(&phy_config);
    esp_eth_handle_t handle = nullptr;
    esp_eth_netif_glue_handle_t glue = nullptr;
    esp_netif_t *netif = nullptr;

    // 任何一步失败都把已创建的东西拆掉：没有以太网的板子也跑同一份固件，
    // 不能为它白占内部 RAM（DMA 缓冲），更不能像 WiFi 那样 abort
    auto fail = [&](const char *step, esp_err_t err) {
        ESP_LOGW(TAG, "以太网不可用（%s: %s）。板上没有以太网可忽略，否则检查 Kconfig 里的引脚和 PHY 地址",
                 step, esp_err_to_name(err));
        esp_event_handler_unregister(ETH_EVENT, ESP_EVENT_ANY_ID, &event_handler);
        esp_event_handler_unregister(IP_EVENT, IP_EVENT_ETH_GOT_IP, &event_handler);
        if (glue != nullptr) {
            esp_eth_del_netif_glue(glue);
        }
        if (netif != nullptr) {
            esp_netif_destroy(netif);
        }
        if (handle != nullptr) {
            esp_eth_driver_uninstall(handle);
        }
        if (phy != nullptr) {
            phy->del(phy);
        }
        if (mac != nullptr) {
            mac->del(mac);
        }
        return err;
    };

    if (mac == nullptr || phy == nullptr) {
        return fail("创建 MAC/PHY", ESP_ERR_NO_MEM);
    }
    const esp_eth_config_t eth_config = ETH_DEFAULT_CONFIG(mac, phy);
    // 板上没有 PHY 时在这一步失败：读不到 PHY，或等不到它提供的 RMII 时钟
    esp_err_t err = esp_eth_driver_install(&eth_config, &handle);
    if (err != ESP_OK) {
        return fail("初始化 PHY", err);
    }

    const esp_netif_config_t netif_config = ESP_NETIF_DEFAULT_ETH();
    netif = esp_netif_new(&netif_config);
    glue = esp_eth_new_netif_glue(handle);
    if (netif == nullptr || glue == nullptr) {
        return fail("创建 netif", ESP_ERR_NO_MEM);
    }
    if ((err = esp_netif_attach(netif, glue)) != ESP_OK) {
        return fail("挂接 netif", err);
    }
    if ((err = esp_event_handler_register(ETH_EVENT, ESP_EVENT_ANY_ID, &event_handler, this)) != ESP_OK ||
        (err = esp_event_handler_register(IP_EVENT, IP_EVENT_ETH_GOT_IP, &event_handler, this)) != ESP_OK) {
        return fail("注册事件", err);
    }
    if ((err = esp_eth_start(handle)) != ESP_OK) {
        return fail("启动", err);
    }
    netif_.store(netif);
    ESP_LOGI(TAG, "以太网已启动，插上网线后自动取地址");
    return ESP_OK;
}

#else

void EthernetConnection::event_handler(void *, esp_event_base_t, int32_t, void *) {}

esp_err_t EthernetConnection::start()
{
    return ESP_OK;
}

#endif
