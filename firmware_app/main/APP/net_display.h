#ifndef __NET_DISPLAY_H__
#define __NET_DISPLAY_H__

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * 屏板显示模块（新增，独立于原有 net_client / camera / lcd 逻辑）
 *
 * 作用：轮询电脑的识别结果，把"牌名 + 耗时"画到 LCD 底部。
 * 不改动原有任何代码路径，只在 main.c 里加一行 net_display_start()。
 */
esp_err_t net_display_start(void);

#ifdef __cplusplus
}
#endif

#endif
