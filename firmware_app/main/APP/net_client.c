/**
 * net_client.c —— 摄像头板网络上传（方案 1：全部 STA 连路由器）
 *
 * 设计要点：
 *   1. 不阻塞识别任务：AI 任务只做一次 PSRAM memcpy，编码/上传在独立任务里做。
 *   2. 按周期限流（默认 1.5s），不做 1Hz 连发。
 *   3. 报文补齐 v / request_id / domain / ts(ms)，服务端就不用猜牌种。
 *   4. 回包缓冲 512 字节，和固件 s_resp 的约定一致（服务端那边限 500）。
 */
#include "net_client.h"
#include "lwip/sockets.h"
#include "lwip/inet.h"
#include <string.h>

static char s_server[96] = BGA4E_SERVER_URL;
static void start_discovery(void);

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "esp_event.h"
#include "esp_heap_caps.h"
#include "esp_http_client.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "img_converters.h"
#include "mbedtls/base64.h"

static const char *TAG = "NET";

#define RESP_MAX 1536

static bool s_ready = false;
static char s_ip[16] = "0.0.0.0";
static SemaphoreHandle_t s_snap_sem = NULL;

/* 单帧快照（PSRAM），分区大小在第一次 publish 时按实际分辨率分配 */
static uint8_t *s_snap = NULL;
static size_t s_snap_cap = 0;
static size_t s_snap_len = 0;
static int s_snap_w = 0, s_snap_h = 0;
static char s_snap_domain[12] = "mahjong";
static bool s_snap_jpeg = false;
static volatile bool s_snap_busy = false;
static int64_t s_last_pub_us = 0;

static int s_last_status = -1;
static char s_resp[RESP_MAX];
static size_t s_resp_len = 0;

/* ------------------------------------------------------------------ WiFi */

static void wifi_event(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    if (base == WIFI_EVENT && id == WIFI_EVENT_STA_START) {
        esp_wifi_connect();
    } else if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) {
        s_ready = false;
        ESP_LOGW(TAG, "WiFi 断开，重连中…");
        esp_wifi_connect();
    } else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        ip_event_got_ip_t *e = (ip_event_got_ip_t *)data;
        snprintf(s_ip, sizeof(s_ip), IPSTR, IP2STR(&e->ip_info.ip));
        s_ready = true;
        ESP_LOGI(TAG, "STA 已连接 IP=%s → %s", s_ip, BGA4E_SERVER_URL);
    }
}

static esp_err_t wifi_sta_init(void)
{
    esp_err_t err = esp_netif_init();
    if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) {
        return err;
    }
    err = esp_event_loop_create_default();
    if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) {
        return err;
    }
    /* camera_web 可能已经建过 AP netif；STA netif 不能重复建 */
    if (esp_netif_get_handle_from_ifkey("WIFI_STA_DEF") == NULL) {
        if (esp_netif_create_default_wifi_sta() == NULL) {
            return ESP_FAIL;
        }
    }

    wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
    err = esp_wifi_init(&cfg);
    if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) {
        return err;
    }

    esp_event_handler_instance_register(WIFI_EVENT, ESP_EVENT_ANY_ID, wifi_event, NULL, NULL);
    esp_event_handler_instance_register(IP_EVENT, IP_EVENT_STA_GOT_IP, wifi_event, NULL, NULL);

    wifi_config_t wc = {0};
    strncpy((char *)wc.sta.ssid, BGA4E_WIFI_SSID, sizeof(wc.sta.ssid) - 1);
    strncpy((char *)wc.sta.password, BGA4E_WIFI_PASS, sizeof(wc.sta.password) - 1);
    wc.sta.threshold.authmode = WIFI_AUTH_WPA2_PSK;

    /* APSTA 保留网页调试；纯 STA 更省事，但 BGA4E-CAM 网页就没了 */
    esp_err_t e_mode = esp_wifi_set_mode(BGA4E_KEEP_AP ? WIFI_MODE_APSTA : WIFI_MODE_STA);
    esp_err_t e_conf = esp_wifi_set_config(WIFI_IF_STA, &wc);
    esp_err_t e_start = esp_wifi_start();
    ESP_LOGI(TAG, "wifi set_mode=%s set_config=%s start=%s",
             esp_err_to_name(e_mode), esp_err_to_name(e_conf), esp_err_to_name(e_start));
    esp_wifi_set_ps(WIFI_PS_NONE);
    start_discovery();   /* 关省电，避免握手期丢包 */
    return ESP_OK;
}

/* --------------------------------------------------------------- HTTP 回包 */

static esp_err_t http_event(esp_http_client_event_t *evt)
{
    if (evt->event_id == HTTP_EVENT_ON_DATA && evt->data_len > 0) {
        size_t room = RESP_MAX - 1 - s_resp_len;
        size_t n = (size_t)evt->data_len < room ? (size_t)evt->data_len : room;
        if (n) {
            memcpy(s_resp + s_resp_len, evt->data, n);
            s_resp_len += n;
            s_resp[s_resp_len] = 0;
        }
    }
    return ESP_OK;
}

/* ------------------------------------------------------------------ 上传 */

static void upload_jpeg(const uint8_t *jpg, size_t len, int w, int h, const char *domain)
{
    size_t b64_len = 0;
    /* 传 NULL/0 只是探测长度，mbedtls 会返回 BUFFER_TOO_SMALL（负值），属正常 */
    int b64_rc = mbedtls_base64_encode(NULL, 0, &b64_len, jpg, len);
    if (b64_rc != 0 && b64_rc != MBEDTLS_ERR_BASE64_BUFFER_TOO_SMALL) {
        ESP_LOGE(TAG, "base64 长度探测失败: -0x%04x", (unsigned)-b64_rc);
        return;
    }
    b64_len += 4;
    char *b64 = heap_caps_malloc(b64_len + 4, MALLOC_CAP_SPIRAM);
    if (!b64) {
        ESP_LOGE(TAG, "无内存放 base64");
        return;
    }
    size_t olen = 0;
    mbedtls_base64_encode((unsigned char *)b64, b64_len + 3, &olen, jpg, len);
    b64[olen] = 0;

    size_t need = olen + 320;
    char *body = heap_caps_malloc(need, MALLOC_CAP_SPIRAM);
    if (!body) {
        heap_caps_free(b64);
        return;
    }
    snprintf(body, need,
             "{\"v\":1,\"type\":\"recognize\",\"request_id\":\"%06x\","
             "\"ts\":%lld,\"domain\":\"%s\",\"w\":%d,\"h\":%d,"
             "\"jpg_bytes\":%u,\"img\":\"%s\"}",
             (unsigned)(esp_random() & 0xffffff),
             (long long)(esp_timer_get_time() / 1000),
             domain, w, h, (unsigned)len, b64);

    s_resp_len = 0;
    s_resp[0] = 0;

    esp_http_client_config_t cfg = {
        .url = s_server,
        .method = HTTP_METHOD_POST,
        .timeout_ms = 10000,
        .event_handler = http_event,
    };
    esp_http_client_handle_t cli = esp_http_client_init(&cfg);
    if (!cli) {
        heap_caps_free(body);
        heap_caps_free(b64);
        return;
    }

    int64_t t0 = esp_timer_get_time();
    esp_http_client_set_header(cli, "Content-Type", "application/json");
    esp_http_client_set_post_field(cli, body, strlen(body));
    esp_err_t err = esp_http_client_perform(cli);
    int status = (err == ESP_OK) ? esp_http_client_get_status_code(cli) : -1;
    s_last_status = status;
    esp_http_client_cleanup(cli);

    ESP_LOGI(TAG, "POST %s status=%d %lldms jpeg=%uB 回包=%s",
             err == ESP_OK ? "ok" : esp_err_to_name(err), status,
             (long long)((esp_timer_get_time() - t0) / 1000),
             (unsigned)len, s_resp[0] ? s_resp : "(空)");

    heap_caps_free(body);
    heap_caps_free(b64);
}

static void net_task(void *arg)
{
    for (;;) {
        if (xSemaphoreTake(s_snap_sem, portMAX_DELAY) != pdTRUE) {
            continue;
        }
        ESP_LOGI(TAG, "task: snap=%u ready=%d", (unsigned)s_snap_len, (int)s_ready);
        if (!s_snap || s_snap_len == 0) {
            continue;
        }

        camera_fb_t tmp = {0};
        tmp.buf = s_snap;
        tmp.len = s_snap_len;
        tmp.width = s_snap_w;
        tmp.height = s_snap_h;
        tmp.format = s_snap_jpeg ? PIXFORMAT_JPEG : PIXFORMAT_RGB565;

        uint8_t *jpg = NULL;
        size_t jpg_len = 0;
        bool owned = false;
        bool ok;
        if (s_snap_jpeg) {
            jpg = s_snap;
            jpg_len = s_snap_len;
            ok = true;
        } else {
            ok = frame2jpg(&tmp, 12, &jpg, &jpg_len);
            owned = true;
        }

        if (ok && jpg) {
            if (s_ready) {
                upload_jpeg(jpg, jpg_len, s_snap_w, s_snap_h, s_snap_domain);
            } else {
                ESP_LOGW(TAG, "WiFi not ready, skip upload");
            }
            if (owned) {
                free(jpg);
            }
        } else {
            ESP_LOGE(TAG, "RGB565 to JPEG failed");
        }
        s_snap_busy = false;
    }
}

/* ------------------------------------------------------------------ 对外 */


/* 轻客户端：自己抓帧 -> 拷贝 -> 交给上传任务，不经过 ESP-DL */
static void capture_task(void *arg)
{
    (void)arg;
    vTaskDelay(pdMS_TO_TICKS(3000));   /* 等 WiFi 起来 */
    ESP_LOGI(TAG, "cap: task started");
    int n = 0;
    for (;;) {
        camera_fb_t *fb = esp_camera_fb_get();
        n++; if (n % 10 == 0) { ESP_LOGI(TAG, "cap #%d len=%u", n, fb ? (unsigned)fb->len : 0); }
        if (fb) {
            net_client_publish(fb, "mahjong");
            esp_camera_fb_return(fb);
        } else {
            ESP_LOGW(TAG, "grab failed");
        }
        vTaskDelay(pdMS_TO_TICKS(BGA4E_UPLOAD_PERIOD_MS));
    }
}


/* ---------- 地址发现：网关每秒广播 "BGA4E|<ip>|<port>" ---------- */
#define DISC_PORT 47200
static SemaphoreHandle_t s_server_mtx = NULL;

static void disc_task(void *arg)
{
    (void)arg;
    struct sockaddr_in addr = {0};
    int sock = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (sock < 0) {
        ESP_LOGE(TAG, "disc: socket 失败");
        vTaskDelete(NULL);
        return;
    }
    int yes = 1;
    setsockopt(sock, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof(yes));
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_ANY);
    addr.sin_port = htons(DISC_PORT);
    if (bind(sock, (struct sockaddr *)&addr, sizeof(addr)) < 0) {
        ESP_LOGE(TAG, "disc: bind %d 失败", DISC_PORT);
        close(sock);
        vTaskDelete(NULL);
        return;
    }
    struct timeval tv = { .tv_sec = 2, .tv_usec = 0 };
    setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));

    for (;;) {
        char buf[96];
        struct sockaddr_in from;
        socklen_t fl = sizeof(from);
        int n = recvfrom(sock, buf, sizeof(buf) - 1, 0, (struct sockaddr *)&from, &fl);
        if (n <= 0) {
            continue;
        }
        buf[n] = 0;
        char ip[32];
        int port = 0;
        if (sscanf(buf, "BGA4E|%31[^|]|%d", ip, &port) == 2 && port > 0) {
            char url[96];
            snprintf(url, sizeof(url), "http://%s:%d/api/v1/recognize", ip, port);
            if (xSemaphoreTake(s_server_mtx, pdMS_TO_TICKS(200)) == pdTRUE) {
                if (strcmp(s_server, url) != 0) {
                    strncpy(s_server, url, sizeof(s_server) - 1);
                    ESP_LOGI(TAG, "发现网关: %s", s_server);
                }
                xSemaphoreGive(s_server_mtx);
            }
        }
    }
}

static void start_discovery(void)
{
    if (s_server_mtx == NULL) {
        s_server_mtx = xSemaphoreCreateMutex();
    }
    xTaskCreatePinnedToCore(disc_task, "disc", 4096, NULL, 2, NULL, 0);
}

void net_client_start(void)
{
    if (s_snap_sem == NULL) {
        s_snap_sem = xSemaphoreCreateBinary();
    }
    if (wifi_sta_init() != ESP_OK) {
        ESP_LOGE(TAG, "STA 初始化失败");
        return;
    }
    if (s_snap_sem) {
        xTaskCreatePinnedToCore(net_task, "net_upload", 6144, NULL, 3, NULL, 0);
        xTaskCreatePinnedToCore(capture_task, "cam_cap", 4096, NULL, 4, NULL, 1);
    }
}

bool net_client_ready(void)
{
    return s_ready;
}

const char *net_client_ip(void)
{
    return s_ip;
}

void net_client_publish(const camera_fb_t *frame, const char *domain)
{
    if (!frame || !frame->buf || s_snap_sem == NULL) {
        return;
    }
    size_t bytes;
    if (frame->format == PIXFORMAT_JPEG) {
        bytes = frame->len;
        s_snap_jpeg = true;
    } else if (frame->format == PIXFORMAT_RGB565) {
        bytes = (size_t)frame->width * frame->height * 2;
        s_snap_jpeg = false;
    } else {
        return;
    }

    if (s_snap == NULL || bytes > s_snap_cap) {
        if (s_snap) {
            heap_caps_free(s_snap);
            s_snap = NULL;
        }
        s_snap = heap_caps_malloc(bytes, MALLOC_CAP_SPIRAM);
        if (!s_snap) {
            ESP_LOGE(TAG, "PSRAM alloc failed: %u", (unsigned)bytes);
            return;
        }
        s_snap_cap = bytes;
    }

    memcpy(s_snap, frame->buf, bytes);
    s_snap_len = bytes;
    s_snap_w = frame->width;
    s_snap_h = frame->height;
    snprintf(s_snap_domain, sizeof(s_snap_domain), "%s", domain ? domain : "mahjong");

    xSemaphoreGive(s_snap_sem);
    ESP_LOGI(TAG, "pub: %u bytes", (unsigned)bytes);
}

int net_client_last_status(void)
{
    return s_last_status;
}

const char *net_client_last_response(void)
{
    return s_resp;
}


