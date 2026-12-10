#pragma once

#include <string>
#include <vector>

// Reads cards into the 4.3C display board, two ways:
//  1. TF card: copy cards.json to /sdcard/bga4e/cards.json, tap "SD读牌".
//  2. Gateway: the PC gateway (:8010) publishes the latest camera result,
//     the board polls /api/v1/display/latest?since=<ms-seq>.
class CameraCards {
public:
    static CameraCards& Instance();

    // Mounts the TF card on first use. Safe to call repeatedly.
    bool Mount();
    bool mounted() const { return mounted_; }

    // Accepts either a JSON array of card objects, {"hand":[...]}, or a
    // single {"name":"5万",...}. Returns Chinese mahjong tile names.
    bool LoadMahjongHand(std::vector<std::string>* tiles, std::string* error);

    // 网关读牌（手动按钮）：麻将接受 1~20 张（20 张用于整排识别核对），
    // 是否进牌局由 UI 决定（牌局手牌必须是 13/14 张）。
    // force_latest=true 时强制 since=0 取最新一帧（手动/定时读牌用，
    // 避免自动同步把 seq 消费掉后只能拿到缓存里的旧牌）。
    bool LoadFromGateway(std::vector<std::string>* tiles, std::string* error,
                         bool force_latest = false);

    // 网关读牌（扑克）：Cabo 手牌默认 5 张；中局摸完、还没打牌时是 6 张。
    // allow_six=true 时接受 5~6 张。
    // force_latest=true 时强制 since=0 取最新一帧（语音“更新一下手牌”用）。
    bool LoadPokerHand(std::vector<std::string>* cards, std::string* error,
                       bool allow_six = false, bool force_latest = false,
                       int timeout_ms = 0);

    // 纠错/读单张：只读当前画面，返回“画面里最大”的那张牌名。
    // 网关按检测框面积排序（pick=largest），取第一个。
    // exclude：逗号分隔的牌名（通常是当前手牌）。网关按“点数+花色”归一化后排除，
    //          避免把手里已有的牌当成新摸的牌读出来（显示板用 "3黑"，网关用 "3黑桃"，
    //          字符串直接比永远对不上，所以由网关统一归一化）。
    // min_conf：低于该置信度的候选直接丢弃（0 = 不过滤）。
    // wait_fresh：先等一帧更新的画面再识别（用户刚把牌放到镜头前时用）。
    // seen：可选，回填网关实际检出的全部牌名（过滤前），用于向用户解释。
    bool LoadLargestTile(std::string* name, std::string* error,
                         const char* domain, int timeout_ms = 1500,
                         const std::string* exclude = nullptr,
                         float min_conf = 0.0f, bool wait_fresh = false,
                         std::vector<std::string>* seen = nullptr);

    // 读整幅画面里的麻将牌（不再限制手牌区；语音“更新手牌”/自动同步/按钮都走这里）。
    // 参数 expect 仅表示语义上的期望张数，识别端不再按区域或张数裁剪。
    bool LoadHandRegion(std::vector<std::string>* tiles, std::string* error, int expect = 0);
    bool LoadDiscardRegion(std::vector<std::string>* tiles, std::string* error);

    // 自动同步用：不强制 13/14，只要落在 [lo,hi] 就接受。
    bool LoadGatewayRange(std::vector<std::string>* cards, std::string* error, int lo, int hi);

private:
    CameraCards() = default;
    bool mounted_ = false;
    bool attempted_ = false;
};
