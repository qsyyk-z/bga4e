#pragma once

#include <string>

class Display;

// 800x480 麻将牌局助手界面（LVGL）。
// 由 4.3C 板在显示初始化完成后调用。
class MahjongUi {
public:
    static void Init(Display* display);
    static void Toggle();

    // 小智 TTS 文本到达时调用；只有用户刚点过“建议”时才会接管到建议面板。
    static void OnAssistantText(const std::string& text);

    // 用户语音识别（STT）文本到达时调用。
    // 目前用于“读牌撞车”的语音确认：有待确认的摸牌时，从原话里认出牌名直接落库，
    // 不依赖大模型是否调用工具。
    static void OnUserText(const std::string& text);
};
