#include "mahjong_ui.h"

#include <esp_log.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <string>
#include <vector>

#include "application.h"
#include "display.h"
#include "camera_cards.h"
#include "local_game.h"
#include "settings.h"
#include "assets/lang_config.h"
#include <wifi_station.h>

#define TAG "MahjongUi"

LV_FONT_DECLARE(font_bga_14_1);
LV_FONT_DECLARE(font_bga_16_4);
LV_FONT_DECLARE(font_puhui_20_4);
LV_FONT_DECLARE(font_bga_30_4);

namespace {

constexpr uint32_t COLOR_BG = 0xF4ECDD;
constexpr uint32_t COLOR_PANEL = 0xFFFAF0;
constexpr uint32_t COLOR_INK = 0x25221D;
constexpr uint32_t COLOR_MUTED = 0x6F675B;
constexpr uint32_t COLOR_TABLE = 0x1D5A47;
constexpr uint32_t COLOR_GOLD = 0xC49A2C;
constexpr uint32_t COLOR_RED = 0xB23A2B;

lv_obj_t* MakePanel(lv_obj_t* parent, int x, int y, int w, int h) {
    lv_obj_t* panel = lv_obj_create(parent);
    lv_obj_set_pos(panel, x, y);
    lv_obj_set_size(panel, w, h);
    lv_obj_set_style_bg_color(panel, lv_color_hex(COLOR_PANEL), 0);
    lv_obj_set_style_bg_opa(panel, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(panel, lv_color_hex(0xD8CDB9), 0);
    lv_obj_set_style_border_width(panel, 1, 0);
    lv_obj_set_style_radius(panel, 12, 0);
    lv_obj_set_style_pad_all(panel, 0, 0);
    lv_obj_remove_flag(panel, LV_OBJ_FLAG_SCROLLABLE);
    return panel;
}

lv_obj_t* MakeLabel(lv_obj_t* parent, const char* text, const lv_font_t* font,
                    uint32_t color, int x, int y, int width = 0) {
    lv_obj_t* label = lv_label_create(parent);
    lv_label_set_text(label, text);
    lv_obj_set_style_text_font(label, font, 0);
    lv_obj_set_style_text_color(label, lv_color_hex(color), 0);
    lv_obj_set_pos(label, x, y);
    if (width > 0) {
        lv_obj_set_width(label, width);
        lv_label_set_long_mode(label, LV_LABEL_LONG_WRAP);
    }
    return label;
}

lv_obj_t* MakeButton(lv_obj_t* parent, const char* text, int x, int y, int w, int h,
                     lv_event_cb_t cb, void* user_data) {
    lv_obj_t* btn = lv_button_create(parent);
    lv_obj_set_size(btn, w, h);
    lv_obj_set_pos(btn, x, y);
    lv_obj_set_style_bg_color(btn, lv_color_hex(COLOR_TABLE), 0);
    lv_obj_set_style_bg_opa(btn, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(btn, 10, 0);
    lv_obj_set_style_border_width(btn, 0, 0);
    lv_obj_t* label = lv_label_create(btn);
    lv_label_set_text(label, text);
    lv_obj_set_style_text_font(label, &font_puhui_20_4, 0);
    lv_obj_set_style_text_color(label, lv_color_white(), 0);
    lv_obj_center(label);
    lv_obj_add_event_cb(btn, cb, LV_EVENT_CLICKED, user_data);
    return btn;
}

lv_obj_t* MakeMiniTile(lv_obj_t* parent, const std::string& name, int w, int h,
                       bool clickable) {
    lv_obj_t* tile = lv_obj_create(parent);
    lv_obj_set_size(tile, w, h);
    lv_obj_set_style_bg_color(tile, lv_color_white(), 0);
    lv_obj_set_style_bg_opa(tile, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(tile, lv_color_hex(0xCDBFA7), 0);
    lv_obj_set_style_border_width(tile, 1, 0);
    lv_obj_set_style_radius(tile, 4, 0);
    lv_obj_set_style_pad_all(tile, 1, 0);
    lv_obj_remove_flag(tile, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_t* label = lv_label_create(tile);
    lv_label_set_text(label, name.c_str());
    lv_obj_set_style_text_font(label, w >= 34 ? &font_bga_16_4 : &font_bga_14_1, 0);
    lv_obj_set_style_text_color(label, lv_color_hex(COLOR_INK), 0);
    lv_obj_set_style_text_align(label, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_center(label);
    if (clickable) {
        lv_obj_add_flag(tile, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_flag(label, LV_OBJ_FLAG_EVENT_BUBBLE);
    }
    return tile;
}

// 自动同步的周期：摄像头 2 s 一帧，比对也跟到 2 s，否则一圈打完都拿不到新手牌。
constexpr uint32_t kAutoSyncIntervalMs = 2000;
// 语音追问的冷却时间：一局里别把老人问烦
constexpr uint32_t kAskCooldownMs = 60000;

// 手牌里某个牌名出现了几次（用于提示杠）
int CountTileName(const std::vector<std::string>& hand, const std::string& name) {
    int n = 0;
    for (const auto& t : hand) {
        if (t == name) ++n;
    }
    return n;
}

// 手牌一次只变一张：摸牌 +1、打牌 -1、吃碰 -2（同时副露 +1）。
// 这里算两个多重集的差，用来判断这次识别是“正常的一步”还是“识别错了”。
void TileSetDelta(const std::vector<std::string>& cur, const std::vector<std::string>& now,
                  std::vector<std::string>* only_cur,
                  std::vector<std::string>* only_now) {
    std::vector<std::string> a = cur;
    std::vector<std::string> b = now;
    std::sort(a.begin(), a.end());
    std::sort(b.begin(), b.end());
    only_cur->clear();
    only_now->clear();
    size_t i = 0;
    size_t j = 0;
    while (i < a.size() && j < b.size()) {
        if (a[i] == b[j]) {
            ++i;
            ++j;
        } else if (a[i] < b[j]) {
            only_cur->push_back(a[i]);
            ++i;
        } else {
            only_now->push_back(b[j]);
            ++j;
        }
    }
    for (; i < a.size(); ++i) only_cur->push_back(a[i]);
    for (; j < b.size(); ++j) only_now->push_back(b[j]);
}
void StyleScreen(lv_obj_t* screen) {
    lv_obj_set_style_bg_color(screen, lv_color_hex(COLOR_BG), 0);
    lv_obj_set_style_bg_opa(screen, LV_OPA_COVER, 0);
    // screen 默认带 theme padding，子对象的绝对坐标会因此偏移，
    // 触摸位置跟画面就对不上了。必须清零。
    lv_obj_set_style_pad_all(screen, 0, 0);
    lv_obj_set_style_border_width(screen, 0, 0);
    lv_obj_remove_flag(screen, LV_OBJ_FLAG_SCROLLABLE);
}

}  // namespace

class MahjongUiImpl {
public:
    explicit MahjongUiImpl(Display* display) : display_(display) {}

    void Init() {
        DisplayLockGuard lock(display_);
        chat_screen_ = lv_screen_active();
        // 牌桌监听模式：一直听（默认）/ 按键说，存 NVS
        table_listen_ = Settings("bga4e").GetBool("table_listen", true);
        CreateMenu();
        CreateSetup();
        CreateReady();
        CreateGame();
        CreateChatReturnButton();
        LoadScreen(menu_screen_);
        UpdateNetLabelLocked();
        ESP_LOGI(TAG, "init active screen: %s", ScreenName(lv_screen_active()));

        // 有些情况下 LVGL 初始化末尾会把默认屏幕重新置顶，启动后
        // 再补一次，确保用户第一眼看到的是牌局菜单而不是小智聊天页。
        lv_timer_t* boot_timer = lv_timer_create([](lv_timer_t* timer) {
            auto* self = static_cast<MahjongUiImpl*>(lv_timer_get_user_data(timer));
            if (lv_screen_active() == self->chat_screen_ &&
                !LocalGame::Instance().active()) {
                self->LoadScreen(self->menu_screen_);
                ESP_LOGW(TAG, "boot screen was chat; menu restored");
            }
            lv_timer_delete(timer);
        }, 700, this);
        lv_timer_set_repeat_count(boot_timer, 1);
    }

    void StartTask() {
        xTaskCreate([](void* arg) {
            static_cast<MahjongUiImpl*>(arg)->TaskLoop();
        }, "mahjong_ui", 8192, this, 3, &task_);
        // 自动同步：每 1.5 秒拉一次网关结果（只在牌局进行中、麻将时）
        xTaskCreate([](void* arg) {
            static_cast<MahjongUiImpl*>(arg)->SyncLoop();
        }, "net_sync", 8192, this, 2, nullptr);
    }

    // 首页副标题：联上网显示“已联网”，没网显示“离线版”    // 之前的文案是写死的，所以不管有没有网都写着“离线版”。
    void UpdateNetLabelLocked() {
        if (net_label_ == nullptr) return;
        const bool online = WifiStation::GetInstance().IsConnected();
        if (online == net_online_) return;
        net_online_ = online;
        if (online) {
            lv_label_set_text(net_label_, "已联网 · 小智在线");
            lv_obj_set_style_text_color(net_label_, lv_color_hex(0x9BE7C4), 0);
        } else {
            lv_label_set_text(net_label_, "离线版 · 不依赖后端 / WiFi");
            lv_obj_set_style_text_color(net_label_, lv_color_hex(0xD7E6DC), 0);
        }
        ESP_LOGI(TAG, "net label -> %s", online ? "online" : "offline");
    }

    void Toggle() {
        DisplayLockGuard lock(display_);
        if (lv_screen_active() == chat_screen_) {
            if (LocalGame::Instance().active()) {
                LoadScreen(game_screen_);
                UpdateGameLocked();
            } else {
                LoadScreen(menu_screen_);
                UpdateNetLabelLocked();
            }
        } else {
            LoadScreen(chat_screen_);
        }
    }

    void AcceptAssistantText(const std::string& text) {
        if (!ai_advice_pending_.exchange(false)) {
            return;
        }
        if (xTaskGetTickCount() > ai_advice_deadline_) {
            return;
        }
        DisplayLockGuard lock(display_);
        ai_advice_text_ = text;
        if (lv_screen_active() != game_screen_) {
            return;
        }
        lv_obj_clear_flag(advice_reason_, LV_OBJ_FLAG_HIDDEN);
        lv_label_set_text(advice_action_, "AI 建议");
        lv_label_set_text(advice_reason_, ai_advice_text_.c_str());
        lv_label_set_text(advice_meta_, "小智 · 已结合牌墙/弃牌/危险度");
        lv_label_set_text(hint_label_, "AI 建议已更新");
        ESP_LOGI(TAG, "AI advice displayed: %s", text.c_str());
    }

private:
    const char* ScreenName(lv_obj_t* screen) const {
        if (screen == chat_screen_) return "chat";
        if (screen == menu_screen_) return "menu";
        if (screen == setup_screen_) return "setup";
        if (screen == ready_screen_) return "ready";
        if (screen == game_screen_) return "game";
        return "unknown";
    }

    // 读牌页按牌种切换：标题、提示文案、SD 按钮（调用方需已持锁）
    void ShowReadyHintLocked() {
        const bool poker = (selected_type_ == GameType::kPoker);
        if (ready_title_ != nullptr) {
            lv_label_set_text(ready_title_, poker ? "读入扑克" : "读入手牌");
        }
        if (sd_btn_ != nullptr) {
            if (poker) {
                lv_obj_add_flag(sd_btn_, LV_OBJ_FLAG_HIDDEN);
            } else {
                lv_obj_clear_flag(sd_btn_, LV_OBJ_FLAG_HIDDEN);
            }
        }
        if (ready_hint_ == nullptr) return;
        if (poker) {
            lv_label_set_text(ready_hint_,
                              "扑克模式：手牌 5 张。\n"
                              "把摄像头对准手牌，点“网关读牌”；\n"
                              "也可以点“语音”对小智报牌。\n"
                              "点“读入完成”直接发牌开局。");
        } else {
            lv_label_set_text(ready_hint_,
                              "请通过摄像头读入手牌；\n"
                              "把摄像头 JSON 放到 TF 卡 bga4e/cards.json，点“SD读牌”；\n"
                              "也可以点“语音”对小智报牌。");
        }
    }
    void LoadScreen(lv_obj_t* screen) {
        lv_screen_load(screen);
        // 关键：切换屏幕时吞掉当前这次触摸的抬起事件。
        // 否则手指还停在原坐标，新屏幕同位置的按钮会立刻收到一次点击，
        // 表现为“刚进入主界面又马上跳回聊天页”。
        lv_indev_t* indev = lv_indev_active();
        if (indev != nullptr) {
            lv_indev_wait_release(indev);
        }
        ESP_LOGI(TAG, "screen -> %s", ScreenName(screen));
    }

    void CreateMenu() {
        menu_screen_ = lv_obj_create(NULL);
        StyleScreen(menu_screen_);

        lv_obj_t* top = lv_obj_create(menu_screen_);
        lv_obj_set_pos(top, 0, 0);
        lv_obj_set_size(top, 800, 92);
        lv_obj_set_style_bg_color(top, lv_color_hex(COLOR_TABLE), 0);
        lv_obj_set_style_bg_opa(top, LV_OPA_COVER, 0);
        lv_obj_set_style_radius(top, 0, 0);
        lv_obj_set_style_border_width(top, 0, 0);
        lv_obj_remove_flag(top, LV_OBJ_FLAG_SCROLLABLE);
        MakeLabel(top, "BGA4E 牌局助手", &font_bga_30_4, COLOR_GOLD, 24, 14);
        net_label_ = MakeLabel(top, "离线版 · 不依赖后端 / WiFi", &font_puhui_20_4, 0xD7E6DC, 24, 52);

        MakeButton(menu_screen_, "开始牌局", 76, 150, 300, 116, OnOpenSetup, this);
        MakeButton(menu_screen_, "AI 陪玩", 424, 150, 300, 116, OnDemo, this);

        menu_status_ = MakeLabel(menu_screen_, "选择一种方式开始。\nAI 陪玩会自动发牌、自动摸打；别家的暗牌看不到。",
                                 &font_puhui_20_4, COLOR_INK, 76, 306, 650);
        MakeLabel(menu_screen_, "提示：点右侧“语音”可以和小智说话。\n"
                                "4.3C 的 BOOT 键与屏幕数据脚复用，不能当功能键。",
                  &font_puhui_20_4, COLOR_MUTED, 76, 378, 650);
        // 不要放在 (680,22)：聊天页的“牌局”按钮在 (700,36,84,36)，
        // 两块触摸区域重叠会在切屏瞬间被同一次抬手误触。
        MakeButton(menu_screen_, "语音", 680, 100, 90, 44, OnChat, this);
        listen_btn_ = MakeButton(menu_screen_, table_listen_ ? "一直听" : "按键说",
                                 556, 100, 116, 44, OnToggleListen, this);
    }

    void CreateSetup() {
        setup_screen_ = lv_obj_create(NULL);
        StyleScreen(setup_screen_);

        lv_obj_t* top = lv_obj_create(setup_screen_);
        lv_obj_set_pos(top, 0, 0);
        lv_obj_set_size(top, 800, 70);
        lv_obj_set_style_bg_color(top, lv_color_hex(COLOR_TABLE), 0);
        lv_obj_set_style_bg_opa(top, LV_OPA_COVER, 0);
        lv_obj_set_style_radius(top, 0, 0);
        lv_obj_set_style_border_width(top, 0, 0);
        lv_obj_remove_flag(top, LV_OBJ_FLAG_SCROLLABLE);
        MakeLabel(top, "开始牌局", &font_bga_30_4, COLOR_GOLD, 24, 14);
        MakeButton(top, "语音", 576, 14, 84, 42, OnChat, this);
        MakeButton(top, "返回", 680, 14, 90, 42, OnMenu, this);

        MakeLabel(setup_screen_, "游戏类型", &font_puhui_20_4, COLOR_MUTED, 80, 104);
        type_buttons_[0] = MakeButton(setup_screen_, "麻将", 80, 140, 190, 64,
                                      OnTypeMahjong, this);
        type_buttons_[1] = MakeButton(setup_screen_, "扑克", 290, 140, 190, 64,
                                      OnTypePoker, this);

        MakeLabel(setup_screen_, "你的座位", &font_puhui_20_4, COLOR_MUTED, 80, 236);
        seat_buttons_[0] = MakeButton(setup_screen_, "东", 80, 272, 140, 60,
                                      OnSeatEast, this);
        seat_buttons_[1] = MakeButton(setup_screen_, "南", 238, 272, 140, 60,
                                      OnSeatSouth, this);
        seat_buttons_[2] = MakeButton(setup_screen_, "西", 396, 272, 140, 60,
                                      OnSeatWest, this);
        seat_buttons_[3] = MakeButton(setup_screen_, "北", 554, 272, 140, 60,
                                      OnSeatNorth, this);

        setup_hint_ = MakeLabel(setup_screen_, "", &font_puhui_20_4, COLOR_INK,
                                80, 356, 640);
        MakeButton(setup_screen_, "下一步", 560, 396, 180, 56, OnSetupNext, this);
        UpdateSetupLocked();
    }

    void CreateReady() {
        ready_screen_ = lv_obj_create(NULL);
        StyleScreen(ready_screen_);

        lv_obj_t* top = lv_obj_create(ready_screen_);
        lv_obj_set_pos(top, 0, 0);
        lv_obj_set_size(top, 800, 70);
        lv_obj_set_style_bg_color(top, lv_color_hex(COLOR_TABLE), 0);
        lv_obj_set_style_bg_opa(top, LV_OPA_COVER, 0);
        lv_obj_set_style_radius(top, 0, 0);
        lv_obj_set_style_border_width(top, 0, 0);
        lv_obj_remove_flag(top, LV_OBJ_FLAG_SCROLLABLE);
        ready_title_ = MakeLabel(top, "读入手牌", &font_bga_30_4, COLOR_GOLD, 24, 14);
        MakeButton(top, "语音", 580, 14, 84, 42, OnChat, this);
        MakeButton(top, "返回", 680, 14, 90, 42, OnBackSetup, this);

        ready_hint_ = MakeLabel(ready_screen_,
                                "请通过摄像头读入手牌；\n"
                                "把摄像头 JSON 放到 TF 卡 bga4e/cards.json，点“SD读牌”；\n"
                                "也可以点“语音”对小智报牌，例如：\n"
                                "“我手里有一万、二万、三条……”",
                                &font_puhui_20_4, COLOR_INK, 70, 116, 660);
        MakeButton(ready_screen_, "读入完成", 96, 336, 160, 64, OnHandReady, this);
        MakeButton(ready_screen_, "网关读牌", 272, 336, 160, 64, OnNetRead, this);
        sd_btn_ = MakeButton(ready_screen_, "SD读牌", 448, 336, 150, 64, OnSdRead, this);
        MakeButton(ready_screen_, "返回设置", 614, 336, 160, 64, OnBackSetup, this);
    }

    void CreateGame() {
        game_screen_ = lv_obj_create(NULL);
        StyleScreen(game_screen_);

        lv_obj_t* top = lv_obj_create(game_screen_);
        lv_obj_set_pos(top, 0, 0);
        lv_obj_set_size(top, 800, 58);
        lv_obj_set_style_bg_color(top, lv_color_hex(COLOR_TABLE), 0);
        lv_obj_set_style_bg_opa(top, LV_OPA_COVER, 0);
        lv_obj_set_style_radius(top, 0, 0);
        lv_obj_set_style_border_width(top, 0, 0);
        lv_obj_remove_flag(top, LV_OBJ_FLAG_SCROLLABLE);
        game_title_ = MakeLabel(top, "离线牌局", &font_bga_30_4, COLOR_GOLD, 18, 10, 468);
        lv_label_set_long_mode(game_title_, LV_LABEL_LONG_DOT);
        // 计分板从顶栏移走：标题一长就会横向盖住它。放到 info 面板右侧。

        MakeButton(top, "建议", 500, 11, 66, 36, OnAdvice, this);
        MakeButton(top, "理牌", 570, 11, 66, 36, OnSort, this);
        MakeButton(top, "语音", 640, 11, 66, 36, OnChat, this);
        MakeButton(top, "菜单", 710, 11, 80, 36, OnMenu, this);

        lv_obj_t* info = MakePanel(game_screen_, 12, 64, 776, 40);
        turn_label_ = MakeLabel(info, "当前：— · 牌墙 —", &font_puhui_20_4,
                                COLOR_INK, 12, 2, 470);
        game_status_ = MakeLabel(info, "准备中", &font_bga_16_4, COLOR_TABLE, 492, 4, 272);
        lv_obj_set_style_text_align(game_status_, LV_TEXT_ALIGN_RIGHT, 0);
        hint_label_ = MakeLabel(info, "", &font_bga_14_1, COLOR_MUTED, 12, 22, 750);

        // 牌桌背景。四个玩家区按“自己永远在下家”旋转：下=自己，右=下家，上=对家，左=上家。
        lv_obj_t* table = lv_obj_create(game_screen_);
        lv_obj_set_pos(table, 12, 108);
        lv_obj_set_size(table, 776, 304);
        lv_obj_set_style_bg_color(table, lv_color_hex(COLOR_TABLE), 0);
        lv_obj_set_style_bg_opa(table, LV_OPA_COVER, 0);
        lv_obj_set_style_radius(table, 18, 0);
        lv_obj_set_style_border_width(table, 0, 0);
        lv_obj_remove_flag(table, LV_OBJ_FLAG_SCROLLABLE);

        CreateZone(0, 150, 110, 500, 88, false, false);   // 对家
        CreateZone(1, 656, 110, 132, 300, true, false);   // 下家（右）
        CreateZone(2, 150, 304, 500, 106, false, true);   // 自己（下）
        CreateZone(3, 12, 110, 132, 300, true, false);    // 上家（左）

        // 中心信息区：原来只有 84px 高，文字和按钮挤在一起互相遮挡。
        // 现在 104px，能完整放下 3 行建议；按钮全部移到屏幕底部。
        lv_obj_t* center = MakePanel(game_screen_, 150, 198, 500, 104);
        last_label_ = MakeLabel(center, "最近出牌：—", &font_bga_14_1, COLOR_RED, 10, 0, 480);
        advice_action_ = MakeLabel(center, "等待牌局…", &font_puhui_20_4, COLOR_TABLE,
                                   10, 16, 480);
        advice_reason_ = MakeLabel(center, "点“建议”后对小智说：给我建议。",
                                   &font_bga_14_1, COLOR_INK, 10, 40, 480);
        lv_obj_set_height(advice_reason_, 48);
        advice_meta_ = MakeLabel(center, "", &font_bga_14_1, COLOR_MUTED, 10, 88, 480);
        // 操作按钮统一放在屏幕底部（原位置会盖住建议文字）
        chi_btn_ = MakeButton(game_screen_, "吃", 248, 420, 56, 40, OnChi, this);
        peng_btn_ = MakeButton(game_screen_, "碰", 310, 420, 56, 40, OnPeng, this);
        gang_btn_ = MakeButton(game_screen_, "杠", 372, 420, 56, 40, OnGang, this);
        hu_btn_ = MakeButton(game_screen_, "胡", 434, 420, 56, 40, OnHu, this);
        pass_btn_ = MakeButton(game_screen_, "过", 496, 420, 56, 40, OnPass, this);
        lv_obj_add_flag(chi_btn_, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(peng_btn_, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(gang_btn_, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(hu_btn_, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(pass_btn_, LV_OBJ_FLAG_HIDDEN);

        poker_draw_btn_ = MakeButton(game_screen_, "摸牌", 225, 420, 76, 40,
                                     OnPokerDraw, this);
        poker_take_btn_ = MakeButton(game_screen_, "拿弃牌", 307, 420, 84, 40,
                                     OnPokerTake, this);
        poker_cabo_btn_ = MakeButton(game_screen_, "CABO", 397, 420, 76, 40,
                                     OnPokerCabo, this);
        poker_next_btn_ = MakeButton(game_screen_, "下一轮", 479, 420, 84, 40,
                                     OnPokerNext, this);
        lv_obj_add_flag(poker_draw_btn_, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(poker_take_btn_, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(poker_cabo_btn_, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(poker_next_btn_, LV_OBJ_FLAG_HIDDEN);
    }

    struct ZoneUi {
        lv_obj_t* panel = nullptr;
        lv_obj_t* name = nullptr;
        lv_obj_t* hand_row = nullptr;
        lv_obj_t* discard_row = nullptr;
        lv_obj_t* meld = nullptr;
        lv_obj_t* discard_cells[10] = {};
        lv_obj_t* discard_labels[10] = {};
        bool vertical = false;
        bool own = false;
        int seat = 0;
        std::string hand_sig;   // 手牌行内容签名：没变就不重建，避免吃掉点击
    };

    void CreateZone(int index, int x, int y, int w, int h, bool vertical, bool own) {
        ZoneUi& zone = zones_[index];
        zone.vertical = vertical;
        zone.own = own;
        zone.panel = MakePanel(game_screen_, x, y, w, h);
        zone.name = MakeLabel(zone.panel, "", &font_bga_16_4, COLOR_INK, 8, 1, w - 16);

        zone.hand_row = lv_obj_create(zone.panel);
        lv_obj_set_pos(zone.hand_row, 8, 18);
        lv_obj_set_size(zone.hand_row, w - 16, vertical ? 152 : (own ? 42 : 36));
        lv_obj_set_style_bg_opa(zone.hand_row, LV_OPA_TRANSP, 0);
        lv_obj_set_style_border_width(zone.hand_row, 0, 0);
        lv_obj_set_style_pad_all(zone.hand_row, 0, 0);
        lv_obj_set_style_pad_column(zone.hand_row, 2, 0);
        lv_obj_set_style_pad_row(zone.hand_row, 2, 0);
        lv_obj_set_flex_flow(zone.hand_row, LV_FLEX_FLOW_ROW_WRAP);
        lv_obj_remove_flag(zone.hand_row, LV_OBJ_FLAG_SCROLLABLE);

        zone.discard_row = lv_obj_create(zone.panel);
        lv_obj_set_pos(zone.discard_row, 8, vertical ? 174 : (own ? 62 : 56));
        lv_obj_set_size(zone.discard_row, w - 16, vertical ? 72 : 22);
        lv_obj_set_style_bg_opa(zone.discard_row, LV_OPA_TRANSP, 0);
        lv_obj_set_style_border_width(zone.discard_row, 0, 0);
        lv_obj_set_style_pad_all(zone.discard_row, 0, 0);
        lv_obj_set_style_pad_column(zone.discard_row, 2, 0);
        lv_obj_set_style_pad_row(zone.discard_row, 2, 0);
        lv_obj_set_flex_flow(zone.discard_row, LV_FLEX_FLOW_ROW_WRAP);
        lv_obj_remove_flag(zone.discard_row, LV_OBJ_FLAG_SCROLLABLE);

        for (int i = 0; i < 10; ++i) {
            lv_obj_t* cell = lv_obj_create(zone.discard_row);
            lv_obj_set_size(cell, vertical ? 34 : 34, vertical ? 18 : 20);
            lv_obj_set_style_bg_color(cell, lv_color_hex(0xEFE8DA), 0);
            lv_obj_set_style_bg_opa(cell, LV_OPA_COVER, 0);
            lv_obj_set_style_border_color(cell, lv_color_hex(0xD8CDB9), 0);
            lv_obj_set_style_border_width(cell, 1, 0);
            lv_obj_set_style_radius(cell, 3, 0);
            lv_obj_set_style_pad_all(cell, 0, 0);
            lv_obj_remove_flag(cell, LV_OBJ_FLAG_SCROLLABLE);
            zone.discard_cells[i] = cell;
            zone.discard_labels[i] = MakeLabel(cell, "", &font_bga_14_1, COLOR_INK, 0, 1);
            lv_obj_set_size(zone.discard_labels[i], vertical ? 34 : 34, 18);
            lv_obj_set_style_text_align(zone.discard_labels[i], LV_TEXT_ALIGN_CENTER, 0);
        }

        zone.meld = MakeLabel(zone.panel, "", &font_bga_14_1, COLOR_MUTED, 7,
                              vertical ? 252 : (own ? 86 : 80), w - 14);
    }

    void CreateChatReturnButton() {
        return_btn_ = MakeButton(chat_screen_, "牌局", 700, 36, 84, 36,
                                 OnShowGame, this);
    }

    void UpdateSetupLocked() {
        if (setup_hint_ == nullptr) return;
        bool poker = selected_type_ == GameType::kPoker;
        if (poker && selected_seat_ != 1 && selected_seat_ != 3) {
            selected_seat_ = 1;  // 扑克只有南北两家，默认坐南
        }
        for (int i = 0; i < 2; ++i) {
            lv_obj_set_style_bg_color(type_buttons_[i],
                                      lv_color_hex(i == static_cast<int>(selected_type_)
                                                       ? COLOR_GOLD : COLOR_TABLE), 0);
        }
        for (int i = 0; i < 4; ++i) {
            bool allowed = !poker || i == 1 || i == 3;
            if (allowed) {
                lv_obj_clear_flag(seat_buttons_[i], LV_OBJ_FLAG_HIDDEN);
            } else {
                lv_obj_add_flag(seat_buttons_[i], LV_OBJ_FLAG_HIDDEN);
            }
            lv_obj_set_style_bg_color(seat_buttons_[i],
                                      lv_color_hex(i == selected_seat_ ? COLOR_GOLD
                                                                       : COLOR_TABLE), 0);
        }
        const char* type_hint = poker ? "扑克（南北两家）" : "麻将（东南西北四家）";
        const char* mode_hint = pending_demo_ ? "AI 陪玩：自动摸打"
                                              : "真实模式：等你操作";
        char hint[220];
        snprintf(hint, sizeof(hint), "%s · %s。\n已选择：%s · %s家。%s",
                 mode_hint, type_hint, LocalGame::TypeName(selected_type_),
                 LocalGame::SeatName(selected_seat_),
                 poker ? "下一步直接发牌开始。"
                       : (pending_demo_ ? "下一步直接生成手牌并开始。"
                                        : "下一步会提示通过摄像头读入手牌。"));
        lv_label_set_text(setup_hint_, hint);
    }

    void ShowGame() {
        DisplayLockGuard lock(display_);
        LoadScreen(game_screen_);
        UpdateGameLocked();
    }

    void StartSelected(bool demo, bool skip_ready) {
        if (selected_type_ == GameType::kMahjong && !skip_ready) {
            DisplayLockGuard lock(display_);
            LoadScreen(ready_screen_);
            return;
        }
        ESP_LOGI(TAG, "start selected: type=%d seat=%d demo=%d skip_ready=%d",
                 static_cast<int>(selected_type_), selected_seat_, demo, skip_ready);
        LocalGame::Instance().Start(selected_type_, selected_seat_, demo);
        ESP_LOGI(TAG, "game started, active=%d", LocalGame::Instance().active());
        ShowGame();
    }

    void UpdateZone(ZoneUi& zone, const GameView& view, int seat) {
        const PlayerView& player = view.players[seat];
        zone.seat = seat;
        zone.own = (seat == view.my_seat);
        bool hidden = !zone.own;
        if (view.poker) {
            hidden = !zone.own && !view.poker_round_over;
        }

        char name[96];
        snprintf(name, sizeof(name), "%s%s  %d张%s",
                 view.poker ? player.name.c_str() : LocalGame::SeatName(seat),
                 seat == view.current_player ? "·当前" : "",
                 player.hand_count,
                 player.meld_count > 0 ? (hidden ? " · 副露明牌" : " · 副露") : "");
        lv_label_set_text(zone.name, name);

        bool current = seat == view.current_player && !view.finished;
        lv_obj_set_style_border_color(zone.panel,
                                      lv_color_hex(current ? COLOR_GOLD : 0xD8CDB9), 0);
        lv_obj_set_style_border_width(zone.panel, current ? 2 : 1, 0);

        // 扑克真实模式：本轮没结束就允许点手牌。
        // 之前只在“轮到我、且已经摸完”时可点，状态一旦不对（比如弃牌没记上），
        // 点牌完全没反应，人会以为“打出去了”，实际什么都没发生。
        // 现在点了不合规则会明确显示原因。
        const bool tappable =
            zone.own && (view.poker ? (!view.poker_round_over && !view.poker_match_over)
                                    : view.can_discard);
        // 手牌行每 0.5 秒重建一次会吃掉正在进行的点击（按下与抬起之间对象被销毁），
        // 表现就是“点了有时没反应”。只有内容真的变了才重建。
        std::string sig = hidden ? "H" : "";
        sig += tappable ? "1" : "0";
        if (!hidden) {
            for (const auto& t : player.hand) {
                sig += '|';
                sig += t;
            }
        }
        if (sig != zone.hand_sig) {
            zone.hand_sig = sig;
            lv_obj_clean(zone.hand_row);
            if (hidden) {
                lv_obj_t* back = MakeLabel(zone.hand_row, "暗牌", &font_bga_16_4,
                                           COLOR_MUTED, 0, 0);
                lv_obj_set_style_text_align(back, LV_TEXT_ALIGN_CENTER, 0);
                lv_obj_set_width(back, zone.vertical ? 108 : 120);
            } else {
                for (const auto& tile_name : player.hand) {
                    // 侧面牌至少 30px 宽：“一万”两个 14 号字需要 28px，26px 会被裁字
                    int w = zone.own ? 32 : (zone.vertical ? 30 : 32);
                    int h = zone.own ? 38 : (zone.vertical ? 28 : 32);
                    lv_obj_t* tile = MakeMiniTile(zone.hand_row, tile_name, w, h, tappable);
                    if (tappable) {
                        lv_obj_add_event_cb(tile, OnTileClicked, LV_EVENT_CLICKED, this);
                    }
                }
            }
        }

        std::string meld_text;
        for (const auto& meld : player.melds) {
            if (!meld_text.empty()) {
                meld_text += " ";
            }
            meld_text += meld;
        }
        lv_label_set_text(zone.meld, meld_text.empty() ? " " : meld_text.c_str());

        const auto& discards = player.discards;
        int start = std::max(0, static_cast<int>(discards.size()) - 10);
        for (int j = 0; j < 10; ++j) {
            int index = start + j;
            lv_obj_t* cell = zone.discard_cells[j];
            lv_obj_t* label = zone.discard_labels[j];
            if (index < static_cast<int>(discards.size())) {
                lv_label_set_text(label, discards[index].c_str());
                // 麻将看“谁打的最后一张”，扑克是公共弃牌堆，高亮最新一张
                bool latest =
                    index == static_cast<int>(discards.size()) - 1 &&
                    (view.poker || (view.last_discard_player == seat && !view.last_claimed));
                lv_obj_set_style_bg_color(cell,
                                          lv_color_hex(latest ? 0xF6E7B8 : 0xFFFFFF), 0);
                lv_obj_set_style_border_color(cell, lv_color_hex(0xC8B89B), 0);
            } else {
                lv_label_set_text(label, "");
                lv_obj_set_style_bg_color(cell, lv_color_hex(0xEFE8DA), 0);
                lv_obj_set_style_border_color(cell, lv_color_hex(0xE0D6C5), 0);
            }
        }
    }

    void UpdatePokerLocked(const GameView& view) {
        char title[96];
        snprintf(title, sizeof(title), "%s｜Cabo 扑克 · 第 %d 轮",
                 view.demo ? "AI 陪玩" : source_.c_str(), view.poker_round);
        lv_label_set_text(game_title_, title);

        char status[160];
        if (view.poker_match_over) {
            snprintf(status, sizeof(status), "比赛结束  你 %d : %d 对手",
                     view.poker_score_me, view.poker_score_opp);
        } else {
            snprintf(status, sizeof(status), "你 %d : %d 对手 · 抽牌堆 %d",
                     view.poker_score_me, view.poker_score_opp, view.wall_remaining);
        }
        lv_label_set_text(game_status_, status);

        char turn[220];
        if (view.poker_waiting_opp_hand) {
            snprintf(turn, sizeof(turn), "亮牌：请报双方各 5 张手牌");
        } else if (view.poker_round_over) {
            snprintf(turn, sizeof(turn), "本轮结束：%s", view.poker_result.c_str());
        } else if (view.current_player != 0 && view.awaiting_discard) {
            snprintf(turn, sizeof(turn), "对家已摸牌 · 等他打出后告诉我");
        } else if (view.current_player != 0) {
            snprintf(turn, sizeof(turn), "对家回合 · 盲摸或拿弃牌堆顶");
        } else if (view.awaiting_discard) {
            snprintf(turn, sizeof(turn), "当前：%s · 请点手牌弃一张",
                     view.current_name.c_str());
        } else {
            snprintf(turn, sizeof(turn), view.demo ? "当前：%s · 摸一张或拿弃牌堆顶"
                                                   : "当前：%s · 读牌或拿弃牌堆顶",
                     view.current_name.c_str());
        }
        lv_label_set_text(turn_label_, turn);

        if (view.poker_match_over) {
            lv_label_set_text(hint_label_, view.poker_result.c_str());
        } else if (view.poker_waiting_opp_hand) {
            lv_label_set_text(hint_label_,
                              "亮牌：请说“我的是 红桃3、黑桃K…，对家的是 梅花2、方片A…”");
        } else if (view.poker_round_over) {
            lv_label_set_text(hint_label_, "点“下一轮”重新发牌；先到 10 分获胜");
        } else if (view.current_player != 0 && view.awaiting_discard) {
            lv_label_set_text(hint_label_, "对家打了哪张？说“对家打 梅花5”");
        } else if (view.current_player != 0) {
            lv_label_set_text(hint_label_,
                              "对家回合：说“对家盲摸”或“对家拿了弃牌堆顶的红桃3”");
        } else if (view.awaiting_discard) {
            lv_label_set_text(hint_label_,
                              "已摸牌：点自己的手牌弃一张（本回合不能再喊 Cabo）");
        } else if (view.poker_can_cabo) {
            lv_label_set_text(hint_label_, view.demo
                ? "可以摸牌、拿弃牌，或直接喊 CABO"
                : "把摸到的牌放摄像头前点“读牌”，或拿弃牌/CABO");
        } else {
            lv_label_set_text(hint_label_, view.demo ? "摸一张或拿弃牌"
                                                     : "把摸到的牌放摄像头前点“读牌”");
        }

        if (view.last_discard.empty()) {
            lv_label_set_text(last_label_, "弃牌堆：空");
        } else {
            char last[120];
            snprintf(last, sizeof(last), "弃牌堆顶：%s（可拿）",
                     view.last_discard.c_str());
            lv_label_set_text(last_label_, last);
        }

        // 扑克只显示上下两家：上=对手，下=自己。
        lv_obj_clear_flag(zones_[0].panel, LV_OBJ_FLAG_HIDDEN);
        lv_obj_clear_flag(zones_[2].panel, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(zones_[1].panel, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(zones_[3].panel, LV_OBJ_FLAG_HIDDEN);
        UpdateZone(zones_[0], view, 1);
        UpdateZone(zones_[2], view, 0);

        lv_obj_add_flag(chi_btn_, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(peng_btn_, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(gang_btn_, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(hu_btn_, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(pass_btn_, LV_OBJ_FLAG_HIDDEN);

        auto show = [](lv_obj_t* btn, bool visible) {
            if (visible) lv_obj_clear_flag(btn, LV_OBJ_FLAG_HIDDEN);
            else lv_obj_add_flag(btn, LV_OBJ_FLAG_HIDDEN);
        };
        // 真实牌桌：只要本轮没结束就一直显示“读牌”。
        // 之前只在“轮到我 + 还没摸”时显示，一旦漏报对家动作、回合指针停在对面，
        // 按钮会直接消失，用户点屏幕上的空位当然“没反应”。
        // 点了以后 PokerDrawCardEx 会以本人的动作把回合拉回来。
        show(poker_draw_btn_,
             view.demo ? view.poker_can_draw
                       : (!view.poker_round_over && !view.poker_match_over));
        show(poker_take_btn_, view.poker_can_take);
        show(poker_cabo_btn_, view.poker_can_cabo);
        show(poker_next_btn_, view.poker_round_over && !view.poker_match_over);
        if (lv_obj_t* draw_label = lv_obj_get_child(poker_draw_btn_, 0)) {
            lv_label_set_text(draw_label, view.demo ? "摸牌" : "读牌");
        }

        if (view.poker_round_over) {
            lv_label_set_text(advice_action_, view.poker_result.c_str());
            lv_label_set_text(advice_reason_, view.poker_match_over
                                                 ? "比赛结束，点“菜单”返回"
                                                 : "点“下一轮”继续");
            lv_label_set_text(advice_meta_, "");
        } else {
            UpdateAdviceLocked();
        }

        // 读牌/语音确认的即时反馈（“正在读牌…”“已记下摸到 X”“画面里只看到你已有的…”）
        // 必须在这里再盖一次：TaskLoop 每 0.5 秒重绘一次，不盖就被擦掉了 ——
        // 之前扑克分支直接 return，sync_note_ 从来没显示过，表现就是“点读牌没反应”。
        if (!sync_note_.empty()) {
            if (lv_tick_get() < sync_note_until_) {
                lv_label_set_text(hint_label_, sync_note_.c_str());
            } else {
                sync_note_.clear();
            }
        }
    }

    void UpdateGameLocked() {
        GameView view = LocalGame::Instance().View();
        int advice_stamp = view.turn * 1000 + view.wall_remaining * 7 +
                           view.current_player * 131 + (view.awaiting_claim ? 1 : 0) +
                           (view.finished ? 17 : 0);
        if (advice_stamp != advice_stamp_) {
            advice_stamp_ = advice_stamp;
            ai_advice_text_.clear();
            ai_advice_pending_.store(false);
        }
        if (ai_advice_pending_.load() && xTaskGetTickCount() > ai_advice_deadline_) {
            ai_advice_pending_.store(false);
            ai_advice_text_.clear();
        }
        if (!view.active) {
            lv_label_set_text(game_title_, (source_ + "｜离线牌局").c_str());
            lv_label_set_text(game_status_, "未开始");
            lv_label_set_text(turn_label_, "当前：— · 牌墙 —");
            lv_label_set_text(hint_label_, "");
            lv_label_set_text(last_label_, "最近出牌：—");
            return;
        }
        if (view.poker) {
            UpdatePokerLocked(view);
            return;
        }
        lv_obj_clear_flag(zones_[0].panel, LV_OBJ_FLAG_HIDDEN);
        lv_obj_clear_flag(zones_[1].panel, LV_OBJ_FLAG_HIDDEN);
        lv_obj_clear_flag(zones_[2].panel, LV_OBJ_FLAG_HIDDEN);
        lv_obj_clear_flag(zones_[3].panel, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(poker_draw_btn_, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(poker_take_btn_, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(poker_cabo_btn_, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(poker_next_btn_, LV_OBJ_FLAG_HIDDEN);

        char title[80];
        snprintf(title, sizeof(title), "%s｜%s · %s家",
                 view.demo ? "AI 陪玩" : source_.c_str(),
                 LocalGame::TypeName(view.type), LocalGame::SeatName(view.my_seat));
        lv_label_set_text(game_title_, title);

        char status[120];
        if (view.finished) {
            snprintf(status, sizeof(status), "第 %d 巡 · %s", view.turn, view.result.c_str());
        } else {
            snprintf(status, sizeof(status), "第 %d 巡 · 牌墙 %d", view.turn,
                     view.wall_remaining);
        }
        lv_label_set_text(game_status_, status);

        char turn[220];
        if (view.awaiting_claim) {
            snprintf(turn, sizeof(turn), "当前：%s · 你可以对 %s 选择吃/碰/胡/过",
                     view.current_name.c_str(), view.claim_tile.c_str());
        } else if (view.can_discard) {
            snprintf(turn, sizeof(turn), "当前：%s（你）· 请点手牌出牌",
                     view.current_name.c_str());
        } else if (view.my_turn) {
            snprintf(turn, sizeof(turn), "当前：%s（你）· 等待摸牌/读牌",
                     view.current_name.c_str());
        } else {
            snprintf(turn, sizeof(turn), "当前：%s · 你：%s", view.current_name.c_str(),
                     LocalGame::SeatName(view.my_seat));
        }
        lv_label_set_text(turn_label_, turn);

        if (view.finished) {
            lv_label_set_text(hint_label_, view.result.c_str());
        } else if (view.awaiting_claim) {
            lv_label_set_text(hint_label_, "点“吃/碰/胡”，或点“过”继续");
        } else if (view.can_hu) {
            lv_label_set_text(hint_label_, "已经成胡，点“胡”结算本局");
        } else if (view.can_discard) {
            lv_label_set_text(hint_label_, "点自己的手牌出牌；吃碰后手牌数会同步更新");
        } else {
            lv_label_set_text(hint_label_, "别家的暗牌看不到，只能看弃牌和副露");
        }
        // 自动记牌/记牌器拒收的反馈优先显示几秒，否则 1.2 s 一次的重绘会把它冲掉
        if (!sync_note_.empty()) {
            if (lv_tick_get() < sync_note_until_) {
                lv_label_set_text(hint_label_, sync_note_.c_str());
            } else {
                sync_note_.clear();
            }
        }

        if (view.last_discard.empty()) {
            lv_label_set_text(last_label_, "最近出牌：—");
        } else {
            char last[120];
            snprintf(last, sizeof(last), "最近出牌：%s %s%s",
                     LocalGame::SeatName(view.last_discard_player),
                     view.last_discard.c_str(), view.last_claimed ? "（已吃碰）" : "");
            lv_label_set_text(last_label_, last);
        }

        // 按现实方位固定：上北、右东、下南、左西。
        UpdateZone(zones_[0], view, 3);
        UpdateZone(zones_[1], view, 0);
        UpdateZone(zones_[2], view, 1);
        UpdateZone(zones_[3], view, 2);

        if (view.awaiting_claim) {
            lv_obj_clear_flag(chi_btn_, LV_OBJ_FLAG_HIDDEN);
            lv_obj_clear_flag(peng_btn_, LV_OBJ_FLAG_HIDDEN);
            lv_obj_clear_flag(gang_btn_, LV_OBJ_FLAG_HIDDEN);
            lv_obj_clear_flag(hu_btn_, LV_OBJ_FLAG_HIDDEN);
            lv_obj_clear_flag(pass_btn_, LV_OBJ_FLAG_HIDDEN);
            if (!view.can_chi) {
                lv_obj_add_flag(chi_btn_, LV_OBJ_FLAG_HIDDEN);
            }
            if (!view.can_peng) {
                lv_obj_add_flag(peng_btn_, LV_OBJ_FLAG_HIDDEN);
            }
            if (!view.claim_can_gang) {
                lv_obj_add_flag(gang_btn_, LV_OBJ_FLAG_HIDDEN);
            }
            if (!view.claim_can_hu) {
                lv_obj_add_flag(hu_btn_, LV_OBJ_FLAG_HIDDEN);
            }
        } else if (view.can_hu) {
            lv_obj_add_flag(chi_btn_, LV_OBJ_FLAG_HIDDEN);
            lv_obj_add_flag(peng_btn_, LV_OBJ_FLAG_HIDDEN);
            lv_obj_add_flag(gang_btn_, LV_OBJ_FLAG_HIDDEN);
            lv_obj_add_flag(pass_btn_, LV_OBJ_FLAG_HIDDEN);
            lv_obj_clear_flag(hu_btn_, LV_OBJ_FLAG_HIDDEN);
        } else {
            lv_obj_add_flag(chi_btn_, LV_OBJ_FLAG_HIDDEN);
            lv_obj_add_flag(peng_btn_, LV_OBJ_FLAG_HIDDEN);
            lv_obj_add_flag(gang_btn_, LV_OBJ_FLAG_HIDDEN);
            lv_obj_add_flag(hu_btn_, LV_OBJ_FLAG_HIDDEN);
            lv_obj_add_flag(pass_btn_, LV_OBJ_FLAG_HIDDEN);
        }

        if (view.awaiting_claim) {
            char claim[160];
            snprintf(claim, sizeof(claim), "可对 %s：%s%s%s%s", view.claim_tile.c_str(),
                     view.can_chi ? "吃 " : "", view.can_peng ? "碰 " : "",
                     view.claim_can_gang ? "杠 " : "", view.claim_can_hu ? "胡" : "");
            lv_label_set_text(advice_action_, claim);
            lv_obj_add_flag(advice_reason_, LV_OBJ_FLAG_HIDDEN);
            lv_obj_add_flag(advice_meta_, LV_OBJ_FLAG_HIDDEN);
            lv_label_set_text(advice_reason_, "");
            lv_label_set_text(advice_meta_, "");
        } else {
            lv_obj_clear_flag(advice_reason_, LV_OBJ_FLAG_HIDDEN);
            lv_obj_clear_flag(advice_meta_, LV_OBJ_FLAG_HIDDEN);
            UpdateAdviceLocked();
        }
    }

    void UpdateAdviceLocked() {
        if (ai_advice_pending_.load() && ai_advice_text_.empty()) {

            lv_obj_clear_flag(advice_reason_, LV_OBJ_FLAG_HIDDEN);
            lv_label_set_text(advice_action_, "正在准备 AI 分析");
            lv_label_set_text(advice_reason_,
                              "请对小智说：给我建议。小智会结合牌墙、弃牌和危险度回答。");
            lv_label_set_text(advice_meta_, "本地规则引擎已算好事实，等待小智组织语言");
            return;
        }
        if (!ai_advice_text_.empty()) {
            lv_obj_clear_flag(advice_reason_, LV_OBJ_FLAG_HIDDEN);
            lv_obj_clear_flag(advice_meta_, LV_OBJ_FLAG_HIDDEN);
            lv_label_set_text(advice_action_, "AI 建议");
            lv_label_set_text(advice_reason_, ai_advice_text_.c_str());
            lv_label_set_text(advice_meta_, "小智 · 已结合牌墙/弃牌/危险度");
            return;
        }
        AdviceView advice = LocalGame::Instance().Advice();
        lv_label_set_text(advice_action_, advice.action.c_str());
        lv_label_set_text(advice_reason_, advice.reason.c_str());
        lv_label_set_text(advice_meta_, advice.meta.c_str());
    }

    static void OnTileClicked(lv_event_t* e) {
        auto* self = static_cast<MahjongUiImpl*>(lv_event_get_user_data(e));
        // 事件从牌面文字冒泡到牌块，current_target 才是注册回调的牌块；
        // 用 target 会取到文字子对象，index 恒为 0。
        lv_obj_t* target = static_cast<lv_obj_t*>(lv_event_get_current_target(e));
        int index = lv_obj_get_index(target);
        std::string error;
        GameView view = LocalGame::Instance().View();
        bool ok = view.poker
                      ? LocalGame::Instance().PokerDiscard(index, &error)
                      : LocalGame::Instance().DiscardIndex(
                            LocalGame::Instance().my_seat(), index, &error);
        DisplayLockGuard lock(self->display_);
        if (!ok) {
            // 直接写 hint_label_ 会被 0.5 秒一次的重绘冲掉，看起来像“点了没反应”
            self->sync_note_ = error;
            self->sync_note_until_ = lv_tick_get() + 8000;
            self->UpdateGameLocked();
            return;
        }
        self->sync_note_.clear();
        self->UpdateGameLocked();
    }

    static void OnChi(lv_event_t* e) {
        auto* self = static_cast<MahjongUiImpl*>(lv_event_get_user_data(e));
        std::string error;
        bool ok = LocalGame::Instance().Claim(LocalGame::Instance().my_seat(), "chi", &error);
        DisplayLockGuard lock(self->display_);
        if (!ok) {
            lv_label_set_text(self->hint_label_, error.c_str());
            return;
        }
        self->UpdateGameLocked();
    }

    static void OnPeng(lv_event_t* e) {
        auto* self = static_cast<MahjongUiImpl*>(lv_event_get_user_data(e));
        std::string error;
        bool ok = LocalGame::Instance().Claim(LocalGame::Instance().my_seat(), "peng", &error);
        DisplayLockGuard lock(self->display_);
        if (!ok) {
            lv_label_set_text(self->hint_label_, error.c_str());
            return;
        }
        self->UpdateGameLocked();
    }

    static void OnGang(lv_event_t* e) {
        auto* self = static_cast<MahjongUiImpl*>(lv_event_get_user_data(e));
        std::string error;
        bool ok = LocalGame::Instance().Claim(LocalGame::Instance().my_seat(), "gang", &error);
        DisplayLockGuard lock(self->display_);
        if (!ok) {
            lv_label_set_text(self->hint_label_, error.c_str());
            return;
        }
        self->UpdateGameLocked();
    }

    static void OnHu(lv_event_t* e) {
        auto* self = static_cast<MahjongUiImpl*>(lv_event_get_user_data(e));
        std::string error;
        GameView view = LocalGame::Instance().View();
        bool ok = view.awaiting_claim
                      ? LocalGame::Instance().Claim(LocalGame::Instance().my_seat(), "hu", &error)
                      : LocalGame::Instance().Hu(&error);
        DisplayLockGuard lock(self->display_);
        if (!ok) {
            lv_label_set_text(self->hint_label_, error.c_str());
            return;
        }
        self->UpdateGameLocked();
    }

    static void OnPass(lv_event_t* e) {
        auto* self = static_cast<MahjongUiImpl*>(lv_event_get_user_data(e));
        std::string error;
        bool ok = LocalGame::Instance().PassClaim(&error);
        DisplayLockGuard lock(self->display_);
        if (!ok) {
            lv_label_set_text(self->hint_label_, error.c_str());
            return;
        }
        self->UpdateGameLocked();
    }

    static void OnPokerDraw(lv_event_t* e) {
        auto* self = static_cast<MahjongUiImpl*>(lv_event_get_user_data(e));
        if (LocalGame::Instance().demo()) {
            std::string error;
            const bool ok = LocalGame::Instance().PokerDraw(&error);
            DisplayLockGuard lock(self->display_);
            if (!ok) {
                lv_label_set_text(self->hint_label_, error.c_str());
                return;
            }
            self->UpdateGameLocked();
            return;
        }
        // 真实牌桌：读牌要等摄像头出一帧 + 识别（1~3 秒）。
        // 之前是在 LVGL 主线程里同步等 HTTP，这期间界面完全卡住（触摸、重绘全停），
        // 而且出错文字会被 0.5 秒一次的重绘冲掉 —— 表现就是“点读牌根本没反应”。
        // 现在：先立刻反馈“正在读牌…”，再把识别+落库放到后台任务里。
        if (self->poker_reading_.exchange(true)) {
            return;   // 上一次还没读完，忽略连点
        }
        {
            DisplayLockGuard lock(self->display_);
            self->sync_note_ = "正在读牌…（把那 张牌平放到镜头前）";
            self->sync_note_until_ = lv_tick_get() + 6000;
            self->UpdateGameLocked();
            lv_refr_now(lv_display_get_default());
        }
        xTaskCreate([](void* arg) {
            static_cast<MahjongUiImpl*>(arg)->DoPokerRead();
            vTaskDelete(nullptr);
        }, "poker_read", 8192, self, 2, nullptr);
    }

    // 后台读牌：分割全画面 → 跳过手里已有的牌 → 取剩下最大的一张。
    void DoPokerRead() {
        struct ClearFlag {
            std::atomic<bool>* flag;
            ~ClearFlag() { flag->store(false); }
        } clear{&poker_reading_};

        const GameView view = LocalGame::Instance().View();
        std::string exclude;
        const auto& hand = view.players[view.my_seat].hand;
        for (size_t i = 0; i < hand.size(); ++i) {
            if (i != 0) exclude += ",";
            exclude += hand[i];
        }

        std::string name;
        std::string error;
        std::vector<std::string> seen;
        // 关键：先把“手里已有的牌”排除，再取最大。
        // 桌面上五张手牌全在画面里，不排除的话“最大一张”经常就是手里的牌，
        // 用户看到的永远是“已经在你手里了”。
        const bool got = CameraCards::Instance().LoadLargestTile(
            &name, &error, "poker", 4000, &exclude, 0.30f, true, &seen);
        if (!got) {
            std::string question;
            if (!seen.empty()) {
                // 画面里检出的牌全在手里 = 新牌根本不在画面里（或没认出来）
                std::string list;
                for (size_t i = 0; i < seen.size(); ++i) {
                    if (i != 0) list += "、";
                    list += seen[i];
                }
                question = "画面里只看到你已有的 " + list +
                           "，没看到新牌。你摸到的是哪张？直接说牌名，我记上。";
                LocalGame::Instance().SetPendingDrawCard(seen.front());
            } else {
                question = "没读到牌：" + error + "。把牌平放到镜头前再点一次读牌。";
            }
            AskByVoice(question);
            return;
        }

        std::string draw_err;
        const auto r = LocalGame::Instance().PokerDrawCardEx(name, &draw_err);
        if (r == LocalGame::PokerDrawResult::kOk) {
            DisplayLockGuard lock(display_);
            sync_note_ = "已记下你摸到 " + name;
            sync_note_until_ = lv_tick_get() + 8000;
            UpdateGameLocked();
            ESP_LOGI(TAG, "poker read ok: %s", name.c_str());
            return;
        }
        if (r == LocalGame::PokerDrawResult::kDuplicate) {
            LocalGame::Instance().SetPendingDrawCard(name);
            AskByVoice("画面里最大的是 " + name +
                       "，已经在你手里了。你刚摸到的是哪张牌？直接说牌名。");
            return;
        }
        {
            DisplayLockGuard lock(display_);
            sync_note_ = "读牌失败：" + draw_err;
            sync_note_until_ = lv_tick_get() + 10000;
            UpdateGameLocked();
        }
        ESP_LOGW(TAG, "poker read blocked: %s", draw_err.c_str());
    }

    static void OnPokerTake(lv_event_t* e) {
        auto* self = static_cast<MahjongUiImpl*>(lv_event_get_user_data(e));
        std::string error;
        bool ok = LocalGame::Instance().PokerTakeDiscard(&error);
        DisplayLockGuard lock(self->display_);
        if (!ok) {
            self->sync_note_ = error;
            self->sync_note_until_ = lv_tick_get() + 8000;
            self->UpdateGameLocked();
            return;
        }
        self->UpdateGameLocked();
    }

    static void OnPokerCabo(lv_event_t* e) {
        auto* self = static_cast<MahjongUiImpl*>(lv_event_get_user_data(e));
        std::string error;
        bool ok = LocalGame::Instance().PokerCabo(&error);
        DisplayLockGuard lock(self->display_);
        if (!ok) {
            lv_label_set_text(self->hint_label_, error.c_str());
            return;
        }
        self->UpdateGameLocked();
    }

    static void OnPokerNext(lv_event_t* e) {
        auto* self = static_cast<MahjongUiImpl*>(lv_event_get_user_data(e));
        std::string error;
        if (!LocalGame::Instance().PokerNextRound(&error)) {
            DisplayLockGuard lock(self->display_);
            lv_label_set_text(self->hint_label_, error.c_str());
            return;
        }
        // 只重置轮次数据（保留积分）；读牌等用户明确要求再做
        DisplayLockGuard lock(self->display_);
        self->UpdateGameLocked();
    }

    static void OnSort(lv_event_t* e) {
        auto* self = static_cast<MahjongUiImpl*>(lv_event_get_user_data(e));
        LocalGame::Instance().SortMyHand();
        DisplayLockGuard lock(self->display_);
        self->UpdateGameLocked();
    }

    // 定时读牌：每 2 秒只读“画面下方手牌区”。
    // 原则：默认信任、错了才纠正 —— 老人不该为了同步去点按钮。
    //   1) 新结果是当前的 +1 张（摸牌）或 -1 张（打牌）→ 直接落库，底部一行小字。
    //   2) 同张数换牌、差 2 张以上：真牌桌上物理上不可能 → 判为识别错，
    //      静默丢弃这一帧；连续 3 个周期都一样才弹一次确认条（一局最多 2 次）。
    void SyncLoop() {
        uint32_t ticks = 0;
        while (true) {
            // 每分钟打一次栈水位，方便确认 2 秒同步不会再撑爆栈
            if (++ticks % 60 == 0) {
                GameView v = LocalGame::Instance().View();
                ESP_LOGI(TAG,
                         "net_sync stack free: %u B | active=%d hand=%d cur=%d seat=%d wait=%d demo=%d",
                         (unsigned)uxTaskGetStackHighWaterMark(nullptr), v.active ? 1 : 0,
                         static_cast<int>(v.players[v.my_seat].hand.size()),
                         v.current_player, v.my_seat, v.awaiting_discard ? 1 : 0,
                         v.demo ? 1 : 0);
            }
            const bool in_game = auto_sync_ && LocalGame::Instance().active() &&
                                 LocalGame::Instance().type() == GameType::kMahjong &&
                                 !LocalGame::Instance().demo();
            if (in_game) {
                const uint32_t now = lv_tick_get();
                if (!sync_prompt_open_ && (now - last_auto_read_ms_) >= kAutoSyncIntervalMs) {
                    last_auto_read_ms_ = now;
                    AutoSyncOnce();
                }
            } else {
                last_auto_read_ms_ = lv_tick_get();   // 不在牌局时重置计时
                sync_bad_streak_ = 0;
                sync_short_streak_ = 0;
                bad_set_.clear();
            }
            vTaskDelay(pdMS_TO_TICKS(500));
        }
    }

    void AutoSyncOnce() {
        GameView view = LocalGame::Instance().View();
        if (view.awaiting_claim || view.finished) return;
        std::vector<std::string> cur = view.players[view.my_seat].hand;
        const bool empty_hand = cur.empty();   // 真实牌桌开局不随机发，先读一次当起始手牌

        // 上限 = 14-3k（手牌的最大合法张数）。
        // 之前用 cur+1，吃/碰后副露被扫进手牌区会被当成“多摸了一张”误入库；
        // 现在截到合法张数，最坏也只是“一张对不上”去问人。
        int expect = 14 - 3 * view.players[view.my_seat].meld_count;
        if (expect < 1) expect = 1;
        std::vector<std::string> cards;
        std::string error;
        if (!CameraCards::Instance().LoadHandRegion(&cards, &error, expect)) {
            if (++sync_fail_count_ % 15 == 0) {
                ESP_LOGW(TAG, "sync read failed x%d: %s", sync_fail_count_, error.c_str());
            }
            return;   // 读不到就等下一轮，不打扰
        }
        sync_fail_count_ = 0;

        // 读牌要几百毫秒到几秒，期间语音可能已经改过手牌：重新取一次再比，
        // 否则会拿旧手牌做差集，得出一张不存在的“摸牌/打牌”。
        view = LocalGame::Instance().View();
        if (view.awaiting_claim || view.finished) return;
        cur = view.players[view.my_seat].hand;

        if (empty_hand) {
            // 尚未读入手牌：这一帧直接当成起始手牌（13 或 14 张）
            if (cards.size() == 13 || cards.size() == 14) {
                std::string raw;
                for (size_t i = 0; i < cards.size(); ++i) {
                    if (i != 0) raw += ",";
                    raw += cards[i];
                }
                std::string err;
                if (LocalGame::Instance().SyncMyHand(raw, &err)) {
                    ESP_LOGI(TAG, "adopt initial hand: %d", static_cast<int>(cards.size()));
                    DisplayLockGuard lock(display_);
                    sync_note_ = "已读入手牌 " + std::to_string(cards.size()) + " 张";
                    sync_note_until_ = lv_tick_get() + 8000;
                    UpdateGameLocked();
                } else {
                    ESP_LOGW(TAG, "adopt hand failed: %s", err.c_str());
                }
            }
            return;
        }
        if (cur.empty()) return;

        std::vector<std::string> gone;
        std::vector<std::string> added;
        TileSetDelta(cur, cards, &gone, &added);
        if (gone.empty() && added.empty()) {
            if (++sync_same_count_ % 15 == 0) {
                ESP_LOGI(TAG, "sync probe: no change, cur=%d cam=%d",
                         static_cast<int>(cur.size()), static_cast<int>(cards.size()));
            }
            sync_bad_streak_ = 0;
            bad_set_.clear();
            return;
        }
        sync_same_count_ = 0;

        const bool my_turn = (view.current_player == view.my_seat) && !view.awaiting_claim;
        const bool is_draw = gone.empty() && added.size() == 1 &&
                             cards.size() == cur.size() + 1;
        const bool is_discard = added.empty() && gone.size() == 1 &&
                                cards.size() + 1 == cur.size();

        if (is_draw) {
            // 手牌多了一张（且原来的牌都还在）→ 只可能是“我摸牌了”。
            // 不能再看引擎的轮转指针：语音漏报别家出牌时，引擎会停在其他座位上，
            // 但真实牌桌上我摸牌了就是我该打牌了，以摄像头为准。
            ESP_LOGI(TAG, "auto sync(draw): %s myturn=%d cur_seat=%d",
                     added[0].c_str(), my_turn ? 1 : 0, view.current_player);
            std::string raw;
            for (size_t i = 0; i < cards.size(); ++i) {
                if (i != 0) raw += ",";
                raw += cards[i];
            }
            std::string apply_err;
            if (LocalGame::Instance().SyncMyHand(raw, &apply_err)) {
                ESP_LOGI(TAG, "auto sync(draw): %s", added[0].c_str());
                sync_bad_streak_ = 0;
                sync_short_streak_ = 0;
                bad_set_.clear();
                DisplayLockGuard lock(display_);
                source_ = "网关";
                sync_note_ = "已自动记牌：摸到 " + added[0] + "，现在 " +
                             std::to_string(cards.size()) + " 张";
                sync_note_until_ = lv_tick_get() + 8000;
                UpdateGameLocked();
                return;
            }
            // 记牌器拒收（同一种牌超过 4 张）→ 本次识别作废，把原因写在状态行
            ESP_LOGW(TAG, "auto sync rejected: %s", apply_err.c_str());
            {
                DisplayLockGuard lock(display_);
                sync_note_ = apply_err;
                sync_note_until_ = lv_tick_get() + 10000;
                UpdateGameLocked();
            }
            return;
        } else if (is_discard) {
            // 手牌少一张：玩家已经打出去了，但这一手没报。
            // 出牌要触发吃碰杠胡检测，不能只改手牌，所以这里不自动改，
            // 连续 3 帧（约 6 秒）确认后提醒一句，让他补报。
            if (sync_short_streak_ < 99) sync_short_streak_++;
            if (sync_short_streak_ >= 3 && sync_hints_shown_ < 2) {
                sync_hints_shown_++;
                sync_short_streak_ = 0;
                DisplayLockGuard lock(display_);
                sync_note_ = "手牌少了一张：你是不是已经打出去了？说一句“我打 X”就行。";
                sync_note_until_ = lv_tick_get() + 10000;
                UpdateGameLocked();
            }
            return;
        }

        // 既不是摸牌也不是干净的出牌：连续 3 次和记录对不上就语音追问。
        // （不要求三帧结果彼此一致 —— 用户要的是“三帧都对不上”就问）
        ESP_LOGW(TAG, "sync mismatch: gone=%d added=%d cur=%d cam=%d",
                 static_cast<int>(gone.size()), static_cast<int>(added.size()),
                 static_cast<int>(cur.size()), static_cast<int>(cards.size()));
        if (++sync_mismatch_log_ % 5 == 1) {
            std::string a;
            std::string b;
            for (const auto& t : cur) { a += t; a += ' '; }
            for (const auto& t : cards) { b += t; b += ' '; }
            ESP_LOGW(TAG, "  hand=[%s]", a.c_str());
            ESP_LOGW(TAG, "  cam =[%s]", b.c_str());
        }
        if (sync_bad_streak_ < 99) sync_bad_streak_++;
        if (sync_bad_streak_ < 3) return;
        sync_bad_streak_ = 0;

        // 只差一张（记录有 X、摄像头说 Y）才是最典型的误读，直接问用户。
        const bool is_swap = gone.size() == 1 && added.size() == 1 &&
                             cards.size() == cur.size();
        if (!my_turn) return;   // 不是我的回合又对不上，先不管，不打扰
        if (!is_swap) {
            // 差异太大：一局最多弹两次确认条
            if (sync_hints_shown_ < 2) {
                sync_hints_shown_++;
                ShowSyncPrompt(cards);
            }
            return;
        }
        const uint32_t ask_now = lv_tick_get();
        const std::string ask_key = gone[0] + "|" + added[0];
        if (ask_key == last_ask_key_) return;   // 同一处已经问过，别再重复问
        if (ask_now - last_ask_ms_ < kAskCooldownMs) return;   // 别一直问
        last_ask_ms_ = ask_now;
        last_ask_key_ = ask_key;

        const std::vector<std::string> cands = {added[0], gone[0]};
        LocalGame::Instance().SetPendingTile(gone[0], cands);
        AskByVoice("手牌里这张没认准，是 " + added[0] + " 还是 " + gone[0] + "？");
    }

    // 三帧都没认准时：提示音 + 屏幕问题 + 自动开麦。
    // 固件没有“念任意一句话”的输出接口，所以是提示音+文字问题；
    // 用户回答后小智会用语音确认，并调用 self.mahjong.confirm_tile 落地。
    void AskByVoice(const std::string& question) {
        {
            DisplayLockGuard lock(display_);
            sync_note_ = question + "（直接说一句就行）";
            sync_note_until_ = lv_tick_get() + 20000;
            UpdateGameLocked();
        }
        Application::GetInstance().Schedule([]() {
            auto& app = Application::GetInstance();
            app.PlaySound(Lang::Sounds::OGG_POPUP);
            app.ToggleChatState();   // 打开麦克风，开始听用户回答
        });
        mic_hold_until_ = lv_tick_get() + 6000;   // 这 6 秒内不要再自动开麦
        ESP_LOGI(TAG, "ask by voice: %s", question.c_str());
    }

public:
    // 从一句口语里认出扑克牌名（“是梅花3”“红桃十”“黑桃A”都认）。
    // 只认“点数+花色”紧挨着的写法，避免把普通说话误当成牌。
    static int FindCardInText(const std::string& raw) {
        static const char* kSuits[4][4] = {
            {"黑桃", "黑", "♠", nullptr},
            {"红心", "红桃", "红", "♥"},
            {"梅花", "草花", "梅", "♣"},
            {"方片", "方块", "方", "♦"},
        };
        static const char* kRanks[13][3] = {
            {"2", "二", nullptr}, {"3", "三", nullptr}, {"4", "四", nullptr},
            {"5", "五", nullptr}, {"6", "六", nullptr}, {"7", "七", nullptr},
            {"8", "八", nullptr}, {"9", "九", nullptr}, {"10", "十", nullptr},
            {"J", "杰克", nullptr}, {"Q", "皮蛋", nullptr}, {"K", "老K", nullptr},
            {"A", "尖", nullptr},
        };
        int best = -1;
        size_t best_pos = std::string::npos;
        for (int s = 0; s < 4; ++s) {
            for (const char* suit : kSuits[s]) {
                if (suit == nullptr) break;
                for (int r = 0; r < 13; ++r) {
                    for (const char* rank : kRanks[r]) {
                        if (rank == nullptr) break;
                        const std::string a = std::string(rank) + suit;
                        const std::string b = std::string(suit) + rank;
                        size_t p = raw.find(a);
                        if (p == std::string::npos) p = raw.find(b);
                        if (p != std::string::npos && p < best_pos) {
                            best_pos = p;
                            best = s * 13 + r;
                        }
                    }
                }
            }
        }
        return best;
    }

    // STT 文本到了：有两种情况要处理
    //   1) 刚弹过“画面里最大的是 X，你摸到的是哪张”——用户回答里带牌名，直接落库；
    //   2) 没有待确认，什么都不做（走大模型的工具调用）。
    void AcceptUserText(const std::string& text) {
        if (LocalGame::Instance().PendingDrawCard().empty()) return;
        const int card = FindCardInText(text);
        if (card < 0) return;   // 像“是”“对”“不是”这种没有牌名的回答，交给大模型
        const std::string name = LocalGame::CardName(card);
        std::string error;
        const auto r = LocalGame::Instance().PokerDrawCardEx(name, &error);
        if (r == LocalGame::PokerDrawResult::kOk) {
            DisplayLockGuard lock(display_);
            sync_note_ = "语音确认：摸到 " + name;
            sync_note_until_ = lv_tick_get() + 8000;
            UpdateGameLocked();
            ESP_LOGI(TAG, "pending draw resolved by voice: %s", name.c_str());
        } else if (r == LocalGame::PokerDrawResult::kDuplicate) {
            DisplayLockGuard lock(display_);
            sync_note_ = name + " 已经在手里了，是不是花色读错了？";
            sync_note_until_ = lv_tick_get() + 10000;
            UpdateGameLocked();
        }
    }

private:

    // 牌桌上的即时提示：写到状态行 + 叮一声（调用方需已持锁）
    void PostPromptLocked(const std::string& text) {
        sync_note_ = text;
        sync_note_until_ = lv_tick_get() + 8000;
        Application::GetInstance().Schedule([]() {
            Application::GetInstance().PlaySound(Lang::Sounds::OGG_POPUP);
        });
        ESP_LOGI(TAG, "prompt: %s", text.c_str());
    }

    // 真实牌桌的两种关键提示：能吃/碰/杠/胡，和轮到我打牌（调用方需已持锁）
    void MaybePromptLocked(const GameView& view) {
        if (view.poker || !view.active) return;
        if (view.finished) {
            claim_wait_ms_ = 0;
            return;
        }
        // 真实牌桌：吃碰胡窗口没人应就自动过，否则整个牌局会被卡死。
        // 语音链路（听 + ASR + LLM + 工具）动辄十几秒，所以给 30 秒；
        // 而且正在听/正在说话时倒计时往后推，不拿设备说话的时间去扣。
        if (view.awaiting_claim) {
            const uint32_t now = lv_tick_get();
            auto& app = Application::GetInstance();
            const DeviceState ds = app.GetDeviceState();
            const bool talking = app.IsVoiceDetected() || ds == kDeviceStateListening ||
                                 ds == kDeviceStateSpeaking;
            if (claim_wait_ms_ == 0) {
                claim_wait_ms_ = now;
            } else if (talking) {
                claim_wait_ms_ = now;
            } else if (now - claim_wait_ms_ > 30000) {
                claim_wait_ms_ = 0;
                std::string error;
                LocalGame::Instance().PassClaim(&error);
                ESP_LOGI(TAG, "claim window timeout -> auto pass");
                return;
            }
        } else {
            claim_wait_ms_ = 0;
        }
        const auto& my_hand = view.players[view.my_seat].hand;

        if (view.awaiting_claim) {
            const std::string key = "claim|" + view.claim_tile + "|" +
                                    std::to_string(view.turn);
            if (key == last_prompt_key_) return;
            last_prompt_key_ = key;
            std::string text = "可以";
            if (view.claim_can_hu) {
                text += "胡";
            } else if (view.claim_can_gang && view.can_peng) {
                text += "杠或碰";
            } else if (view.claim_can_gang) {
                text += "杠";
            } else if (view.can_peng) {
                text += "碰";
            } else if (view.can_chi) {
                text += "吃";
            }
            text += " " + view.claim_tile;
            PostPromptLocked(text);
            return;
        }

        if (view.can_discard) {
            // 张数也放进 key：碰/吃之后还是同一巡，但手牌变了，应该重新提示
            const std::string key = "discard|" + std::to_string(view.turn) + "|" +
                                    std::to_string(my_hand.size());
            if (key == last_prompt_key_) return;
            last_prompt_key_ = key;
            AdviceView adv = LocalGame::Instance().Advice();
            std::string text = "轮到你打牌";
            if (!adv.action.empty() && adv.action != "暂无建议") {
                text += "，" + adv.action;
            }
            for (const auto& name : my_hand) {
                if (CountTileName(my_hand, name) == 4) {
                    text += "；" + name + " 有四张，可以暗杠";
                    break;
                }
            }
            PostPromptLocked(text);
        }
    }

    // 真实牌桌一直听：空闲 1.5 s 就重新开麦，保证别家报牌能被听到
    void MaybeRelisten() {
        if (!table_listen_) return;   // 按键说话模式：不自开麦
        if (!LocalGame::Instance().active() || LocalGame::Instance().demo()) return;
        if (LocalGame::Instance().type() != GameType::kMahjong) return;
        if (!WifiStation::GetInstance().IsConnected()) return;
        if (lv_tick_get() < mic_hold_until_) return;   // 刚问过话，别抢着开关麦
        auto& app = Application::GetInstance();
        if (app.GetDeviceState() != kDeviceStateIdle) {
            last_idle_ms_ = lv_tick_get();
            return;
        }
        if (lv_tick_get() - last_idle_ms_ < 2500) return;
        last_idle_ms_ = lv_tick_get();
        app.ToggleChatState();
        ESP_LOGI(TAG, "table listen: reopen mic");
    }

    // 牌局界面的“是否更新手牌”提示条
    void ShowSyncPrompt(const std::vector<std::string>& cards) {
        std::string raw, list;
        for (size_t i = 0; i < cards.size(); ++i) {
            if (i != 0) {
                raw += ",";
                list += " ";
            }
            raw += cards[i];
            list += cards[i];
        }
        pending_raw_ = raw;
        DisplayLockGuard lock(display_);
        if (sync_bar_ == nullptr) {
            sync_bar_ = lv_obj_create(game_screen_);
            lv_obj_set_pos(sync_bar_, 70, 366);
            lv_obj_set_size(sync_bar_, 660, 104);
            lv_obj_set_style_bg_color(sync_bar_, lv_color_hex(COLOR_PANEL), 0);
            lv_obj_set_style_bg_opa(sync_bar_, LV_OPA_COVER, 0);
            lv_obj_set_style_radius(sync_bar_, 10, 0);
            lv_obj_set_style_border_width(sync_bar_, 2, 0);
            lv_obj_set_style_border_color(sync_bar_, lv_color_hex(COLOR_GOLD), 0);
            lv_obj_remove_flag(sync_bar_, LV_OBJ_FLAG_SCROLLABLE);
            sync_text_ = MakeLabel(sync_bar_, "", &font_bga_16_4, COLOR_INK, 10, 4, 640);
            MakeButton(sync_bar_, "更新", 466, 58, 84, 36, OnSyncAccept, this);
            MakeButton(sync_bar_, "忽略", 560, 58, 84, 36, OnSyncIgnore, this);
        }
        lv_label_set_text_fmt(sync_text_, "识别到手牌（%d 张），与当前记录不一致\n%s\n请确认是否采用（一局最多提示两次）",
                             static_cast<int>(cards.size()), list.c_str());
        lv_obj_clear_flag(sync_bar_, LV_OBJ_FLAG_HIDDEN);
        lv_obj_move_foreground(sync_bar_);
        sync_prompt_open_ = true;
    }

    static void OnSyncAccept(lv_event_t* e) {
        auto* self = static_cast<MahjongUiImpl*>(lv_event_get_user_data(e));
        std::string error;
        const bool ok = LocalGame::Instance().SyncMyHand(self->pending_raw_, &error);
        DisplayLockGuard lock(self->display_);
        self->sync_prompt_open_ = false;
        if (self->sync_bar_ != nullptr) lv_obj_add_flag(self->sync_bar_, LV_OBJ_FLAG_HIDDEN);
        if (ok) {
            self->source_ = "网关";
            self->UpdateGameLocked();
        } else if (self->hint_label_ != nullptr) {
            lv_label_set_text(self->hint_label_, error.c_str());
        }
    }

    static void OnSyncIgnore(lv_event_t* e) {
        auto* self = static_cast<MahjongUiImpl*>(lv_event_get_user_data(e));
        DisplayLockGuard lock(self->display_);
        self->sync_prompt_open_ = false;
        if (self->sync_bar_ != nullptr) lv_obj_add_flag(self->sync_bar_, LV_OBJ_FLAG_HIDDEN);
    }
    void TaskLoop() {
        while (true) {
            bool active = LocalGame::Instance().active();
            bool demo = LocalGame::Instance().demo();
            bool changed = false;
            if (active) {
                // Tick 推进 AI 三家。真实模式轮到自己时只停住，不替玩家摸牌：
                // 引擎手里如果没有那张虚拟牌，摄像头读到的真牌才能直接落库，
                // 也就不会每巡都因为“引擎有张假牌”而弹一次确认条。
                changed = LocalGame::Instance().Tick();
            }
            // 演示模式自动摸打；正式模式等待摄像头/语音通过 MCP 更新，
            // 这里定时刷新，保证语音录入的牌能马上显示出来。
            if (active && (!demo || changed)) {
                DisplayLockGuard lock(display_);
                if (lv_screen_active() == ready_screen_) {
                    // 语音/摄像头已经通过 MCP 录入 13 张手牌，自动进牌局。
                    LoadScreen(game_screen_);
                    UpdateGameLocked();
                } else if (lv_screen_active() == game_screen_) {
                    UpdateGameLocked();
                }
                // 牌桌提示 + 超时自动过：不管当前在哪个界面都要跑，
                // 否则去了聊天页就会把吃碰窗口挂死。
                MaybePromptLocked(LocalGame::Instance().View());
            } else if (!active) {
                last_prompt_key_.clear();
                claim_wait_ms_ = 0;
            }
            MaybeRelisten();
            {
                DisplayLockGuard lock(display_);
                if (lv_screen_active() == menu_screen_) {
                    UpdateNetLabelLocked();
                }
            }
            vTaskDelay(pdMS_TO_TICKS(1200));
        }
    }

    static void OnOpenSetup(lv_event_t* e) {
        auto* self = static_cast<MahjongUiImpl*>(lv_event_get_user_data(e));
        DisplayLockGuard lock(self->display_);
        self->pending_demo_ = false;
        self->UpdateSetupLocked();
        self->LoadScreen(self->setup_screen_);
    }
    static void OnDemo(lv_event_t* e) {
        auto* self = static_cast<MahjongUiImpl*>(lv_event_get_user_data(e));
        DisplayLockGuard lock(self->display_);
        self->pending_demo_ = true;
        self->UpdateSetupLocked();
        self->LoadScreen(self->setup_screen_);
    }
    static void OnTypeMahjong(lv_event_t* e) {
        auto* self = static_cast<MahjongUiImpl*>(lv_event_get_user_data(e));
        self->selected_type_ = GameType::kMahjong;
        DisplayLockGuard lock(self->display_);
        self->UpdateSetupLocked();
    }
    static void OnTypePoker(lv_event_t* e) {
        auto* self = static_cast<MahjongUiImpl*>(lv_event_get_user_data(e));
        self->selected_type_ = GameType::kPoker;
        DisplayLockGuard lock(self->display_);
        self->UpdateSetupLocked();
    }
    static void OnSeatEast(lv_event_t* e) {
        auto* self = static_cast<MahjongUiImpl*>(lv_event_get_user_data(e));
        self->selected_seat_ = 0;
        DisplayLockGuard lock(self->display_);
        self->UpdateSetupLocked();
    }
    static void OnSeatSouth(lv_event_t* e) {
        auto* self = static_cast<MahjongUiImpl*>(lv_event_get_user_data(e));
        self->selected_seat_ = 1;
        DisplayLockGuard lock(self->display_);
        self->UpdateSetupLocked();
    }
    static void OnSeatWest(lv_event_t* e) {
        auto* self = static_cast<MahjongUiImpl*>(lv_event_get_user_data(e));
        self->selected_seat_ = 2;
        DisplayLockGuard lock(self->display_);
        self->UpdateSetupLocked();
    }
    static void OnSeatNorth(lv_event_t* e) {
        auto* self = static_cast<MahjongUiImpl*>(lv_event_get_user_data(e));
        self->selected_seat_ = 3;
        DisplayLockGuard lock(self->display_);
        self->UpdateSetupLocked();
    }
    static void OnSetupNext(lv_event_t* e) {
        auto* self = static_cast<MahjongUiImpl*>(lv_event_get_user_data(e));
        bool demo = self->pending_demo_;
        self->pending_demo_ = false;
        ESP_LOGI(TAG, "setup next: type=%d seat=%d demo=%d",
                 static_cast<int>(self->selected_type_), self->selected_seat_, demo);
        if (demo) {
            self->StartSelected(true, true);      // AI 陪玩：AI 自动打
            return;
        }
        /* 手动模式（麻将/扑克都一样）：先进读牌页，
         * 用“网关读牌”读真实手牌，或点“读入完成”直接开局。*/
        {
            DisplayLockGuard lock(self->display_);
            self->ShowReadyHintLocked();
            self->LoadScreen(self->ready_screen_);
        }
    }
    static void OnSdRead(lv_event_t* e) {
        auto* self = static_cast<MahjongUiImpl*>(lv_event_get_user_data(e));
        std::vector<std::string> tiles;
        std::string error;
        if (!CameraCards::Instance().LoadMahjongHand(&tiles, &error)) {
            DisplayLockGuard lock(self->display_);
            if (self->ready_hint_ != nullptr) lv_label_set_text(self->ready_hint_, error.c_str());
            return;
        }
        std::string raw;
        for (size_t i = 0; i < tiles.size(); ++i) {
            if (i != 0) raw += ",";
            raw += tiles[i];
        }
        if (!LocalGame::Instance().SetHand(LocalGame::Instance().my_seat(), raw, &error)) {
            DisplayLockGuard lock(self->display_);
            if (self->ready_hint_ != nullptr) {
                lv_label_set_text(self->ready_hint_, ("读牌失败：" + error).c_str());
            }
            return;
        }
        self->ShowGame();
    }

    // 从电脑网关读牌：强制取最新帧；麻将中局走 SyncMyHand，开局走 SetHand
    static void OnNetRead(lv_event_t* e) {
        auto* self = static_cast<MahjongUiImpl*>(lv_event_get_user_data(e));
        const bool poker = (self->selected_type_ == GameType::kPoker);

        {
            DisplayLockGuard lock(self->display_);
            if (self->ready_hint_ != nullptr) {
                lv_label_set_text(self->ready_hint_,
                                  poker ? "正在读取 5 张扑克…" : "正在读取手牌…");
                lv_refr_now(lv_display_get_default());
            }
        }

        std::string error;
        for (int attempt = 0; attempt < 2; ++attempt) {   // 不在合法张数就重读一次
            std::vector<std::string> cards;
            const bool ok = poker ? CameraCards::Instance().LoadPokerHand(&cards, &error)
                                  : CameraCards::Instance().LoadHandRegion(&cards, &error, 14);
            if (!ok) {
                DisplayLockGuard lock(self->display_);
                if (self->ready_hint_ != nullptr) lv_label_set_text(self->ready_hint_, error.c_str());
                return;
            }
            std::string raw;
            for (size_t i = 0; i < cards.size(); ++i) {
                if (i != 0) raw += ",";
                raw += cards[i];
            }

            bool applied = false;
            if (poker) {
                /* 先校验再开局：牌名不认识或张数不对，就停在读牌页报错，
                 * 不能再像以前那样直接开局发随机牌。*/
                std::string check_err;
                if (!LocalGame::Instance().CheckPokerHand(raw, &check_err)) {
                    DisplayLockGuard lock(self->display_);
                    if (self->ready_hint_ != nullptr) {
                        lv_label_set_text(self->ready_hint_, check_err.c_str());
                    }
                    return;
                }
                LocalGame::Instance().Start(GameType::kPoker, self->selected_seat_, false);
                applied = LocalGame::Instance().SetPokerHand(self->selected_seat_, raw, &error);
            } else if (LocalGame::Instance().active()) {
                applied = LocalGame::Instance().SyncMyHand(raw, &error);   // 中局只换暗手
            } else {
                applied = LocalGame::Instance().SetHand(self->selected_seat_, raw, &error);
            }
            if (applied) {
                self->source_ = "网关";
                self->ShowGame();
                return;
            }
            if (attempt == 0) vTaskDelay(pdMS_TO_TICKS(300));   // 重读一次
        }

        {
            DisplayLockGuard lock(self->display_);
            if (self->ready_hint_ != nullptr) lv_label_set_text(self->ready_hint_, error.c_str());
            if (self->hint_label_ != nullptr) lv_label_set_text(self->hint_label_, error.c_str());
        }
    }
    static void OnHandReady(lv_event_t* e) {
        auto* self = static_cast<MahjongUiImpl*>(lv_event_get_user_data(e));
        // 扑克：不读牌也能开局（直接发牌）
        if (self->selected_type_ == GameType::kPoker &&
            !LocalGame::Instance().active()) {
            self->StartSelected(false, true);
            return;
        }
        if (LocalGame::Instance().active() &&
            LocalGame::Instance().type() == GameType::kMahjong) {
            self->ShowGame();
            return;
        }
        DisplayLockGuard lock(self->display_);
        if (self->ready_hint_ != nullptr) {
            lv_label_set_text(self->ready_hint_,
                              "还没有读到你的手牌。\n\n"
                              "请通过摄像头读入，或者点右上角“语音”\n"
                              "对小智报牌，例如：\n"
                              "“我手里有一万、二万、三条……”\n"
                              "读完后小智会直接进入牌局。");
        }
    }
    static void OnBackSetup(lv_event_t* e) {
        auto* self = static_cast<MahjongUiImpl*>(lv_event_get_user_data(e));
        DisplayLockGuard lock(self->display_);
        self->LoadScreen(self->setup_screen_);
    }
    static void OnMenu(lv_event_t* e) {
        auto* self = static_cast<MahjongUiImpl*>(lv_event_get_user_data(e));
        LocalGame::Instance().Stop();
        DisplayLockGuard lock(self->display_);
        self->LoadScreen(self->menu_screen_);
        self->UpdateNetLabelLocked();
    }
    static void OnAdvice(lv_event_t* e) {
        auto* self = static_cast<MahjongUiImpl*>(lv_event_get_user_data(e));
        {
            DisplayLockGuard lock(self->display_);
            self->ai_advice_text_.clear();
            self->ai_advice_pending_.store(true);
            self->ai_advice_deadline_ = xTaskGetTickCount() + pdMS_TO_TICKS(20000);
            lv_obj_clear_flag(self->advice_reason_, LV_OBJ_FLAG_HIDDEN);
            lv_label_set_text(self->advice_action_, "正在准备 AI 分析");
            lv_label_set_text(self->advice_reason_,
                              "请对小智说：给我建议。小智会结合牌墙、弃牌和危险度回答。");
            lv_label_set_text(self->advice_meta_, "本地规则引擎已算好事实，等待小智组织语言");
            lv_label_set_text(self->hint_label_, "请说：给我建议");
        }
        Application::GetInstance().StartListening();
    }
    static void OnChat(lv_event_t* e) {
        auto* self = static_cast<MahjongUiImpl*>(lv_event_get_user_data(e));
        if (!self->table_listen_) {
            // 按键说话模式：点“语音”就直接开麦，不用再找按钮
            Application::GetInstance().ToggleChatState();
        }
        DisplayLockGuard lock(self->display_);
        self->LoadScreen(self->chat_screen_);
    }

    static void OnToggleListen(lv_event_t* e) {
        auto* self = static_cast<MahjongUiImpl*>(lv_event_get_user_data(e));
        self->table_listen_ = !self->table_listen_;
        Settings settings("bga4e", true);
        settings.SetBool("table_listen", self->table_listen_);
        DisplayLockGuard lock(self->display_);
        self->UpdateListenButtonLocked();
    }

    void UpdateListenButtonLocked() {
        if (listen_btn_ != nullptr) {
            lv_obj_t* label = lv_obj_get_child(listen_btn_, 0);
            if (label != nullptr) {
                lv_label_set_text(label, table_listen_ ? "一直听" : "按键说");
            }
        }
        if (menu_status_ != nullptr) {
            lv_label_set_text(menu_status_, table_listen_
                ? "牌桌监听：一直听。\n别人报牌自动记，你能吃碰杠胡时会提示。"
                : "牌桌监听：按键说。\n点“语音”开麦，说完点“牌局”回来。");
        }
        ESP_LOGI(TAG, "table listen -> %d", table_listen_ ? 1 : 0);
    }
    static void OnShowGame(lv_event_t* e) {
        auto* self = static_cast<MahjongUiImpl*>(lv_event_get_user_data(e));
        DisplayLockGuard lock(self->display_);
        if (LocalGame::Instance().active()) {
            self->LoadScreen(self->game_screen_);
            self->UpdateGameLocked();
        } else {
            self->LoadScreen(self->menu_screen_);
        }
    }

    std::string source_ = "离线";   // 离线/AI陪玩/网关/SD卡
    bool auto_sync_ = true;          // 自动同步开关（默认开）
    int last_net_count_ = -1;

    std::string pending_raw_;            // 待确认的识别结果
    lv_obj_t* sync_bar_ = nullptr;       // 牌局界面的确认提示条
    lv_obj_t* sync_text_ = nullptr;
    bool sync_prompt_open_ = false;
    uint32_t last_auto_read_ms_ = 0;     // 上次定时读牌时刻
    int sync_bad_streak_ = 0;            // 连续几次和记录对不上
    int sync_fail_count_ = 0;            // 连续读失败次数（日志用）
    int sync_same_count_ = 0;            // 连续无变化次数（日志用）
    int sync_mismatch_log_ = 0;          // 差异日志节流
    int sync_short_streak_ = 0;          // 连续几次读到“手牌少一张”
    int sync_hints_shown_ = 0;           // 本局已弹过几次提醒（上限 2）
    uint32_t last_idle_ms_ = 0;          // 上次设备空闲的时刻（用来重新开麦）
    uint32_t claim_wait_ms_ = 0;         // 吃碰胡窗口开始等待的时刻（10 s 自动过）
    uint32_t mic_hold_until_ = 0;        // 语音追问期间不要自动开关麦
    std::string last_prompt_key_;        // 已经提示过的事件，避免重复播报
    uint32_t last_ask_ms_ = 0;           // 上次语音追问时刻（冷却 60 s）
    std::string last_ask_key_;           // 上次问的是哪一对，避免重复追问
    std::string sync_note_;              // 状态行：自动记牌/记牌器拒收的原因
    uint32_t sync_note_until_ = 0;       // 上面这行显示到什么时候
    std::vector<std::string> bad_set_;   // 上一次的非法结果（排序后）
    Display* display_;
    lv_obj_t* chat_screen_ = nullptr;
    lv_obj_t* menu_screen_ = nullptr;
    lv_obj_t* setup_screen_ = nullptr;
    lv_obj_t* ready_screen_ = nullptr;
    lv_obj_t* game_screen_ = nullptr;
    lv_obj_t* return_btn_ = nullptr;
    lv_obj_t* menu_status_ = nullptr;
    lv_obj_t* setup_hint_ = nullptr;
    lv_obj_t* ready_title_ = nullptr;
    lv_obj_t* sd_btn_ = nullptr;
    lv_obj_t* ready_hint_ = nullptr;
    lv_obj_t* net_label_ = nullptr;      // 首页副标题：离线版 / 已联网
    bool net_online_ = false;
    bool table_listen_ = true;           // true=一直听 false=按键说话
    lv_obj_t* listen_btn_ = nullptr;
    lv_obj_t* game_title_ = nullptr;
    lv_obj_t* game_status_ = nullptr;
    lv_obj_t* turn_label_ = nullptr;
    lv_obj_t* hint_label_ = nullptr;
    lv_obj_t* last_label_ = nullptr;
    lv_obj_t* advice_action_ = nullptr;
    lv_obj_t* advice_reason_ = nullptr;
    lv_obj_t* advice_meta_ = nullptr;
    lv_obj_t* chi_btn_ = nullptr;
    lv_obj_t* peng_btn_ = nullptr;
    lv_obj_t* gang_btn_ = nullptr;
    lv_obj_t* hu_btn_ = nullptr;
    lv_obj_t* pass_btn_ = nullptr;
    lv_obj_t* poker_draw_btn_ = nullptr;
    lv_obj_t* poker_take_btn_ = nullptr;
    lv_obj_t* poker_cabo_btn_ = nullptr;
    lv_obj_t* poker_next_btn_ = nullptr;
    ZoneUi zones_[4] = {};
    lv_obj_t* type_buttons_[2] = {};
    lv_obj_t* seat_buttons_[4] = {};
    GameType selected_type_ = GameType::kMahjong;
    int selected_seat_ = 0;
    bool pending_demo_ = false;
    std::atomic<bool> ai_advice_pending_{false};
    // 扑克“读牌”后台任务是否在跑（防止连点 / 并发写手牌）
    std::atomic<bool> poker_reading_{false};
    TickType_t ai_advice_deadline_ = 0;
    std::string ai_advice_text_;
    int advice_stamp_ = -1;
    TaskHandle_t task_ = nullptr;
};

static MahjongUiImpl* g_mahjong_ui = nullptr;

void MahjongUi::Init(Display* display) {
    if (g_mahjong_ui != nullptr) {
        return;
    }
    g_mahjong_ui = new MahjongUiImpl(display);
    g_mahjong_ui->Init();
    g_mahjong_ui->StartTask();
    ESP_LOGI(TAG, "offline Mahjong UI started");
}

void MahjongUi::Toggle() {
    if (g_mahjong_ui != nullptr) {
        g_mahjong_ui->Toggle();
    }
}

void MahjongUi::OnAssistantText(const std::string& text) {
    if (g_mahjong_ui != nullptr) {
        g_mahjong_ui->AcceptAssistantText(text);
    }
}

void MahjongUi::OnUserText(const std::string& text) {
    if (g_mahjong_ui != nullptr) {
        g_mahjong_ui->AcceptUserText(text);
    }
}
