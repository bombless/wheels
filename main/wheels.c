#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_event.h"
#include "esp_log.h"
#include "esp_system.h"
#include "nvs_flash.h"
#include "esp_wifi.h"
#include "esp_netif.h"
#include "esp_http_server.h"
#include "lwip/inet.h"
#include "driver/gpio.h"

static const char *TAG = "car";

// ====== Wi-Fi SoftAP ======
#define AP_SSID     "ESP32-Car"
#define AP_PASS     "12345678"
#define AP_CHANNEL  1
#define AP_MAX_CONN 2
#define AP_IP1 1
#define AP_IP2 1
#define AP_IP3 1
#define AP_IP4 1

// ====== 继电器引脚（左=23，右=22）======
#define L_RELAY GPIO_NUM_23
#define R_RELAY GPIO_NUM_22
// 低电平触发模块：ON=0；若是高电平触发改为 1
#define RELAY_ON_LEVEL 1

static httpd_handle_t s_httpd = NULL;

static const char index_html[] =
"<!doctype html><html><head><meta name='viewport' content='width=device-width,initial-scale=1'>"
"<meta charset='utf-8'>"
"<title>ESP32 Car</title>"
"<style>body{font-family:sans-serif;margin:16px}.btn{padding:10px 14px;margin:6px;border:0;border-radius:8px;background:#1976d2;color:#fff}"
".stop{background:#d32f2f}.card{border:1px solid #ddd;padding:12px;border-radius:10px;margin-bottom:12px}</style></head><body>"
"<h2>ESP32 小车控制（继电器开/关）</h2>"
"<script>c=(s,o,e)=>{fetch(`/motor?side=${s}&on=${o}`);o?e.classList.add('active'):e.classList.remove('active')}</script>"
"<button class='direction card card-left'  ontouchstart=c('L',1,L) onmousedown=c('L',1,L) ontouchend=c('L',0,L) onmouseup=c('L',0,L)><h3>左电机</h3>"
"</button>"
"<button class='direction card card-right' ontouchstart=c('R',1,R) onmousedown=c('R',1,R) ontouchend=c('R',0,R) onmouseup=c('R',0,R)><h3>右电机</h3>"
"</button>"
"<script>L=document.querySelector('.card-left');R=document.querySelector('.card-right');</script>"
"<button class='card btn stop' onclick=\"fetch('/motor?side=ALL&on=0')\">全部关闭</button>"
"<style>.card.active{background:pink}.direction{width:48%;background:white}</style>"
"</body></html>";

static inline void relay_write(gpio_num_t pin, bool on)
{
    gpio_set_level(pin, on ? RELAY_ON_LEVEL : !RELAY_ON_LEVEL);
}

static esp_err_t root_get_handler(httpd_req_t *req)
{
    httpd_resp_set_type(req, "text/html");
    return httpd_resp_send(req, index_html, HTTPD_RESP_USE_STRLEN);
}

static esp_err_t motor_handler(httpd_req_t *req)
{
    char query[64] = {0};
    httpd_req_get_url_query_str(req, query, sizeof(query));

    char side[8] = {0}, on_s[8] = {0};
    httpd_query_key_value(query, "side", side, sizeof(side));
    httpd_query_key_value(query, "on",   on_s,  sizeof(on_s));
    bool on = (strcmp(on_s, "1") == 0 || strcasecmp(on_s, "true") == 0);

    if (strcmp(side, "L") == 0) {
        relay_write(L_RELAY, on);
        ESP_LOGI(TAG, "L %s", on ? "ON" : "OFF");
    } else if (strcmp(side, "R") == 0) {
        relay_write(R_RELAY, on);
        ESP_LOGI(TAG, "R %s", on ? "ON" : "OFF");
    } else if (strcmp(side, "ALL") == 0) {
        relay_write(L_RELAY, false);
        relay_write(R_RELAY, false);
    }
    httpd_resp_set_type(req, "text/plain");
    return httpd_resp_sendstr(req, "OK");
}

static void start_http_server(void)
{
    httpd_config_t cfg = HTTPD_DEFAULT_CONFIG();
    cfg.server_port = 80; cfg.lru_purge_enable = true;
    if (httpd_start(&s_httpd, &cfg) == ESP_OK) {
        httpd_uri_t root = { .uri="/", .method=HTTP_GET, .handler=root_get_handler };
        httpd_uri_t motor= { .uri="/motor", .method=HTTP_GET, .handler=motor_handler };
        httpd_register_uri_handler(s_httpd, &root);
        httpd_register_uri_handler(s_httpd, &motor);
        ESP_LOGI(TAG, "HTTP server started");
    }
}

static void init_relays(void)
{
    gpio_config_t io = {
        .pin_bit_mask = (1ULL<<L_RELAY) | (1ULL<<R_RELAY),
        .mode = GPIO_MODE_OUTPUT,
        .pull_up_en = 0,
        .pull_down_en = 0,
        .intr_type = GPIO_INTR_DISABLE
    };
    gpio_config(&io);
    relay_write(L_RELAY, false);
    relay_write(R_RELAY, false);
}

static void init_wifi_softap(void)
{
    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());
    esp_netif_t *ap_netif = esp_netif_create_default_wifi_ap();

    // 固定 IP 1.1.1.1
    esp_netif_ip_info_t ip_info;
    IP4_ADDR(&ip_info.ip,      AP_IP1, AP_IP2, AP_IP3, AP_IP4);
    IP4_ADDR(&ip_info.gw,      AP_IP1, AP_IP2, AP_IP3, AP_IP4);
    IP4_ADDR(&ip_info.netmask, 255, 255, 255, 0);
    esp_netif_dhcps_stop(ap_netif);
    esp_netif_set_ip_info(ap_netif, &ip_info);
    esp_netif_dhcps_start(ap_netif);

    wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&cfg));
    ESP_ERROR_CHECK(esp_wifi_set_storage(WIFI_STORAGE_RAM));

    wifi_config_t ap_cfg = {0};
    strcpy((char*)ap_cfg.ap.ssid, AP_SSID);
    strcpy((char*)ap_cfg.ap.password, AP_PASS);
    ap_cfg.ap.ssid_len = strlen(AP_SSID);
    ap_cfg.ap.channel = AP_CHANNEL;
    ap_cfg.ap.max_connection = AP_MAX_CONN;
    ap_cfg.ap.authmode = WIFI_AUTH_WPA2_PSK;
    ap_cfg.ap.pmf_cfg.required = false;
    if (strlen(AP_PASS) == 0) ap_cfg.ap.authmode = WIFI_AUTH_OPEN;

    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_AP));
    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_AP, &ap_cfg));
    ESP_ERROR_CHECK(esp_wifi_start());

    ESP_LOGI(TAG, "SoftAP started. SSID:%s PASS:%s IP:%d.%d.%d.%d",
             AP_SSID, AP_PASS, AP_IP1, AP_IP2, AP_IP3, AP_IP4);
}

void app_main(void)
{
    esp_err_t ret = nvs_flash_init();
    if (ret == ESP_ERR_NVS_NO_FREE_PAGES || ret == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        nvs_flash_erase(); nvs_flash_init();
    }
    init_relays();
    init_wifi_softap();
    start_http_server();

    while (1) vTaskDelay(pdMS_TO_TICKS(1000));
}
