#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esp_camera.h"

/* ============================================================
 * 个人配置（WiFi 名/密码、电脑 IP）不放这里，放在：
 *     firmware_app/main/APP/net_client_local.h
 * 该文件已在 .gitignore 里忽略，不会上传到仓库。
 * 首次使用：复制 net_client_local.h.example 为 net_client_local.h，再改成自己的。
 * ============================================================ */
#if defined(__has_include)
#  if __has_include("net_client_local.h")
#    include "net_client_local.h"
#  endif
#endif

#ifndef BGA4E_WIFI_SSID
#warning "缺少 net_client_local.h：WiFi 名为空，设备将连不上网络（见 net_client_local.h.example）"
#  define BGA4E_WIFI_SSID ""
#endif
#ifndef BGA4E_WIFI_PASS
#  define BGA4E_WIFI_PASS ""
#endif
#ifndef BGA4E_SERVER_URL
#  define BGA4E_SERVER_URL "http://192.168.43.5:8010/api/v1/recognize"
#endif
#ifndef BGA4E_UPLOAD_PERIOD_MS
#  define BGA4E_UPLOAD_PERIOD_MS 2000     /* 上报间隔：2s（画质优先，缓冲复用不占内存） */
#endif
/* 1 = APSTA：保留 BGA4E-CAM 网页调试；0 = 纯 STA */
#ifndef BGA4E_KEEP_AP
#  define BGA4E_KEEP_AP          0   /* 0=纯 STA（演示更稳，避免 AP/STA 抢射频） */
#endif

#ifdef __cplusplus
extern "C" {
#endif

/* 连接路由器并启动上传任务。camera_init() 成功后调用一次即可。 */
void net_client_start(void);

/* 是否已拿到 IP */
bool net_client_ready(void);

/* 本机 IP（未连接时返回 "0.0.0.0"） */
const char *net_client_ip(void);

/* 由 AI 任务调用：把当前 RGB565 帧交给上传任务（内部按周期限流，
 * 不会阻塞识别）。frame 会在返回前被归还，这里只做一次 PSRAM 拷贝。 */
void net_client_publish(const camera_fb_t *frame, const char *domain);

/* 最近一次 HTTP 状态码 / 回包（≤511 字节），调试用 */
int net_client_last_status(void);
const char *net_client_last_response(void);

#ifdef __cplusplus
}
#endif
