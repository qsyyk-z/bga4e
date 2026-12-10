#include "camera_cards.h"

#include <cstdio>
#include <cstring>
#include <mutex>

#include "cJSON.h"
#include "sdkconfig.h"
#include "driver/gpio.h"
#include "driver/sdmmc_host.h"
#include "esp_http_client.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_vfs_fat.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "sdmmc_cmd.h"

#define TAG "CameraCards"

// 4.3C TF slot: CLK=12, CMD=11, D0=13 (1-bit SD_MMC, no LCD pin conflict).
#if defined(CONFIG_BOARD_TYPE_ESP32S3_Touch_LCD_4_3C)
#define CAM_SD_CLK GPIO_NUM_12
#define CAM_SD_CMD GPIO_NUM_11
#define CAM_SD_D0 GPIO_NUM_13
#else
#define CAM_SD_CLK GPIO_NUM_NC
#define CAM_SD_CMD GPIO_NUM_NC
#define CAM_SD_D0 GPIO_NUM_NC
#endif

namespace {
constexpr const char* kPrimaryPath = "/sdcard/bga4e/cards.json";
constexpr const char* kFallbackPath = "/sdcard/cards.json";
// 手机热点里电脑的地址（UDP 发现失败时的兜底）
constexpr const char* kGatewayBase = "http://192.168.43.5:8010";
constexpr int kGatewayTimeoutMs = 8000;   // 失败重试一次，单次 8s（热点 RTT 经常 400ms，太小会误报不可达）

std::mutex g_mutex;
sdmmc_card_t* g_card = nullptr;
// HTTP 回包缓冲放 PSRAM：内部 SRAM 只剩 1 KB，容不下 std::string 增长
char* g_body = nullptr;
size_t g_body_len = 0;
constexpr size_t kBodyMax = 4096;

void BodyReset() {
    if (g_body == nullptr) {
        g_body = static_cast<char*>(heap_caps_malloc(kBodyMax, MALLOC_CAP_SPIRAM));
    }
    g_body_len = 0;
    if (g_body != nullptr) g_body[0] = 0;
}

void BodyAppend(const char* data, size_t len) {
    if (g_body == nullptr || data == nullptr) return;
    const size_t room = (kBodyMax - 1) - g_body_len;
    if (len > room) len = room;
    if (len == 0) return;
    memcpy(g_body + g_body_len, data, len);
    g_body_len += len;
    g_body[g_body_len] = 0;
}
long long g_since = 0;                 // 已消费的 seq（毫秒时间戳，必须 64 位）
std::string g_base = kGatewayBase;     // 发现到的网关基址
std::vector<std::string> g_last_cards; // 上一次成功读到的牌（same=1 时兜底）
bool g_disc_started = false;
}  // namespace

CameraCards& CameraCards::Instance() {
    static CameraCards instance;
    return instance;
}

bool CameraCards::Mount() {
    std::lock_guard<std::mutex> lock(g_mutex);
    if (mounted_) return true;
#if !defined(CONFIG_BOARD_TYPE_ESP32S3_Touch_LCD_4_3C)
    ESP_LOGW(TAG, "this board has no TF card pins configured");
    return false;
#else
    if (attempted_) return false;
    attempted_ = true;

    sdmmc_host_t host = SDMMC_HOST_DEFAULT();
    host.flags = SDMMC_HOST_FLAG_1BIT;
    host.slot = SDMMC_HOST_SLOT_1;
    host.max_freq_khz = 20000;

    sdmmc_slot_config_t slot = SDMMC_SLOT_CONFIG_DEFAULT();
    slot.width = 1;
    slot.clk = CAM_SD_CLK;
    slot.cmd = CAM_SD_CMD;
    slot.d0 = CAM_SD_D0;

    esp_vfs_fat_sdmmc_mount_config_t mount_config = {};
    mount_config.format_if_mount_failed = false;
    mount_config.max_files = 4;
    mount_config.allocation_unit_size = 16 * 1024;

    esp_err_t err = esp_vfs_fat_sdmmc_mount("/sdcard", &host, &slot, &mount_config, &g_card);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "TF mount failed: %s (insert a FAT32 card)", esp_err_to_name(err));
        g_card = nullptr;
        return false;
    }
    mounted_ = true;
    ESP_LOGI(TAG, "TF mounted, camera JSON path %s", kPrimaryPath);
    return true;
#endif
}

namespace {

void AddName(cJSON* item, std::vector<std::string>* tiles) {
    if (item == nullptr || tiles == nullptr) return;
    if (cJSON_IsString(item)) {
        if (item->valuestring != nullptr && item->valuestring[0] != '\0') {
            tiles->push_back(item->valuestring);
        }
        return;
    }
    if (!cJSON_IsObject(item)) return;
    cJSON* name = cJSON_GetObjectItemCaseSensitive(item, "name");
    if (name == nullptr) name = cJSON_GetObjectItemCaseSensitive(item, "tile");
    if (cJSON_IsString(name) && name->valuestring != nullptr && name->valuestring[0] != '\0') {
        tiles->push_back(name->valuestring);
    }
}

// 网关地址发现：电脑每秒向 47200 广播 "BGA4E|<ip>|<port>"。
// 手机热点会丢 UDP 广播，收不到就一直用 kGatewayBase 兜底。
void DiscoveryTask(void*) {
    int sock = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (sock < 0) {
        vTaskDelete(nullptr);
        return;
    }
    int yes = 1;
    setsockopt(sock, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof(yes));
    struct sockaddr_in addr = {};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_ANY);
    addr.sin_port = htons(47200);
    if (bind(sock, (struct sockaddr*)&addr, sizeof(addr)) < 0) {
        close(sock);
        vTaskDelete(nullptr);
        return;
    }
    struct timeval tv = {.tv_sec = 2, .tv_usec = 0};
    setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));

    for (;;) {
        char buf[96];
        int n = recvfrom(sock, buf, sizeof(buf) - 1, 0, nullptr, nullptr);
        if (n <= 0) continue;
        buf[n] = 0;
        char ip[32];
        int port = 0;
        if (sscanf(buf, "BGA4E|%31[^|]|%d", ip, &port) == 2 && port > 0) {
            std::string url = std::string("http://") + ip + ":" + std::to_string(port);
            if (url != g_base) {
                g_base = url;
                ESP_LOGI(TAG, "发现网关: %s", g_base.c_str());
            }
        }
    }
}

void EnsureDiscovery() {
    if (!g_disc_started) {
        g_disc_started = true;
        xTaskCreate(DiscoveryTask, "gw_disc", 3584, nullptr, 2, nullptr);
    }
}

// URL 里的中文必须百分号编码，否则 esp_http_client 会把非 ASCII 字节原样发出去，
// 网关（starlette）解析 query 时直接 400。只放行数字/字母/“-_. ,”。
std::string UrlEncode(const std::string& in) {
    static const char* kHex = "0123456789ABCDEF";
    std::string out;
    out.reserve(in.size() * 3);
    for (unsigned char c : in) {
        const bool safe = (c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') ||
                          (c >= 'a' && c <= 'z') || c == '-' || c == '_' || c == '.' ||
                          c == ',';
        if (safe) {
            out += static_cast<char>(c);
        } else {
            out += '%';
            out += kHex[c >> 4];
            out += kHex[c & 0x0F];
        }
    }
    return out;
}

bool GatewayFetch(std::vector<std::string>* tiles, std::string* error,
                  bool force_latest = false, const char* domain = nullptr,
                  const char* region = nullptr, int expect = 0,
                  int timeout_ms = 0, bool pick_largest = false,
                  const std::string* exclude = nullptr, float min_conf = 0.0f,
                  int wait_ms = 0, std::vector<std::string>* seen = nullptr,
                  bool allow_empty = false) {
    if (tiles == nullptr) return false;
    tiles->clear();
    if (seen != nullptr) seen->clear();

    EnsureDiscovery();
    // 不用 snprintf + %lld：newlib nano 格式化不支持，会输出字面量 "ld"
    const long long since = force_latest ? 0 : g_since;
    std::string url = g_base + "/api/v1/display/latest?since=" + std::to_string(since);
    if (domain != nullptr && domain[0] != '\0') {
        url += "&domain=";
        url += domain;
    }
    if (region != nullptr && region[0] != '\0') {
        url += "&region=";
        url += region;
    }
    if (expect > 0) {
        url += "&expect=";
        url += std::to_string(expect);
    }
    if (pick_largest) {
        url += "&pick=largest";
    }
    if (exclude != nullptr && !exclude->empty()) {
        url += "&exclude=";
        url += UrlEncode(*exclude);
    }
    if (min_conf > 0.0f) {
        url += "&min_conf=";
        url += std::to_string(min_conf).substr(0, 4);   // 0.55
    }
    if (wait_ms > 0) {
        url += "&wait=";
        url += std::to_string(wait_ms);
    }

    esp_http_client_config_t cfg = {};
    cfg.url = url.c_str();
    cfg.timeout_ms = (timeout_ms > 0) ? timeout_ms : kGatewayTimeoutMs;
    cfg.event_handler = [](esp_http_client_event_t* e) -> esp_err_t {
        if (e->event_id == HTTP_EVENT_ON_DATA && e->data_len > 0) {
            BodyAppend(static_cast<const char*>(e->data),
                       static_cast<size_t>(e->data_len));
        }
        return ESP_OK;
    };

    int status = -1;
    const int max_attempts = (timeout_ms > 0) ? 1 : 2;   // 短超时不重试
    for (int attempt = 0; attempt < max_attempts; ++attempt) {   // 瞬断重试一次
        BodyReset();
        esp_http_client_handle_t cli = esp_http_client_init(&cfg);
        if (cli == nullptr) {
            if (error) *error = "HTTP 初始化失败";
            return false;
        }
        esp_err_t err = esp_http_client_perform(cli);
        status = (err == ESP_OK) ? esp_http_client_get_status_code(cli) : -1;
        esp_http_client_cleanup(cli);
        if (status == 200) break;
        vTaskDelay(pdMS_TO_TICKS(200));
    }

    if (status != 200) {
        if (error) *error = "网关不可达(" + std::to_string(status) + ")";
        return false;
    }

    cJSON* root = (g_body != nullptr) ? cJSON_Parse(g_body) : nullptr;
    if (root == nullptr) {
        if (error) *error = "回包不是合法 JSON";
        return false;
    }

    cJSON* same = cJSON_GetObjectItemCaseSensitive(root, "same");
    if (cJSON_IsNumber(same) && same->valueint == 1) {
        cJSON_Delete(root);
        // 自动同步已经把最新结果拿走了；手动按钮要用缓存兜底，否则会报“无新结果"
        if (!g_last_cards.empty()) {
            *tiles = g_last_cards;
            return true;
        }
        if (error) *error = "无新结果";
        return false;
    }

    cJSON* seq = cJSON_GetObjectItemCaseSensitive(root, "seq");
    if (cJSON_IsNumber(seq)) g_since = static_cast<long long>(seq->valuedouble);

    // 网关自己失败时（vision down / no frame）会带 ok:0 + err：
    // 不能当成“画面里没有牌”，否则用户听到的是“没看到牌”而不是真正原因。
    std::string gw_err;
    cJSON* err_item = cJSON_GetObjectItemCaseSensitive(root, "err");
    if (cJSON_IsString(err_item) && err_item->valuestring != nullptr) {
        gw_err = err_item->valuestring;
    }

    cJSON* cards = cJSON_GetObjectItemCaseSensitive(root, "cards");
    if (cJSON_IsArray(cards)) {
        cJSON* it = nullptr;
        cJSON_ArrayForEach(it, cards) {
            if (cJSON_IsString(it) && it->valuestring != nullptr && it->valuestring[0] != '\0') {
                tiles->push_back(it->valuestring);
            }
        }
    }
    if (seen != nullptr) {
        cJSON* arr = cJSON_GetObjectItemCaseSensitive(root, "seen");
        if (cJSON_IsArray(arr)) {
            cJSON* it = nullptr;
            cJSON_ArrayForEach(it, arr) {
                if (cJSON_IsString(it) && it->valuestring != nullptr && it->valuestring[0] != '\0') {
                    seen->push_back(it->valuestring);
                }
            }
        }
    }
    cJSON_Delete(root);

    if (tiles->empty()) {
        if (allow_empty && gw_err.empty()) return true;
        if (error) {
            *error = gw_err.empty() ? std::string("网关没有识别结果")
                                    : ("网关：" + gw_err);
        }
        return false;
    }
    g_last_cards = *tiles;
    return true;
}

bool CheckCardCount(std::vector<std::string>* cards, int lo, int hi, std::string* error) {
    if (cards->empty()) {
        return false;
    }
    const int n = static_cast<int>(cards->size());
    if (n < lo || n > hi) {
        if (error) *error = "读到 " + std::to_string(n) + " 张，请重拍";
        cards->clear();
        return false;
    }
    return true;
}

}  // namespace

bool CameraCards::LoadFromGateway(std::vector<std::string>* tiles, std::string* error,
                                  bool force_latest) {
    if (tiles == nullptr) return false;
    tiles->clear();
    if (!GatewayFetch(tiles, error, force_latest, "mahjong")) return false;
    // 麻将最多 20 张：整排/两排识别核对用，进不进牌局由 UI 判断
    if (!CheckCardCount(tiles, 1, 20, error)) return false;
    ESP_LOGI(TAG, "gateway: %d tiles, seq=%s", static_cast<int>(tiles->size()),
             std::to_string(g_since).c_str());
    return true;
}

bool CameraCards::LoadLargestTile(std::string* name, std::string* error,
                                  const char* domain, int timeout_ms,
                                  const std::string* exclude, float min_conf,
                                  bool wait_fresh, std::vector<std::string>* seen) {
    if (name == nullptr) return false;
    name->clear();
    std::vector<std::string> tiles;
    int tmo = timeout_ms;
    if (wait_fresh && tmo < 4500) tmo = 4500;   // 网关最多等 2s 新帧，再留出识别时间
    if (!GatewayFetch(&tiles, error, true, domain, nullptr, 0, tmo, true, exclude,
                      min_conf, wait_fresh ? 2000 : 0, seen, true)) {
        return false;
    }
    if (tiles.empty()) {
        if (error) {
            std::string msg;
            if (seen != nullptr && !seen->empty()) {
                msg = "画面里只看到你已有的";
                for (size_t i = 0; i < seen->size(); ++i) {
                    msg += (i == 0) ? " " : "、";
                    msg += (*seen)[i];
                }
                msg += "，没有新牌。请把这张牌单独放到镜头正前方再读。";
            } else {
                msg = "画面里没看到牌，请把牌放到镜头正前方再读。";
            }
            *error = msg;
        }
        return false;
    }
    *name = tiles.front();
    return true;
}

bool CameraCards::LoadPokerHand(std::vector<std::string>* cards, std::string* error,
                                bool allow_six, bool force_latest, int timeout_ms) {
    if (cards == nullptr) return false;
    cards->clear();
    if (!GatewayFetch(cards, error, force_latest, "poker", nullptr, 0, timeout_ms)) return false;
    if (!CheckCardCount(cards, 5, allow_six ? 6 : 5, error)) return false;
    ESP_LOGI(TAG, "gateway poker: %d cards, seq=%s", static_cast<int>(cards->size()),
             std::to_string(g_since).c_str());
    return true;
}

// 读牌（自动同步 / 语音“更新手牌” / 网关读牌按钮都走这里）。
// 用户要求：不再限制“只读画面下方手牌区”，整幅画面里有多少牌就读多少。
// expect 只保留给调用方表达语义，识别端不再按区域/张数裁剪。
bool CameraCards::LoadHandRegion(std::vector<std::string>* tiles, std::string* error,
                                 int expect) {
    (void)expect;
    return GatewayFetch(tiles, error, true, "mahjong", nullptr, 0);
}

bool CameraCards::LoadDiscardRegion(std::vector<std::string>* tiles, std::string* error) {
    // 只认画面中部的弃牌区（语音“更新一下弃牌堆”走这里）
    return GatewayFetch(tiles, error, true, "mahjong", "discard");
}

bool CameraCards::LoadGatewayRange(std::vector<std::string>* cards, std::string* error,
                                   int lo, int hi) {
    if (cards == nullptr) return false;
    cards->clear();
    if (!GatewayFetch(cards, error, false, "mahjong")) return false;
    if (!CheckCardCount(cards, lo, hi, error)) return false;
    return true;
}

bool CameraCards::LoadMahjongHand(std::vector<std::string>* tiles, std::string* error) {
    if (tiles == nullptr) return false;
    tiles->clear();
    if (!Mount()) {
        if (error) *error = "TF 卡未挂载，请插入存有 bga4e/cards.json 的 FAT32 卡。";
        return false;
    }

    FILE* fp = fopen(kPrimaryPath, "rb");
    if (fp == nullptr) fp = fopen(kFallbackPath, "rb");
    if (fp == nullptr) {
        if (error) *error = "卡里没有 bga4e/cards.json。";
        return false;
    }
    fseek(fp, 0, SEEK_END);
    long size = ftell(fp);
    fseek(fp, 0, SEEK_SET);
    if (size <= 0 || size > 16 * 1024) {
        fclose(fp);
        if (error) *error = "cards.json 为空或过大。";
        return false;
    }
    std::string text(static_cast<size_t>(size), '\0');
    size_t read = fread(&text[0], 1, text.size(), fp);
    fclose(fp);
    text.resize(read);

    cJSON* root = cJSON_Parse(text.c_str());
    if (root == nullptr) {
        if (error) *error = "cards.json 不是合法 JSON。";
        return false;
    }

    // {"hand":[...]} 或 {"cards":[...]}
    cJSON* hand = cJSON_GetObjectItemCaseSensitive(root, "hand");
    if (hand == nullptr) hand = cJSON_GetObjectItemCaseSensitive(root, "cards");
    if (cJSON_IsArray(hand)) {
        cJSON* item = nullptr;
        cJSON_ArrayForEach(item, hand) { AddName(item, tiles); }
    } else if (cJSON_IsArray(root)) {
        cJSON* item = nullptr;
        cJSON_ArrayForEach(item, root) { AddName(item, tiles); }
    } else {
        AddName(root, tiles);
    }
    cJSON_Delete(root);

    if (tiles->size() < 13 || tiles->size() > 14) {
        if (error) *error = "读到的牌数是 " + std::to_string(tiles->size()) +
                            "，麻将手牌需要 13 或 14 张。";
        tiles->clear();
        return false;
    }
    ESP_LOGI(TAG, "loaded %d tiles from camera JSON", static_cast<int>(tiles->size()));
    return true;
}
