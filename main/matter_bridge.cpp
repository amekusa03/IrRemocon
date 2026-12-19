/*
 * matter_bridge.cpp
 * ESP-Matter Bridge (Aggregator + 動的 Bridged Endpoints)
 *
 * - Google Home からの On/Off 操作を受け取り、対応する学習済み IR 信号を送信する
 * - 物理リモコンからの IR 信号受信時に、対象デバイスの Matter On/Off ステータスを反転・同期する
 * - Wi-Fi IP 取得後に HTTP Web UI サーバーおよび mDNS サービスを起動する
 */

#include "matter_bridge.h"
#include "http_server.h"
#include "ir_storage.h"

#include <stdio.h>
#include <string.h>

#include <esp_err.h>
#include <esp_log.h>
#include <esp_netif.h>
#include <esp_timer.h>
#include <mdns.h>

#include <esp_matter.h>
#include <esp_matter_bridge.h>
#include <platform/PlatformManager.h>

static const char *TAG = "matter_bridge";

using namespace esp_matter;
using namespace esp_matter::attribute;
using namespace esp_matter::endpoint;
using namespace chip::app::Clusters;

typedef struct {
    char                     dev_id[16];
    uint16_t                 endpoint_id;
    esp_matter_bridge::device_t *bridge_dev;
} bridge_entry_t;

static node_t         *s_node = nullptr;
static uint16_t        s_aggregator_ep_id = 0;
static bridge_entry_t  s_entries[IR_STORAGE_MAX_DEVICES];
static bool            s_http_started = false;
static bool            s_mdns_delegated = false;

/* 物理リモコン連打・リピートフレーム抑止 */
static char    s_last_rx_dev[16] = {0};
static char    s_last_rx_cmd[16] = {0};
static int64_t s_last_rx_time_us = 0;
#define RX_DEBOUNCE_US  600000LL

static bridge_entry_t *find_entry_by_dev(const char *dev_id)
{
    if (!dev_id || !dev_id[0]) return nullptr;
    for (int i = 0; i < IR_STORAGE_MAX_DEVICES; i++) {
        if (s_entries[i].bridge_dev && strcmp(s_entries[i].dev_id, dev_id) == 0) {
            return &s_entries[i];
        }
    }
    return nullptr;
}

static bridge_entry_t *alloc_entry_slot(void)
{
    for (int i = 0; i < IR_STORAGE_MAX_DEVICES; i++) {
        if (!s_entries[i].bridge_dev) {
            memset(&s_entries[i], 0, sizeof(s_entries[i]));
            return &s_entries[i];
        }
    }
    return nullptr;
}

static uint32_t to_matter_device_type_id(ir_dev_type_t type)
{
    return (type == IR_DEV_ON_OFF_LIGHT)
           ? ESP_MATTER_ON_OFF_LIGHT_DEVICE_TYPE_ID
           : ESP_MATTER_ON_OFF_PLUG_IN_UNIT_DEVICE_TYPE_ID;
}

static void set_str_attr(cluster_t *cl, uint32_t attr_id, const char *str,
                         attribute_t *(*creator)(cluster_t *, char *, uint16_t))
{
    if (!cl || !str || !str[0]) return;
    char buf[33] = {0};
    strlcpy(buf, str, sizeof(buf));
    uint16_t len = (uint16_t)strlen(buf);
    if (len > 32) len = 32;

    attribute_t *attr = attribute::get(cl, attr_id);
    esp_matter_attr_val_t val = esp_matter_char_str(buf, len);
    if (attr) {
        attribute::set_val(attr, &val);
    } else if (creator) {
        creator(cl, buf, len);
    }
}

static void set_bridged_basic_info(endpoint_t *ep, const ir_device_t *dev)
{
    if (!ep || !dev) return;
    cluster_t *cl = cluster::get(ep, BridgedDeviceBasicInformation::Id);
    if (!cl) return;

    const char *label = (dev->name[0]) ? dev->name : dev->dev_id;
    set_str_attr(cl, BridgedDeviceBasicInformation::Attributes::NodeLabel::Id, label,
                 cluster::bridged_device_basic_information::attribute::create_node_label);
    set_str_attr(cl, BridgedDeviceBasicInformation::Attributes::ProductName::Id, label,
                 cluster::bridged_device_basic_information::attribute::create_product_name);

    char uid[33] = {0};
    snprintf(uid, sizeof(uid), "ir-%s", dev->dev_id);
    set_str_attr(cl, BridgedDeviceBasicInformation::Attributes::UniqueID::Id, uid,
                 cluster::bridged_device_basic_information::attribute::create_unique_id);

    attribute_t *reach = attribute::get(cl, BridgedDeviceBasicInformation::Attributes::Reachable::Id);
    if (reach) {
        esp_matter_attr_val_t rval = esp_matter_bool(true);
        attribute::set_val(reach, &rval);
    }
}

static esp_err_t bridge_device_type_cb(endpoint_t *ep, uint32_t device_type_id, void *priv_data)
{
    (void)priv_data;
    switch (device_type_id) {
    case ESP_MATTER_ON_OFF_LIGHT_DEVICE_TYPE_ID: {
        on_off_light::config_t cfg;
        cfg.on_off_lighting.start_up_on_off = nullptr;
        return on_off_light::add(ep, &cfg);
    }
    case ESP_MATTER_ON_OFF_PLUG_IN_UNIT_DEVICE_TYPE_ID: {
        on_off_plug_in_unit::config_t cfg;
        cfg.on_off_lighting.start_up_on_off = nullptr;
        return on_off_plug_in_unit::add(ep, &cfg);
    }
    default:
        ESP_LOGE(TAG, "Unsupported bridged device type: 0x%08lx", (unsigned long)device_type_id);
        return ESP_ERR_INVALID_ARG;
    }
}

static void start_http_and_mdns_once(void)
{
    if (!s_http_started) {
        http_server_start();
        s_http_started = true;
    }

    esp_netif_t *netif = esp_netif_get_handle_from_ifkey("WIFI_STA_DEF");
    if (netif) {
        esp_netif_ip_info_t ip_info;
        if (esp_netif_get_ip_info(netif, &ip_info) == ESP_OK && ip_info.ip.addr != 0) {
#ifdef CONFIG_IR_MDNS_HOSTNAME
            const char *host = CONFIG_IR_MDNS_HOSTNAME;
#else
            const char *host = "ir-remocon";
#endif
            mdns_ip_addr_t addr_item = {};
            addr_item.addr.type = ESP_IPADDR_TYPE_V4;
            addr_item.addr.u_addr.ip4 = ip_info.ip;

            /* Matter の MAC ベースホスト名を上書きせず、delegate hostname として ir-remocon.local を併設 */
            mdns_init();
            if (!s_mdns_delegated) {
                esp_err_t m_err = mdns_delegate_hostname_add(host, &addr_item);
                if (m_err == ESP_OK) {
                    esp_err_t s_err = mdns_service_add_for_host("IR-Remocon WebUI", "_http", "_tcp", host, 80, NULL, 0);
                    s_mdns_delegated = true;
                    ESP_LOGI(TAG, "mDNS alias ready: http://%s.local/ (svc=%s)", host, esp_err_to_name(s_err));
                } else {
                    ESP_LOGW(TAG, "mdns_delegate_hostname_add(%s) failed: %s", host, esp_err_to_name(m_err));
                }
            } else {
                mdns_delegate_hostname_set_address(host, &addr_item);
            }
            ESP_LOGI(TAG, "Web UI ready: http://" IPSTR "/ (or http://%s.local/)", IP2STR(&ip_info.ip), host);
        }
    }
}

static void app_event_cb(const ChipDeviceEvent *event, intptr_t arg)
{
    (void)arg;
    switch (event->Type) {
    case chip::DeviceLayer::DeviceEventType::kInterfaceIpAddressChanged:
        ESP_LOGI(TAG, "Wi-Fi IP address ready");
        start_http_and_mdns_once();
        break;
    case chip::DeviceLayer::DeviceEventType::kCommissioningComplete:
        ESP_LOGI(TAG, "Matter commissioning complete");
        start_http_and_mdns_once();
        break;
    case chip::DeviceLayer::DeviceEventType::kCommissioningWindowOpened:
        ESP_LOGI(TAG, "Matter commissioning window opened (ready for Google Home pairing)");
        break;
    case chip::DeviceLayer::DeviceEventType::kCommissioningWindowClosed:
        ESP_LOGI(TAG, "Matter commissioning window closed");
        break;
    default:
        break;
    }
}

static esp_err_t app_identification_cb(identification::callback_type_t type, uint16_t endpoint_id,
                                       uint8_t effect_id, uint8_t effect_variant, void *priv_data)
{
    (void)type;
    (void)effect_id;
    (void)effect_variant;
    (void)priv_data;
    ESP_LOGI(TAG, "Identify requested on endpoint %u", endpoint_id);
    return ESP_OK;
}

static esp_err_t app_attribute_update_cb(attribute::callback_type_t type, uint16_t endpoint_id,
                                         uint32_t cluster_id, uint32_t attribute_id,
                                         esp_matter_attr_val_t *val, void *priv_data)
{
    (void)priv_data;
    if (type != PRE_UPDATE) {
        return ESP_OK;
    }

    if (cluster_id == OnOff::Id && attribute_id == OnOff::Attributes::OnOff::Id && val) {
        const ir_device_t *dev = ir_storage_find_by_endpoint(endpoint_id);
        if (dev) {
            bool turn_on = val->val.b;
            ESP_LOGI(TAG, "Matter -> IR TX: dev='%s' ep=%u state=%s",
                     dev->dev_id, endpoint_id, turn_on ? "ON" : "OFF");
            ir_storage_set_power_state(dev->dev_id, turn_on);
            esp_err_t err = ir_storage_send_power(dev->dev_id, turn_on);
            if (err != ESP_OK) {
                ESP_LOGW(TAG, "No power IR learned yet for '%s' (learn 'on'/'off' or 'toggle')", dev->dev_id);
            }
        }
    }
    return ESP_OK;
}

static esp_err_t create_endpoint_for_device(const ir_device_t *dev)
{
    if (!s_node || s_aggregator_ep_id == 0 || !dev) return ESP_ERR_INVALID_STATE;

    bridge_entry_t *slot = alloc_entry_slot();
    if (!slot) return ESP_ERR_NO_MEM;

    chip::DeviceLayer::PlatformMgr().LockChipStack();
    esp_matter_bridge::device_t *bdev = esp_matter_bridge::create_device(
        s_node, s_aggregator_ep_id, to_matter_device_type_id(dev->type), nullptr);
    if (!bdev) {
        chip::DeviceLayer::PlatformMgr().UnlockChipStack();
        return ESP_FAIL;
    }

    uint16_t ep_id = endpoint::get_id(bdev->endpoint);
    strlcpy(slot->dev_id, dev->dev_id, sizeof(slot->dev_id));
    slot->endpoint_id = ep_id;
    slot->bridge_dev = bdev;

    set_bridged_basic_info(bdev->endpoint, dev);
    chip::DeviceLayer::PlatformMgr().UnlockChipStack();

    /* endpoint::enable() が Data Model 登録と PartsList 変更通知を行う (内部で ChipStackLock を取得するためロック外で呼ぶ) */
    esp_err_t en_err = endpoint::enable(bdev->endpoint);
    if (en_err != ESP_OK) {
        ESP_LOGE(TAG, "endpoint::enable(%u) failed: %s", ep_id, esp_err_to_name(en_err));
    }

    ir_storage_set_endpoint(dev->dev_id, ep_id);

    chip::DeviceLayer::PlatformMgr().LockChipStack();
    esp_matter_attr_val_t val = esp_matter_bool(dev->power_state);
    attribute::report(ep_id, OnOff::Id, OnOff::Attributes::OnOff::Id, &val);
    chip::DeviceLayer::PlatformMgr().UnlockChipStack();

    ESP_LOGI(TAG, "Created & enabled Bridged Endpoint %u for '%s' (%s)", ep_id, dev->dev_id, dev->name);
    return ESP_OK;
}

static void resume_and_sync_endpoints(void)
{
    uint16_t ep_ids[MAX_BRIDGED_DEVICE_COUNT];
    for (size_t i = 0; i < MAX_BRIDGED_DEVICE_COUNT; i++) {
        ep_ids[i] = chip::kInvalidEndpointId;
    }
    esp_matter_bridge::get_bridged_endpoint_ids(ep_ids);

    /* 1) esp_matter_bridge の NVS に残っている既存 Bridged Endpoint を復元して有効化 */
    for (size_t i = 0; i < MAX_BRIDGED_DEVICE_COUNT; i++) {
        if (ep_ids[i] == chip::kInvalidEndpointId) continue;

        chip::DeviceLayer::PlatformMgr().LockChipStack();
        esp_matter_bridge::device_t *bdev = esp_matter_bridge::resume_device(s_node, ep_ids[i], nullptr);
        if (!bdev) {
            chip::DeviceLayer::PlatformMgr().UnlockChipStack();
            continue;
        }

        const ir_device_t *dev = ir_storage_find_by_endpoint(ep_ids[i]);
        if (!dev) {
            /* ir_storage から消えている孤立 Endpoint は掃除 */
            esp_matter_bridge::remove_device(bdev);
            chip::DeviceLayer::PlatformMgr().UnlockChipStack();
            continue;
        }

        bridge_entry_t *slot = alloc_entry_slot();
        if (slot) {
            strlcpy(slot->dev_id, dev->dev_id, sizeof(slot->dev_id));
            slot->endpoint_id = ep_ids[i];
            slot->bridge_dev = bdev;
        }
        set_bridged_basic_info(bdev->endpoint, dev);
        bool power_state = dev->power_state;
        char dev_id_copy[16];
        char name_copy[32];
        strlcpy(dev_id_copy, dev->dev_id, sizeof(dev_id_copy));
        strlcpy(name_copy, dev->name, sizeof(name_copy));
        chip::DeviceLayer::PlatformMgr().UnlockChipStack();

        /* resume_device() では enabled=false のままなので必ず endpoint::enable() を呼ぶ */
        esp_err_t en_err = endpoint::enable(bdev->endpoint);
        if (en_err != ESP_OK) {
            ESP_LOGE(TAG, "endpoint::enable(%u) on resume failed: %s", ep_ids[i], esp_err_to_name(en_err));
        }

        chip::DeviceLayer::PlatformMgr().LockChipStack();
        esp_matter_attr_val_t val = esp_matter_bool(power_state);
        attribute::report(ep_ids[i], OnOff::Id, OnOff::Attributes::OnOff::Id, &val);
        chip::DeviceLayer::PlatformMgr().UnlockChipStack();

        ESP_LOGI(TAG, "Resumed & enabled Bridged Endpoint %u for '%s' (%s)", ep_ids[i], dev_id_copy, name_copy);
    }

    /* 2) ir_storage に未ブリッジのデバイスがあれば追加 */
    ir_device_t devs[IR_STORAGE_MAX_DEVICES];
    size_t count = ir_storage_get_devices(devs, IR_STORAGE_MAX_DEVICES);
    for (size_t i = 0; i < count; i++) {
        if (!find_entry_by_dev(devs[i].dev_id)) {
            create_endpoint_for_device(&devs[i]);
        }
    }
}

extern "C" esp_err_t matter_bridge_start(void)
{
    memset(s_entries, 0, sizeof(s_entries));

    node::config_t node_config;
    s_node = node::create(&node_config, app_attribute_update_cb, app_identification_cb);
    if (!s_node) {
        ESP_LOGE(TAG, "Failed to create Matter node");
        return ESP_FAIL;
    }

    aggregator::config_t agg_cfg;
    endpoint_t *agg = aggregator::create(s_node, &agg_cfg, ENDPOINT_FLAG_NONE, nullptr);
    if (!agg) {
        ESP_LOGE(TAG, "Failed to create aggregator endpoint");
        return ESP_FAIL;
    }
    s_aggregator_ep_id = endpoint::get_id(agg);
    ESP_LOGI(TAG, "Matter Aggregator created on endpoint %u", s_aggregator_ep_id);

    esp_err_t err = esp_matter::start(app_event_cb);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "esp_matter::start failed: %d", err);
        return err;
    }

    err = esp_matter_bridge::initialize(s_node, bridge_device_type_cb);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "esp_matter_bridge::initialize failed: %d", err);
        return err;
    }

    /* 初回起動時はサンプルとして照明2台 ("light1", "light2") が未登録なら登録してもよいが、
       Web UI / API から自由に追加できるよう NVS の既存定義のみ復元する */
    resume_and_sync_endpoints();
    return ESP_OK;
}

extern "C" esp_err_t matter_bridge_add_device(const char *dev_id, const char *name, ir_dev_type_t type)
{
    if (!dev_id || !dev_id[0]) return ESP_ERR_INVALID_ARG;

    const ir_device_t *existing = ir_storage_find_device(dev_id);
    bool cur_state = existing ? existing->power_state : false;
    uint16_t cur_ep = existing ? existing->endpoint_id : 0;

    esp_err_t err = ir_storage_upsert_device(dev_id, name, type, cur_ep, cur_state);
    if (err != ESP_OK) return err;

    const ir_device_t *saved = ir_storage_find_device(dev_id);
    if (!saved) return ESP_FAIL;

    bridge_entry_t *entry = find_entry_by_dev(dev_id);
    if (entry) {
        chip::DeviceLayer::PlatformMgr().LockChipStack();
        set_bridged_basic_info(entry->bridge_dev->endpoint, saved);
        chip::DeviceLayer::PlatformMgr().UnlockChipStack();
        return ESP_OK;
    }
    return create_endpoint_for_device(saved);
}

extern "C" esp_err_t matter_bridge_remove_device(const char *dev_id)
{
    if (!dev_id || !dev_id[0]) return ESP_ERR_INVALID_ARG;

    chip::DeviceLayer::PlatformMgr().LockChipStack();
    bridge_entry_t *entry = find_entry_by_dev(dev_id);
    if (entry && entry->bridge_dev) {
        esp_matter_bridge::remove_device(entry->bridge_dev);
        memset(entry, 0, sizeof(*entry));
    }
    chip::DeviceLayer::PlatformMgr().UnlockChipStack();

    return ir_storage_delete_device(dev_id);
}

extern "C" void matter_bridge_sync_state(const char *dev_id, bool power_on)
{
    const ir_device_t *dev = ir_storage_find_device(dev_id);
    if (!dev) return;

    ir_storage_set_power_state(dev_id, power_on);
    if (dev->endpoint_id == 0) return;

    chip::DeviceLayer::PlatformMgr().LockChipStack();
    esp_matter_attr_val_t val = esp_matter_bool(power_on);
    attribute::report(dev->endpoint_id, OnOff::Id, OnOff::Attributes::OnOff::Id, &val);
    chip::DeviceLayer::PlatformMgr().UnlockChipStack();
}

extern "C" void matter_bridge_on_ir_received(const uint16_t *pattern, size_t len)
{
    char dev_id[16] = {0};
    char cmd_name[16] = {0};
    if (!ir_storage_match_rx(pattern, len, dev_id, sizeof(dev_id), cmd_name, sizeof(cmd_name))) {
        return;
    }

    int64_t now = esp_timer_get_time();
    if (strcmp(s_last_rx_dev, dev_id) == 0 &&
        strcmp(s_last_rx_cmd, cmd_name) == 0 &&
        (now - s_last_rx_time_us) < RX_DEBOUNCE_US) {
        /* 物理リモコン長押しによる連続リピートを無視 */
        return;
    }
    strlcpy(s_last_rx_dev, dev_id, sizeof(s_last_rx_dev));
    strlcpy(s_last_rx_cmd, cmd_name, sizeof(s_last_rx_cmd));
    s_last_rx_time_us = now;

    const ir_device_t *dev = ir_storage_find_device(dev_id);
    if (!dev) return;

    bool new_state = dev->power_state;
    if (strcmp(cmd_name, "toggle") == 0 || strcmp(cmd_name, "power") == 0) {
        new_state = !dev->power_state;
    } else if (strcmp(cmd_name, "on") == 0) {
        new_state = true;
    } else if (strcmp(cmd_name, "off") == 0) {
        new_state = false;
    } else {
        ESP_LOGI(TAG, "Passive RX matched non-power cmd %s/%s", dev_id, cmd_name);
        return;
    }

    ESP_LOGI(TAG, "Passive RX sync: %s/%s -> %s (ep=%u)",
             dev_id, cmd_name, new_state ? "ON" : "OFF", dev->endpoint_id);
    matter_bridge_sync_state(dev_id, new_state);
}

extern "C" void matter_bridge_factory_reset(void)
{
    ESP_LOGW(TAG, "Executing Matter factory reset...");
    esp_matter::factory_reset();
}
