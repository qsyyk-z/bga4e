#include "mahjong_mcp.h"

#include <esp_log.h>

#include <map>
#include <string>
#include <vector>

#include "camera_cards.h"
#include "local_game.h"
#include "mcp_server.h"
#include "sdkconfig.h"

#define TAG "MahjongMcp"

#ifndef CONFIG_BGA4E_PLAYER
#define CONFIG_BGA4E_PLAYER 0
#endif

void AddMahjongMcpTools() {
    static bool added = false;
    if (added) {
        return;
    }
    added = true;

    auto& mcp_server = McpServer::GetInstance();

    mcp_server.AddTool(
        "self.mahjong.get_state",
        "获取当前离线牌局：我的手牌、各家弃牌、牌墙剩余、当前玩家、最近出牌。"
        "当用户问“现在牌局怎么样”“我有什么牌”“谁出过什么”“牌墙还剩多少”时调用。"
        "不需要网络，牌局完全在 4.3C 上运行。",
        PropertyList({
            Property("player", kPropertyTypeInteger, -1, -1, 3),
        }),
        [](const PropertyList& properties) -> ReturnValue {
            int player = properties["player"].value<int>();
            if (player < 0) player = LocalGame::Instance().my_seat();
            return LocalGame::Instance().StateTextFor(player);
        });

    mcp_server.AddTool(
        "self.mahjong.get_advice",
        "返回一份已经计算好的牌局分析材料：公开牌张统计、四家弃牌/副露、"
        "候选弃牌的向听/进张/危险度，以及吃碰胡/摸牌/Cabo 的规则引擎初判。"
        "当用户问“我该打什么”“给我点建议”“要不要碰”“要不要喊Cabo”时，必须优先调用此工具。"
        "拿到材料后，你要自己给出最终建议，不要把材料逐条念给用户；不要凭空猜牌。"
        "牌局不依赖后端。",
        PropertyList({
            Property("player", kPropertyTypeInteger, -1, -1, 3),
        }),
        [](const PropertyList& properties) -> ReturnValue {
            int player = properties["player"].value<int>();
            if (player < 0) player = LocalGame::Instance().my_seat();
            return LocalGame::Instance().AdvicePromptFor(player);
        });

    mcp_server.AddTool(
        "self.mahjong.set_hand",
        "录入用户自己的手牌（离线牌局）。当用户报出手牌，例如“我手里有一万、二万、三条”时调用。"
        "参数 tiles 是逗号或空格分隔的牌：一万到九万、一条到九条、一筒到九筒、东、南、西、北、中、发、白，"
        "也支持 1W-9W、1B-9B、1P-9P、EA/SO/WE/NO/CE/GR/WH。",
        PropertyList({
            Property("tiles", kPropertyTypeString),
            Property("player", kPropertyTypeInteger, -1, -1, 3),
        }),
        [](const PropertyList& properties) -> ReturnValue {
            int player = properties["player"].value<int>();
            if (player < 0) player = LocalGame::Instance().my_seat();
            std::string raw = properties["tiles"].value<std::string>();
            std::string error;
            if (!LocalGame::Instance().SetHand(player, raw, &error)) {
                return "手牌录入失败：" + error;
            }
            return std::string("手牌已录入。现在可以对小智说“给我建议”。");
        });

    mcp_server.AddTool(
        "self.mahjong.record_discard",
        "记录一张打出的牌。当用户明确说“我打三万/记一下这张牌”，"
        "而界面没有自动记录时调用。牌名规则同 set_hand。",
        PropertyList({
            Property("tile", kPropertyTypeString),
            Property("player", kPropertyTypeInteger, -1, -1, 3),
        }),
        [](const PropertyList& properties) -> ReturnValue {
            std::string tile = properties["tile"].value<std::string>();
            int player = properties["player"].value<int>();
            if (player < 0) player = LocalGame::Instance().my_seat();
            std::string error;
            if (!LocalGame::Instance().RecordDiscard(player, tile, &error)) {
                return "记录失败：" + error;
            }
            return "已记录打出 " + tile + "。";
        });

    mcp_server.AddTool(
        "self.mahjong.voice_discard",
        "真实牌桌模式：别人口头报出的一张牌，也就是“他打出了这张”（“一筒”“南风”“发财”“五万”）。"
        "注意：如果他说的是“吃/碰/杠了某张牌”，不要用这个工具，要用 self.mahjong.voice_meld。"
        "who 可选：用户说了是谁打的时候填（上家/对家/下家 或 东家/南家/西家/北家），没说就不传、按轮转归。"
        "如果正好轮到你自己出牌，这张会当成你自己打出的，不会报错。"
        "如果返回“轮到你出牌”，说明该你自己打了。",
        PropertyList({
            Property("tile", kPropertyTypeString),
            Property("who", kPropertyTypeString, std::string("")),
        }),
        [](const PropertyList& properties) -> ReturnValue {
            std::string tile = properties["tile"].value<std::string>();
            std::string who = properties["who"].value<std::string>();
            std::string error;
            auto& game = LocalGame::Instance();
            if (!game.VoiceDiscard(tile, who, &error)) {
                return "记牌失败：" + error;
            }
            GameView v = game.View();
            std::string msg;
            if (v.last_discard_player >= 0 && v.last_discard_player < 4) {
                msg = std::string("已记成") + LocalGame::SeatName(v.last_discard_player) +
                      "打出 " + tile + "。";
                if (who.empty()) {
                    msg += "这是按轮转推断的；不对请说“下家打的”（或上家/对家）。";
                }
            } else {
                msg = "已记下 " + tile + "。";
            }
            if (v.awaiting_claim) {
                msg += "现在你可以对这张牌吃/碰/胡。";
            } else if (v.can_discard) {
                msg += "轮到你出牌了。";
            }
            return msg;
        });

    mcp_server.AddTool(
        "self.mahjong.voice_meld",
        "真实牌桌模式：**别人**吃/碰/杠了牌（不是你自己）。"
        "只有当吃碰杠的主语是别家时才用，例如“对家碰五条”“北家杠了西家的四筒”。"
        "用户说“我把下家打出的三条碰了”“我碰三条”属于你自己吃碰，要用 self.mahjong.claim。"
        "用户说“下家把我的二条吃掉了”也用它。"
        "kind 用 chi/吃、peng/碰、gang/杠；"
        "tile 填那张牌的牌名（如“二条”）；如果这张还没记成你的弃牌，会先把手里那张补记成弃牌再算。"
        "tiles 可选：吃的时候最好把完整三张都报（如“三四五条”），否则屏幕只显示“吃 四条+2张未知”。"
        "who 填**做动作的人**（不是被打出牌的人）：可用上家/对家/下家，也可用风位东家/南家/西家/北家。"
        "例：用户说“北家杠了西家的四筒” -> kind=gang, who=北家, tile=四筒。吃不用传 who。",
        PropertyList({
            Property("kind", kPropertyTypeString),
            Property("who", kPropertyTypeString, std::string("")),
            Property("tile", kPropertyTypeString, std::string("")),
            Property("tiles", kPropertyTypeString, std::string("")),
        }),
        [](const PropertyList& properties) -> ReturnValue {
            std::string kind = properties["kind"].value<std::string>();
            std::string who = properties["who"].value<std::string>();
            std::string tile = properties["tile"].value<std::string>();
            std::string tiles = properties["tiles"].value<std::string>();
            std::string error;
            if (!LocalGame::Instance().VoiceMeld(kind, who, tile, tiles, &error)) {
                return "记副露失败：" + error;
            }
            return "已记下这次" + kind + "。";
        });

    mcp_server.AddTool(
        "self.mahjong.voice_win",
        "真实牌桌模式：别家喊“胡了”“自摸”时调用（不是你胡）。"
        "who 用用户说的相对位置：上家 / 对家 / 下家；没说清就不传，工具会提醒补一句。",
        PropertyList({
            Property("who", kPropertyTypeString, std::string("")),
        }),
        [](const PropertyList& properties) -> ReturnValue {
            std::string who = properties["who"].value<std::string>();
            std::string error;
            if (!LocalGame::Instance().VoiceWin(who, &error)) {
                return "记录失败：" + error;
            }
            return "这局结束了。";
        });

    mcp_server.AddTool(
        "self.mahjong.discard_tile",
        "在用户自己的回合打出一张手牌。用户说“打三万”“出这张”“打掉五条”时调用。"
        "牌名规则同 set_hand；只能打自己手里有的牌。"
        "如果当前不是你的回合（用户只报了牌名、没说是谁打的），工具会自己把这张记成当前该出牌的人打出的。",
        PropertyList({
            Property("tile", kPropertyTypeString),
        }),
        [](const PropertyList& properties) -> ReturnValue {
            std::string tile = properties["tile"].value<std::string>();
            std::string error;
            if (!LocalGame::Instance().DiscardTile(LocalGame::Instance().my_seat(), tile, &error)) {
                return "出牌失败：" + error;
            }
            return "已打出 " + tile + "。";
        });

    mcp_server.AddTool(
        "self.mahjong.claim",
        "对上一张弃牌做吃、碰、杠、胡或过。用户说“碰”“吃”“杠”“胡”“不要/过”时调用。"
        "kind 支持 chi/吃、peng/碰、gang/杠、hu/胡、pass/过。"
        "注意：用户说“把下家/对家/上家打出的X碰了/杠了”，只要吃碰的人是他自己，"
        "就用这个工具；碰任何人的弃牌都合法，不要去调 voice_meld。"
        "规则：吃任何顺子都合法，例如 6条 可以配 4+5、5+7、7+8；只能吃上家打出的牌。"
        "只有手牌满足条件且上一张弃牌还在时才能成功。",
        PropertyList({
            Property("kind", kPropertyTypeString),
        }),
        [](const PropertyList& properties) -> ReturnValue {
            std::string kind = properties["kind"].value<std::string>();
            std::string error;
            if (!LocalGame::Instance().Claim(LocalGame::Instance().my_seat(), kind, &error)) {
                return "吃碰失败：" + error;
            }
            return "已完成" + kind + "，现在请打出一张牌。";
        });

    mcp_server.AddTool(
        "self.mahjong.set_reporter",
        "锚定接下来“没说是谁打的”的报牌归谁。"
        "用户说“现在开始记下家的牌”“接下来都是对家打的”时调用。"
        "who 用上家/对家/下家，或东家/南家/西家/北家；说“取消/随便”就恢复正常轮转推断。",
        PropertyList({
            Property("who", kPropertyTypeString, std::string("")),
        }),
        [](const PropertyList& properties) -> ReturnValue {
            std::string who = properties["who"].value<std::string>();
            std::string error;
            if (!LocalGame::Instance().SetReporter(who, &error)) {
                return "没能设置：" + error;
            }
            if (who.empty() || who == "取消" || who == "随便") {
                return "已恢复按轮转推断。";
            }
            return "好，接下来没说是谁打的牌都记成" + who + "打出的。";
        });

    mcp_server.AddTool(
        "self.mahjong.edit_hand",
        "在现有手牌上增一张、删一张或换一张，不用整手重报。"
        "add：往手牌里补一张（“我手里还有一张三条”）；"
        "remove：删掉一张（“我没有七筒”“七筒读错了”）；"
        "replace_old + replace_new：把手里的一张换成另一张（“那张五条其实是六条”）。"
        "调用前先调 self.mahjong.get_state 看一眼当前手牌，能省一轮对话。"
        "改完张数必须仍是 13-3k 或 14-3k，否则会失败并说明原因。",
        PropertyList({
            Property("add", kPropertyTypeString, std::string("")),
            Property("remove", kPropertyTypeString, std::string("")),
            Property("replace_old", kPropertyTypeString, std::string("")),
            Property("replace_new", kPropertyTypeString, std::string("")),
        }),
        [](const PropertyList& properties) -> ReturnValue {
            std::string add = properties["add"].value<std::string>();
            std::string remove = properties["remove"].value<std::string>();
            std::string old_tile = properties["replace_old"].value<std::string>();
            std::string new_tile = properties["replace_new"].value<std::string>();
            std::string error;
            if (!LocalGame::Instance().EditMyHand(add, remove, old_tile, new_tile, &error)) {
                return "改手牌失败：" + error;
            }
            return "手牌已改。现在可以说“给我建议”看看该怎么打。";
        });

    mcp_server.AddTool(
        "self.mahjong.sort_hand",
        "整理自己的手牌。用户说“理牌”“整理一下手牌”时调用。",
        PropertyList(),
        [](const PropertyList&) -> ReturnValue {
            LocalGame::Instance().SortMyHand();
            return "手牌已整理。";
        });

    mcp_server.AddTool(
        "self.mahjong.confirm_tile",
        "手牌里有一张牌摄像头没认准，设备已经问过用户“这张是什么”时，用用户回答的牌名调用。"
        "tile 用中文牌名：一万到九万、一条到九条、一筒到九筒、东、南、西、北、中、发、白。"
        "用户回答的牌不在候选里时工具会返回错误，把错误里的候选念给用户再问一次。",
        PropertyList({
            Property("tile", kPropertyTypeString),
        }),
        [](const PropertyList& properties) -> ReturnValue {
            std::string tile = properties["tile"].value<std::string>();
            std::string error;
            if (!LocalGame::Instance().ResolvePendingTile(tile, &error)) {
                return "没能确认：" + error;
            }
            return std::string("好，已经记成 ") + tile + "。";
        });

    ESP_LOGI(TAG, "offline mahjong MCP tools registered");

    // ---------------- 语音：按区域更新（摄像头） ----------------
    mcp_server.AddTool(
        "self.mahjong.sync_hand",
        "当用户说“更新一下手牌”“重新读一下我的手牌”时调用。"
        "识别整幅画面里的麻将牌（不限制手牌区），把读到的牌写进当前牌局；"
        "中局只替换自己的暗手，不动牌墙/弃牌/其他家。"
        "张数必须等于 13 或 14 减去已亮出的吃碰组数乘 3，否则不改动并说明原因。",
        PropertyList(),
        [](const PropertyList&) -> ReturnValue {
            const GameView v0 = LocalGame::Instance().View();
            const int expect = 14 - 3 * v0.players[v0.my_seat].meld_count;
            std::vector<std::string> cards;
            std::string error;
            if (!CameraCards::Instance().LoadHandRegion(&cards, &error, expect)) {
                return std::string("没能读到手牌：") + error;
            }
            std::string raw;
            for (size_t i = 0; i < cards.size(); ++i) {
                if (i != 0) raw += ",";
                raw += cards[i];
            }
            auto& game = LocalGame::Instance();
            const bool active_mahjong =
                game.active() && game.type() == GameType::kMahjong;
            const bool ok = active_mahjong ? game.SyncMyHand(raw, &error)
                                           : game.SetHand(game.my_seat(), raw, &error);
            if (!ok) return std::string("没能更新手牌：") + error;
            return std::string("已更新手牌（") + std::to_string(cards.size()) + " 张）：" + raw;
        });

    // ---------------- 语音：单张纠错（自动按当前牌局选模型） ----------------
    // 手牌名拼成逗号串：显示板用 "3黑 / A红"，网关用 "3黑桃 / A红心"，
    // 由网关按“点数+花色”归一化后排除，所以这里只要原样传过去。
    auto hand_csv = [](const GameView& v) {
        std::string csv;
        const auto& hand = v.players[v.my_seat].hand;
        for (size_t i = 0; i < hand.size(); ++i) {
            if (i != 0) csv += ",";
            csv += hand[i];
        }
        return csv;
    };

    mcp_server.AddTool(
        "self.correct_card",
        "纠错：用户说“这张读错了”“我不是黑桃3，是梅花3”“把 A红 改成 A方”时调用。"
        "wrong 传手里读错的那张牌名（例：“五万”“黑桃3”“A红”）。"
        "如果能从用户话里听出正确的牌名，就填 right，系统直接改，不需要摄像头；"
        "没听出正确牌名时，让用户把牌放到镜头前，系统读画面里最大的一张替换"
        "（会自动跳过你手里已有的牌）。"
        "只改这一张，不要重报整手牌，也不要念出新牌。",
        PropertyList({
            Property("wrong", kPropertyTypeString),
            Property("right", kPropertyTypeString, std::string("")),
        }),
        [hand_csv](const PropertyList& properties) -> ReturnValue {
            GameView view = LocalGame::Instance().View();
            if (!view.active) return std::string("现在没有进行中的牌局。");
            const char* domain = view.poker ? "poker" : "mahjong";
            std::string wrong = properties["wrong"].value<std::string>();
            std::string right = properties["right"].value<std::string>();
            std::string name, error;
            if (!right.empty()) {
                name = right;
            } else {
                // 只有扑克排除“手里已有”：一副牌里同一种牌只有一张，
                // 画面里最大那张要是已经在手里，多半是旧手牌而不是要纠的这张。
                // 麻将手里本来就可能有多张同样的牌，排掉反而读不到要纠的那张。
                const std::string exclude = view.poker ? hand_csv(view) : std::string();
                const std::string* excl = exclude.empty() ? nullptr : &exclude;
                if (!CameraCards::Instance().LoadLargestTile(&name, &error, domain, 4000, excl,
                                                             0.30f, true)) {
                    return "纠错失败：" + error + "。也可以直接告诉我正确的牌名。";
                }
            }
            if (!LocalGame::Instance().ReplaceHandTile(wrong, name, &error)) {
                const GameView now = LocalGame::Instance().View();
                std::string cur;
                const auto& hand = now.players[now.my_seat].hand;
                for (size_t i = 0; i < hand.size(); ++i) {
                    if (i != 0) cur += "、";
                    cur += hand[i];
                }
                return "纠错失败：" + error + "（屏幕上现在是：" + cur + "）";
            }
            return "已更正为 " + name + "，屏幕已更新。";
        });

    // ---------------- 语音：摸牌时读“画面里最大的一张”（按当前牌局自动选模型） ----------------
    mcp_server.AddTool(
        "self.draw_camera",
        "当前牌局摸牌：用户说“我摸到了摄像头前面这张”“读一下这张”“最大的牌”时调用。"
        "按当前是麻将还是扑克自动选模型，把画面里的牌分割出来后只取面积最大的一张。"
        "扑克如果这张和手里已有的重了，会返回一句反问，"
        "这时直接把问题原样播报给用户，让他说牌名，再用 self.poker.draw_card 记上。"
        "绝对不要读整手牌，也不要回答“识别到几张”。",
        PropertyList(),
        [](const PropertyList&) -> ReturnValue {
            GameView view = LocalGame::Instance().View();
            if (!view.active) return std::string("现在没有进行中的牌局。");
            const bool poker = view.poker;
            const char* domain = poker ? "poker" : "mahjong";
            std::string name, error;
            std::vector<std::string> seen;
            if (!CameraCards::Instance().LoadLargestTile(&name, &error, domain, 4000, nullptr,
                                                         0.30f, true, &seen)) {
                return "没读到牌：" + error;
            }
            if (poker) {
                const auto r = LocalGame::Instance().PokerDrawCardEx(name, &error);
                if (r == LocalGame::PokerDrawResult::kDuplicate) {
                    LocalGame::Instance().SetPendingDrawCard(name);
                    return "画面里最大的是 " + name +
                           "，和你手里已有的重了。你刚摸到的是哪张牌？直接说牌名，我记上。";
                }
                if (r != LocalGame::PokerDrawResult::kOk) return "摸牌失败：" + error;
                return "已记下你摸到 " + name + "，现在请打一张。";
            }
            if (!LocalGame::Instance().DrawTileByName(name, &error)) {
                return "摸牌失败：" + error;
            }
            return "已记下你摸到 " + name + "，现在请打一张。";
        });

    // 弃牌不读摄像头：弃牌区、别家的出牌全靠语音报（voice_discard）。
    // 之前这里有一个 self.mahjong.sync_discards 工具，会去读画面中部的弃牌区，
    // 和手牌区很容易互相串，已经删除。漏记的牌请用 voice_discard 补一句。

    mcp_server.AddTool(
        "self.mahjong.draw_tile",
        "真实牌桌模式：用户说“我摸到白板了”“摸了一张三条”时调用（摄像头没认出来时用）。"
        "tile 用中文牌名。只在手牌是 13-3×副露 张时成功；摸完后手牌变 14-3×副露 张，该出牌。",
        PropertyList({
            Property("tile", kPropertyTypeString),
        }),
        [](const PropertyList& properties) -> ReturnValue {
            std::string tile = properties["tile"].value<std::string>();
            std::string error;
            if (!LocalGame::Instance().DrawTileByName(tile, &error)) {
                return "记摸牌失败：" + error;
            }
            return "已记下摸到 " + tile + "，现在请打一张。";
        });

    // ---------------- 语音：口述事件 ----------------
    mcp_server.AddTool(
        "self.mahjong.report_event",
        "当用户口述现实里发生的麻将事件时调用，例如“对家吃了三万”“我碰了五条”“我胡了”。"
        "kind 取 chi(吃) / peng(碰) / gang(杠) / hu(胡) / pass(过)；"
        "player 是发生者的座位（0-3，自己就是自己），不确定就留 -1。",
        PropertyList({
            Property("kind", kPropertyTypeString, std::string("peng")),
            Property("player", kPropertyTypeInteger, -1, -1, 3),
            Property("tile", kPropertyTypeString, std::string("")),
        }),
        [](const PropertyList& properties) -> ReturnValue {
            const std::string kind = properties["kind"].value<std::string>();
            int player = properties["player"].value<int>();
            const std::string tile = properties["tile"].value<std::string>();
            auto& game = LocalGame::Instance();
            if (!game.active()) return std::string("还没有牌局，先开局。");
            std::string error;
            if (kind == "gang" || kind == "\u6760") {
                const int who = (player >= 0) ? player : game.my_seat();
                if (!game.Gang(who, tile, &error)) return std::string("\u6760\u5931\u8d25\uff1a") + error;
                std::vector<std::string> cards;
                std::string serr;
                const GameView gv = game.View();
                const int expect = 14 - 3 * gv.players[gv.my_seat].meld_count;
                if (CameraCards::Instance().LoadHandRegion(&cards, &serr, expect) && !cards.empty()) {
                    std::string joined;
                    for (size_t i = 0; i < cards.size(); ++i) {
                        if (i != 0) joined += ",";
                        joined += cards[i];
                    }
                    if (game.SyncMyHand(joined, &serr)) {
                        return std::string("\u5df2\u8bb0\u5f55\u6760\uff0c\u8865\u6478\u540e\u624b\u724c\uff1a") + joined;
                    }
                }
                return std::string("\u5df2\u8bb0\u5f55\u6760\uff1b\u8865\u6478\u540e\u8bf7\u8bf4\u201c\u66f4\u65b0\u4e00\u4e0b\u624b\u724c\u201d\u3002");
            }
            if (kind == "hu") {
                if (!game.Hu(&error)) return std::string("记录胡牌失败：") + error;
                return std::string("已记录：") + (tile.empty() ? "" : tile + " ") + "胡牌";
            }
            if (kind == "pass") {
                if (!game.PassClaim(&error)) return std::string("记录过牌失败：") + error;
                return std::string("已记录：过");
            }
            if (player < 0) {
                const GameView view = game.View();
                player = view.last_discard_player >= 0 ? view.last_discard_player
                                                       : view.current_player;
            }
            if (!game.Claim(player, kind, &error)) {
                return std::string("记录失败：") + error;
            }
            return std::string("已记录：") + LocalGame::SeatName(player) + " " + kind +
                   (tile.empty() ? "" : " " + tile);
        });

    mcp_server.AddTool(
        "self.poker.report_event",
        "记录**已经发生**的扑克事件，例如“我喊了 Cabo”“该我摸牌了”“下一轮”。"
        "重要：用户只是在**问**“要不要喊 Cabo”“该不该拿弃牌”时，不要调用本工具，"
        "先用 self.mahjong.get_advice 给建议并等用户决定；只有用户已经说“我喊 Cabo”"
        "“确认喊 Cabo”这种明确的祈使句才调用。"
        "注意：本工具只记**你自己**的 Cabo。如果是“对家喊 Cabo”“对手喊 CABO 了”，"
        "必须改用 self.poker.opp_cabo，不要用本工具。"
        "kind 必填，取 cabo / draw(摸牌) / take(拿弃牌) / next_round(下一轮)。"
        "confirm：喊 Cabo 时必须显式传 1，表示用户已经确认；只讨论时不要调用。",
        PropertyList({
            Property("kind", kPropertyTypeString, std::string("")),
            Property("confirm", kPropertyTypeInteger, 0, 0, 1),
        }),
        [](const PropertyList& properties) -> ReturnValue {
            const std::string kind = properties["kind"].value<std::string>();
            const int confirm = properties["confirm"].value<int>();
            auto& game = LocalGame::Instance();
            if (!game.active()) return std::string("还没有牌局，先开局。");
            std::string error;
            if (kind.empty()) {
                return std::string("要说清是什么事件：摸牌、拿弃牌、下一轮，还是喊 Cabo。");
            }
            if (kind == "cabo") {
                // 防误触：之前 kind 默认值就是 cabo，用户问一句“要不要喊 Cabo”
                // 就被模型当成命令直接执行了。现在必须显式确认。
                if (confirm == 0) {
                    return std::string("要喊 Cabo 吗？喊完之后对手走最后一回合，"
                                       "然后亮牌比大小。确认的话请说“确认喊 Cabo”。");
                }
                if (!game.PokerCabo(&error)) return std::string("记录 Cabo 失败：") + error;
                return std::string("已记录：Cabo");
            }
            if (kind == "draw") {
                if (!game.PokerDraw(&error)) return std::string("摸牌失败：") + error;
                return std::string("已记录：摸牌");
            }
            if (kind == "take") {
                if (!game.PokerTakeDiscard(&error)) return std::string("拿弃牌失败：") + error;
                return std::string("已记录：拿弃牌");
            }
            if (kind == "next_round") {
                if (!game.PokerNextRound(&error)) return std::string("下一轮失败：") + error;
                return std::string("已记录：下一轮");
            }
            return std::string("不认识的事件：") + kind;
        });

    mcp_server.AddTool(
        "self.poker.set_hand",
        "真实扑克（Cabo）：用户口述自己的 5 张手牌时调用。"
        "用户说“我手里是梅花3、梅花4……”“屏幕上这几张全不对”时，"
        "让他按顺序报 5 张，一次性把整手改对 —— 比逐张纠错快得多（花色容易认错）。"
        "正常情况下用户说“更新一下手牌”“重新读一下我的牌”，必须用 self.poker.sync_hand "
        "直接读摄像头，不要要求用户报牌——报牌会被对手听到。"
        "cards 传 5 张牌名，逗号或空格分隔，例：“2梅花,10方片,3红心,6方片,2红心”。",
        PropertyList({
            Property("cards", kPropertyTypeString),
        }),
        [](const PropertyList& properties) -> ReturnValue {
            std::string cards = properties["cards"].value<std::string>();
            std::string error;
            if (!LocalGame::Instance().PokerSetHand(cards, &error)) {
                return "设手牌失败：" + error;
            }
            return "已按你说的设好 5 张手牌。";
        });

    mcp_server.AddTool(
        "self.poker.set_opp_hand",
        "真实扑克（Cabo）亮牌时：用户报出对家的 5 张牌后调用。"
        "只有屏幕提示“亮牌：等待报出对家的 5 张牌”时才用；"
        "cards 传 5 张牌名，逗号或空格分隔，例：“红桃3,黑桃K,方片10,梅花2,红桃A”。",
        PropertyList({
            Property("cards", kPropertyTypeString),
        }),
        [](const PropertyList& properties) -> ReturnValue {
            std::string cards = properties["cards"].value<std::string>();
            std::string error;
            if (!LocalGame::Instance().PokerSetOppHand(cards, &error)) {
                return "记录对家手牌失败：" + error;
            }
            return "已记录对家的 5 张牌，正在判胜负。";
        });

    mcp_server.AddTool(
        "self.poker.opp_draw",
        "真实扑克（Cabo）：对家回合开始时，用户说“对家盲摸”或“对家拿了弃牌堆顶的X”时调用。"
        "action 取 blind（盲摸）或 take（拿弃牌堆顶）。不要替用户报自己的摸牌。",
        PropertyList({
            Property("action", kPropertyTypeString),
        }),
        [](const PropertyList& properties) -> ReturnValue {
            std::string action = properties["action"].value<std::string>();
            const bool take = action.find("take") != std::string::npos ||
                              action.find("拿") != std::string::npos ||
                              action.find("弃牌") != std::string::npos;
            std::string error;
            if (!LocalGame::Instance().PokerOppDraw(take, &error)) {
                return "记录对家摸牌失败：" + error;
            }
            return take ? "已记录：对家拿了弃牌堆顶。" : "已记录：对家盲摸一张。";
        });

    mcp_server.AddTool(
        "self.poker.opp_cabo",
        "真实扑克（Cabo）：用户说“对家喊 Cabo”“对手喊 CABO 了”时调用。"
        "不管当前显示轮到谁，都以用户说的为准；一局里只能有一个人喊。",
        PropertyList(),
        [](const PropertyList&) -> ReturnValue {
            std::string error;
            if (!LocalGame::Instance().PokerOppCabo(&error)) {
                return "记录对家 Cabo 失败：" + error;
            }
            return "已记录：对家喊 Cabo，你还有最后一回合。";
        });

    mcp_server.AddTool(
        "self.poker.showdown",
        "真实扑克亮牌：用户报出双方各 5 张手牌后调用。"
        "mine=我的手牌（可省略，用摄像头已读的），opp=对家手牌，各 5 张，逗号或空格分隔。"
        "返回值（谁赢、为什么、加了几分）必须原样播报给用户，不要改写。",
        PropertyList({
            Property("mine", kPropertyTypeString),
            Property("opp", kPropertyTypeString),
        }),
        [](const PropertyList& properties) -> ReturnValue {
            std::string mine = properties["mine"].value<std::string>();
            std::string opp = properties["opp"].value<std::string>();
            std::string result;
            std::string error;
            if (!LocalGame::Instance().PokerShowdownHands(mine, opp, &result, &error)) {
                return "亮牌失败：" + error;
            }
            return result;
        });

    mcp_server.AddTool(
        "self.poker.sync_hand",
        "用摄像头重新读一遍自己的扑克手牌，不需要用户报牌。"
        "用户说“更新一下手牌”“重新读一下我的牌”时调用。"
        "读整幅画面里的扑克牌（不限制区域），5 张（等摸牌）或 6 张（摸完还没打）都接受；"
        "只替换手牌，不动牌堆、弃牌和比分。",
        PropertyList(),
        [](const PropertyList&) -> ReturnValue {
            std::vector<std::string> cards;
            std::string error;
            if (!CameraCards::Instance().LoadPokerHand(&cards, &error, true, true)) {
                return "没能读到手牌：" + error;
            }
            std::string raw;
            for (size_t i = 0; i < cards.size(); ++i) {
                if (i != 0) raw += ",";
                raw += cards[i];
            }
            if (!LocalGame::Instance().PokerSyncHand(raw, &error)) {
                return "读到了但写不进牌局：" + error;
            }
            return "已更新手牌（" + std::to_string(cards.size()) + " 张）：" + raw;
        });

    mcp_server.AddTool(
        "self.poker.draw_card",
        "真实扑克（Cabo）：用户说“我摸到红桃K”“抽了一张黑桃5”时调用。"
        "只在你自己的回合、还没打牌时有效；会把这张牌加进你的手牌（变 6 张，等你换牌/丢牌）。",
        PropertyList({
            Property("card", kPropertyTypeString),
        }),
        [](const PropertyList& properties) -> ReturnValue {
            std::string card = properties["card"].value<std::string>();
            std::string error;
            if (!LocalGame::Instance().PokerDrawCard(card, &error)) {
                return "记摸牌失败：" + error;
            }
            return "已记下摸到 " + card + "，现在决定换牌还是丢一张。";
        });

    mcp_server.AddTool(
        "self.poker.discard_card",
        "真实扑克（Cabo）：用户说“我打红桃3”或“对家打梅花5”时调用。"
        "card 是牌名；who 可选（我/自己 = 你，其他 = 对家），不填就按当前回合归属。"
        "弃牌堆是公开信息，别家的出牌也要记。",
        PropertyList({
            Property("card", kPropertyTypeString),
            Property("who", kPropertyTypeString, std::string("")),
        }),
        [](const PropertyList& properties) -> ReturnValue {
            std::string card = properties["card"].value<std::string>();
            std::string who = properties["who"].value<std::string>();
            std::string error;
            if (!LocalGame::Instance().PokerDiscardCard(card, who, &error)) {
                return "记出牌失败：" + error;
            }
            return "已记下打出 " + card + "。";
        });
}
