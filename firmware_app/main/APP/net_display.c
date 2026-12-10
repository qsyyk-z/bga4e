/**
 * net_display.c —— 屏板：轮询电脑识别结果并显示（新增模块，不改原有架构）
 *
 * 数据流：
 *   PC 网关 GET /api/v1/last  →  {"ok":1,"n":13,"codes":["1W","EA",...],"ms":412}
 *   本模块解析后画到 LCD 底部条：
 *       PC  13 cards   412ms
 *       1W 9B 2W 5W  CE FA BA EA
 *       7P 4B 6W
 *
 * 为什么重复刷新：相机预览会整屏覆盖（lcd_card_camera），所以每 NET_DISPLAY_REFRESH_MS
 * 重画一次，把信息"盖"回去。要完全不闪，需要暂停预览（那要动原有循环，故未做）。
 *
 * 配置：改下面三个宏即可，无需动别处。
 */
#include "net_display.h"

#include <stdio.h>
#include <string.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "esp_log.h"
#include "esp_http_client.h"
#include "cJSON.h"

#include "lcd.h"

static const char *TAG = "net_display";

/* ------------------------- 可配置项 ------------------------- */
#if defined(__has_include)
#  if __has_include("net_client_local.h")
#    include "net_client_local.h"
#  endif
#endif
#ifndef BGA4E_DISPLAY_URL
#  define BGA4E_DISPLAY_URL "http://192.168.43.5:8010/api/v1/last"
#endif
#define NET_DISPLAY_URL        BGA4E_DISPLAY_URL
#define NET_DISPLAY_POLL_MS    500     /* 多久向电脑要一次结果 */
#define NET_DISPLAY_REFRESH_MS 120     /* 多久重画一次（对抗相机覆盖） */
#define NET_DISPLAY_MAX_TILES  14
#define NET_DISPLAY_TIMEOUT_MS 1500

/* 颜色直接用 RGB565，避免依赖别的头文件 */
#define ND_BG      0x18E3   /* 深灰底 */
#define ND_TITLE   0x841F   /* 紫 */
#define ND_TEXT    0xFFFF   /* 白 */
#define ND_OK      0x07E0   /* 绿 */
#define ND_WARN    0xFE60   /* 橙 */

/* ------------------------- 内部状态 ------------------------- */
typedef struct {
    int  ok;
    int  n;
    int  ms;
    char codes[NET_DISPLAY_MAX_TILES][4];
} nd_result_t;

static nd_result_t s_res;            /* 最近一次结果（只由 poll 任务写） */
static volatile int s_dirty = 1;     /* 有新结果，需要重画 */

/* ------------------------- HTTP 收包 ------------------------- */
typedef struct {
    char  *buf;
    int    cap;
    int    len;
} nd_body_t;

static esp_err_t nd_http_event(esp_http_client_event_t *evt)
{
    nd_body_t *b = (nd_body_t *)evt->user_data;
    if (evt->event_id == HTTP_EVENT_ON_DATA && b && b->len < b->cap - 1) {
        int n = evt->data_len;
        if (n > b->cap - 1 - b->len) n = b->cap - 1 - b->len;
        memcpy(b->buf + b->len, evt->data, n);
        b->len += n;
        b->buf[b->len] = '\0';
    }
    return ESP_OK;
}

/* ------------------------- 解析 JSON ------------------------- */
static void nd_parse(const char *json)
{
    cJSON *root = cJSON_Parse(json);
    if (!root) {
        return;
    }
    cJSON *jok = cJSON_GetObjectItem(root, "ok");
    cJSON *jn  = cJSON_GetObjectItem(root, "n");
    cJSON *jms = cJSON_GetObjectItem(root, "ms");
    cJSON *jcd = cJSON_GetObjectItem(root, "codes");

    s_res.ok = cJSON_IsNumber(jok) ? jok->valueint : 0;
    s_res.n  = cJSON_IsNumber(jn)  ? jn->valueint  : 0;
    s_res.ms = cJSON_IsNumber(jms) ? jms->valueint : 0;

    for (int i = 0; i < NET_DISPLAY_MAX_TILES; i++) {
        s_res.codes[i][0] = '\0';
    }
    if (cJSON_IsArray(jcd)) {
        int i = 0;
        cJSON *it = NULL;
        cJSON_ArrayForEach(it, jcd) {
            if (i >= NET_DISPLAY_MAX_TILES) break;
            if (cJSON_IsString(it) && it->valuestring) {
                strncpy(s_res.codes[i], it->valuestring, 3);
                s_res.codes[i][3] = '\0';
                i++;
            }
        }
    }
    cJSON_Delete(root);
    s_dirty = 1;
}

static void nd_poll_once(void)
{
    char body[768] = {0};
    nd_body_t b = { .buf = body, .cap = sizeof(body), .len = 0 };

    esp_http_client_config_t cfg = {
        .url = NET_DISPLAY_URL,
        .timeout_ms = NET_DISPLAY_TIMEOUT_MS,
        .method = HTTP_METHOD_GET,
        .event_handler = nd_http_event,
        .user_data = &b,
    };
    esp_http_client_handle_t c = esp_http_client_init(&cfg);
    if (!c) return;

    esp_err_t err = esp_http_client_perform(c);
    if (err == ESP_OK) {
        int st = esp_http_client_get_status_code(c);
        if (st == 200 && b.len > 0) {
            nd_parse(body);
        } else {
            ESP_LOGW(TAG, "GET %s -> %d", NET_DISPLAY_URL, st);
        }
    } else {
        ESP_LOGW(TAG, "GET 失败: %s (err=0x%x)", esp_err_to_name(err), err);
    }
    esp_http_client_cleanup(c);
}

/* ------------------------- 绘制 ------------------------- */
static void nd_draw(void)
{
    const int W = lcd_self.width;
    const int H = lcd_self.height;
    const int strip_h = 62;              /* 底部信息条高度 */
    const int y0 = H - strip_h;

    lcd_fill(0, y0, W - 1, H - 1, ND_BG);

    char line[64];
    if (!s_res.ok && s_res.n == 0) {
        lcd_show_string(6, y0 + 4, W, 16, 16, (char *)"PC: waiting...", ND_WARN);
        return;
    }

    /* 第一行：数量 + 耗时 */
    snprintf(line, sizeof(line), "PC %d cards  %dms", s_res.n, s_res.ms);
    lcd_show_string(6, y0 + 4, W, 16, 16, line, ND_OK);

    /* 第二、三行：牌名（每行最多 7 个，每个 3 字符） */
    const int per_line = 7;
    for (int row = 0; row < 2; row++) {
        line[0] = '\0';
        int start = row * per_line;
        for (int i = start; i < start + per_line && i < NET_DISPLAY_MAX_TILES; i++) {
            if (s_res.codes[i][0] == '\0') break;
            strncat(line, s_res.codes[i], sizeof(line) - strlen(line) - 2);
            strncat(line, " ", sizeof(line) - strlen(line) - 2);
        }
        if (line[0]) {
            lcd_show_string(6, y0 + 22 + row * 18, W, 16, 16, line, ND_TEXT);
        }
    }
    s_dirty = 0;
}

/* ------------------------- 任务 ------------------------- */
static void nd_task(void *arg)
{
    (void)arg;
    TickType_t last_poll = 0;
    for (;;) {
        TickType_t now = xTaskGetTickCount();
        if (now - last_poll >= pdMS_TO_TICKS(NET_DISPLAY_POLL_MS)) {
            nd_poll_once();
            last_poll = now;
        }
        nd_draw();     /* 每 120ms 重画，压住相机预览 */
        vTaskDelay(pdMS_TO_TICKS(NET_DISPLAY_REFRESH_MS));
    }
}

esp_err_t net_display_start(void)
{
    ESP_LOGI(TAG, "启动：轮询 %s", NET_DISPLAY_URL);
    BaseType_t ok = xTaskCreate(nd_task, "net_display", 4096, NULL, 3, NULL);
    return ok == pdPASS ? ESP_OK : ESP_FAIL;
}
