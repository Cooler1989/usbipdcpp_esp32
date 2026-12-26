#pragma once

#include <atomic>
#include <cstdint>
#include <string>

#include <esp_err.h>
#include <esp_event.h>   // esp_event_base_t（事件回调签名用）
#include <esp_netif.h>   // esp_netif_t

/**
 * @brief 有线以太网（ESP32-P4 内部 EMAC + RMII PHY，DHCP 取地址）
 *
 * 与 WiFi 相互独立、可同时在线：usbip 与网页服务都绑定 0.0.0.0，哪个接口有
 * 地址就从哪个接口可达。引脚与 PHY 地址见 Kconfig 的 Usbipdcpp Ethernet
 * Configuration；没启用（含不带 EMAC 的 S3）时 start() 什么都不做。
 *
 * 单例：instance() 返回静态实例。
 */
class EthernetConnection
{
public:
    static EthernetConnection &instance();

    EthernetConnection(const EthernetConnection &) = delete;
    EthernetConnection &operator=(const EthernetConnection &) = delete;

    /**
     * @brief 启动以太网。须在 esp_netif_init 与默认事件循环创建之后调用。
     *        不等网线/DHCP；板上没有 PHY 时返回错误码并清理干净，不影响其它功能
     */
    esp_err_t start();

    /**
     * @brief 网线已连且已拿到地址
     */
    bool is_connected() const;

    /**
     * @brief 当前地址；未连接时为空串
     */
    std::string ip_str() const;

private:
    EthernetConnection() = default;

    // esp_event 回调（注册时 arg 传 this）：维护 link_up_，打印地址
    static void event_handler(void *arg, esp_event_base_t event_base,
                              int32_t event_id, void *event_data);

    // start() 全部成功后才写入；看门狗/httpd/REPL 任务会读，所以是原子的
    std::atomic<esp_netif_t *> netif_{nullptr};
    // 拔线后 netif 会把旧地址保留一段时间，单看地址会误报在线，得配合链路状态
    std::atomic_bool link_up_{false};

    static const char *TAG;
};
