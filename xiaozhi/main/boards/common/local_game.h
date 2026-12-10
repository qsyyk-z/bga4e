#pragma once

#include <array>
#include <mutex>
#include <string>
#include <vector>

enum class GameType {
    kMahjong = 0,
    kPoker = 1,
};


struct PlayerView {
    std::string name;
    std::vector<std::string> discards;
    std::vector<std::string> melds;
    std::vector<std::string> hand;  // 演示模式显示四家；正式模式只显示自己
    int hand_count = 0;
    int meld_count = 0;
};

struct GameView {
    bool active = false;
    bool finished = false;
    bool demo = false;
    GameType type = GameType::kMahjong;
    int my_seat = 0;
    int current_player = 0;
    int wall_remaining = 0;
    int turn = 0;
    int winner = -1;
    bool my_turn = false;
    bool awaiting_discard = false;
    bool can_discard = false;
    bool can_hu = false;
    bool awaiting_claim = false;
    bool can_chi = false;
    bool can_peng = false;
    bool claim_can_hu = false;
    // 明杠窗口：别人打出第四张，手里正好三张。暗杠/补杠在自己回合处理，
    // 不占用这个窗口。
    bool claim_can_gang = false;
    bool last_claimed = false;
    // 扑克双人 Cabo 规则
    bool poker = false;
    bool poker_can_draw = false;
    bool poker_can_take = false;
    bool poker_can_cabo = false;
    bool poker_round_over = false;
    bool poker_match_over = false;
    // 亮牌阶段、还没报对家手牌：UI 要暂缓显示对家牌并提示用户报牌
    bool poker_waiting_opp_hand = false;
    int poker_score_me = 0;
    int poker_score_opp = 0;
    int poker_round = 1;
    std::string poker_result;
    std::string current_name;
    std::string last_discard;
    std::string claim_tile;
    std::string result;
    int last_discard_player = -1;
    int claim_from = -1;
    std::vector<std::string> my_hand;
    std::array<PlayerView, 4> players;
};

struct AdviceView {
    std::string action;
    std::string reason;
    std::string meta;
    int discard_index = -1;
};

// 完全运行在 4.3C 上的离线牌局。没有 HTTP、没有后端、没有 WiFi 依赖。
class LocalGame {
public:
    static LocalGame& Instance();

    // 开始一局。demo=true 时全部座位自动摸打，但轮到自己摸牌后会停住，
    // 等待用户点手牌出牌；false 时手牌由摄像头/语音读入后进入。
    void Start(GameType type, int my_seat, bool demo);

    // 推进一局。demo 模式下会自动摸打；轮到自己时只摸牌并停住等待出牌。
    // 返回 true 表示状态发生变化。
    bool Tick();
    bool DrawForMe();

    // 停止当前牌局，回到未开始状态。
    void Stop();

    bool active() const;
    GameType type() const;
    int my_seat() const;
    bool demo() const;

    GameView View() const;
    GameView ViewFor(int seat) const;
    AdviceView Advice() const;
    AdviceView AdviceFor(int seat) const;

    // 给 LLM 的完整分析材料：包含牌张剩余、各家弃牌/副露、候选打牌的风险和进张。
    // 设备端只负责算事实，最终建议由小智的 LLM 生成。
    std::string AdvicePrompt() const;
    std::string AdvicePromptFor(int seat) const;

    // 语音/摄像头录入：支持“一万、二万、三条”或 1W/1B/1P/EA 等代码。
    bool SetHand(int player, const std::string& raw, std::string* error = nullptr);
    // 扑克：把识别到的 5 张牌写进牌局（替换手牌，不动牌局流程）
    // 开局前校验：牌名是否认识、是否正好 5 张、有无重复。
    bool CheckPokerHand(const std::string& raw, std::string* error = nullptr);

    bool SetPokerHand(int player, const std::string& raw, std::string* error = nullptr);
    // 中局同步：只替换自己的暗手，不动牌墙/弃牌/他家。
    // 合法张数 = 13 或 14 减去已亮出的副露组数×3（13-3k / 14-3k）。
    bool SyncMyHand(const std::string& raw, std::string* error = nullptr);

    // 纠错：用户指出某张牌读错时，直接把手里那张换成 now。
    // 不重报整手牌（对面听不到），只改这一张并记日志。
    bool ReplaceHandTile(const std::string& wrong, const std::string& now,
                         std::string* error = nullptr);

    // 语音核对：摄像头连续三帧对不上的那张牌先挂起，等用户口头确认。
    // recorded 是当前记录里的那张，candidates 是“可能是哪些”。
    void SetPendingTile(const std::string& recorded,
                        const std::vector<std::string>& candidates);
    void ClearPendingTile();
    bool HasPendingTile() const;
    std::string PendingTileQuestion() const;
    // 用户回答的那张牌；答对“记录里那张”就什么都不改。
    bool ResolvePendingTile(const std::string& raw, std::string* error = nullptr);

    // 语音/摄像头补记一张弃牌；不会重复摸牌。
    bool RecordDiscard(int player, const std::string& raw, std::string* error = nullptr);

    // 语音报牌（真实牌桌）：别家口头报出的牌，按 who 或当前轮转归属，
    // 记入弃牌堆并推进轮转。who 可用上家/对家/下家或东家/南家/西家/北家。
    bool VoiceDiscard(const std::string& raw, const std::string& who = "",
                      std::string* error = nullptr);

    // 真实牌桌：别家口头喊碰/杠/吃，把那张弃牌收走记成该家的副露。
    // who: 上家/对家/下家（相对位置，自动换座位）；空=不确定，工具会反问。
    // 吃不需要 who：吃只能由出牌人的下家吃，座位是唯一的。
    // tile: 可选。用户说“我的二条被下家吃了”时传二条；如果这张
    // 还没记成自己打出的牌，工具会先把手里那张记成弃牌再算吃碰。
    bool VoiceMeld(const std::string& kind, const std::string& who = "",
                   const std::string& tile = "", const std::string& meld_tiles = "",
                   std::string* error = nullptr);

    // 真实牌桌：别人喊“胡了”。who 同上，空=不知道是谁，会让用户补一句。
    bool VoiceWin(const std::string& who = "", std::string* error = nullptr);

    // 真实牌桌：摄像头没认出来时，用户口头报“我摸到白板了”。
    // 手牌必须正好是 13-3×副露 张。
    bool DrawTileByName(const std::string& raw, std::string* error = nullptr);

    // 出牌：index 是当前排序后手牌的下标；success 后会自动轮转并检测吃碰。
    bool DiscardIndex(int player, int index, std::string* error = nullptr);

    // 出牌：按牌名指定，自动找第一张匹配的牌。
    bool DiscardTile(int player, const std::string& raw, std::string* error = nullptr);

    // 吃/碰/胡最近一张弃牌。kind: "chi"/"peng"/"hu"/"吃"/"碰"/"胡"。
    bool Claim(int player, const std::string& kind, std::string* error = nullptr);
    // 杠：不明杠就按暗杠处理（手里需 4 张）；杠后自动补摸一张。
    bool Gang(int player, const std::string& raw, std::string* error = nullptr, int discarder = -1);
    bool PassClaim(std::string* error = nullptr);

    // 语音改手牌：在现有手牌上增一张/删一张/换一张，不用整手重报。
    // add、remove、replace_old 都可以为空，只处理传了的那几项。
    // 改完张数必须仍是 13-3k 或 14-3k，同一张牌不超过 4 张。
    bool EditMyHand(const std::string& add, const std::string& remove,
                    const std::string& replace_old, const std::string& replace_new,
                    std::string* error = nullptr);

    // 锚定接下来的无主语报牌归谁（上家/对家/下家/风位）。
    // who 为空或是“取消/清空”时回到按轮转推断。
    bool SetReporter(const std::string& who, std::string* error = nullptr);
    bool Hu(std::string* error = nullptr);  // 自己摸到胡牌

    // 扑克双人 Cabo：盲抽、拿弃牌堆顶、弃一张、喊 Cabo、下一轮。
    bool PokerDraw(std::string* error = nullptr);
    bool PokerTakeDiscard(std::string* error = nullptr);
    bool PokerDiscard(int index, std::string* error = nullptr);
    bool PokerCabo(std::string* error = nullptr);
    bool PokerNextRound(std::string* error = nullptr);

    // 真实对局：对家的回合由用户口报（盲摸 / 拿弃牌堆顶 / 喊 Cabo）。
    bool PokerOppDraw(bool take_discard, std::string* error = nullptr);
    bool PokerOppCabo(std::string* error = nullptr);

    // 亮牌：双方各报 5 张，比较大小、说明原因并记分；
    // result 返回给语音播报（谁赢、为什么、加了几分）。
    bool PokerShowdownHands(const std::string& mine, const std::string& opp,
                            std::string* result = nullptr,
                            std::string* error = nullptr);

    // 真实扑克（Cabo）：语音录入“我摸到红桃K”“我打梅花5”“对家打方块3”。
    // 别家的摸牌是私下的，不录入；但别家的弃牌是公开信息，要记。
    bool PokerDrawCard(const std::string& raw, std::string* error = nullptr);
    bool PokerDiscardCard(const std::string& raw, const std::string& who = "",
                          std::string* error = nullptr);

    // 带结果的摸牌：和手里已有的牌重复时返回 kDuplicate，
    // 界面借此弹“语音确认”，而不是直接把用户挡回去。
    enum class PokerDrawResult { kOk, kDuplicate, kBlocked };
    PokerDrawResult PokerDrawCardEx(const std::string& raw, std::string* error = nullptr);

    // “画面里最大的一张和手里重复了，等用户说是哪张”这个待确认状态。
    void SetPendingDrawCard(const std::string& name);
    std::string PendingDrawCard() const;
    void ClearPendingDrawCard();

    // 真实扑克：摄像头认不准时，用户直接报完整手牌（5 张）。
    // 例：“2梅花、10方片、3红心、6方片、2红心”
    bool PokerSetHand(const std::string& raw, std::string* error = nullptr);

    // 真实扑克：摄像头直接读手牌（中局只换自己的 5/6 张，
    // 不动牌堆、弃牌和比分）。6 张 = 摸完还没打，5 张 = 等摸牌。
    bool PokerSyncHand(const std::string& raw, std::string* error = nullptr);

    // 亮牌时只报对家 5 张（选手牌也报时优先用 PokerShowdownHands）。
    bool PokerSetOppHand(const std::string& raw, std::string* error = nullptr);

    bool SortHand(int player);
    bool SortMyHand();

    std::string StateText() const;
    std::string StateTextFor(int seat) const;
    std::string AdviceText() const;
    std::string AdviceTextFor(int seat) const;

    static const char* TypeName(GameType type);
    static const char* SeatName(int seat);
    // 扑克牌名（"3黑 / A红"），和界面、语音共用同一套写法。
    static std::string CardName(int card);

private:
    struct Meld {
        int kind = 1;  // 0=吃, 1=碰, 2=杠
        std::array<int, 3> tiles{};
        bool is_gang = false;
        // 吃的时候如果只报了被吃的那一张，另两张未知：
        // tiles_known=false，显示“吃 四条+?”，且不计入牌张统计。
        bool tiles_known = true;
    };

    struct PokerState {
        bool active = false;
        int my_seat = 0;
        int opp_seat = 2;
        int scores[2] = {0, 0};
        int round = 1;
        std::vector<int> hands[2];
        std::vector<int> wall;
        std::vector<int> discards;
        // 与 discards 平行：每张牌是谁丢的（0=我，1=对家）。
        // 弃牌堆是公共的，但界面要分开两栏展示，所以得记归属。
        std::vector<int> discard_by;
        int current = 0;
        int cabo_by = -1;
        bool awaiting_draw = false;
        bool awaiting_discard = false;
        // 真实对局：对家手牌不可见，亮牌时必须由用户报出，
        // 不能拿引擎随机发的牌去判胜负。
        bool opp_known = false;
        bool awaiting_opp_hand = false;
        bool round_over = false;
        bool match_over = false;
        int winner = -1;
        std::string result;
    };

    LocalGame() = default;
    ~LocalGame() = default;
    LocalGame(const LocalGame&) = delete;
    LocalGame& operator=(const LocalGame&) = delete;

    void StartPokerMatchLocked(int my_seat);
    void StartPokerRoundLocked();
    bool TickPokerLocked();
    bool DrawPokerLocked(bool take_discard, std::string* error);
    bool DiscardPokerLocked(int index, std::string* error);
    bool CaboPokerLocked(std::string* error);
    // 真正执行喊 Cabo（调用方已持锁）：玩家和 AI 共用。
    // 不能用 CaboPokerLocked 代替：那个是玩家入口，带“只能在自己回合”的限制，
    // AI 回合 current=1 会被它拒掉，导致 Tick 每次返回 false、牌局卡死。
    bool CaboByLocked(int caller, std::string* error);
    bool NextPokerRoundLocked(std::string* error);
    void FinishPokerRoundLocked(bool cabo);
    void PokerShowdownLocked();
    int ChoosePokerDiscardLocked(int player) const;
    int BestPokerDrawChoiceLocked(int player) const;
    bool PokerShouldCaboLocked(int player) const;
    int PokerHandScoreLocked(int player) const;
    GameView ViewPokerLocked(int seat) const;
    AdviceView AdvicePokerLocked(int seat) const;

    void StartLocked(GameType type, int my_seat, bool demo);
    bool TickLocked();
    bool SetHandLocked(int player, const std::string& raw, std::string* error);
    bool RecordDiscardLocked(int player, const std::string& raw, std::string* error);
    bool DiscardIndexLocked(int player, int index, std::string* error);
    bool ClaimLocked(int player, const std::string& kind, std::string* error);
    // 杠的统一入口（调用方已持锁）：明杠/暗杠/补杠都在这里分派。
    bool GangLocked(int player, int tile, int discarder, std::string* error);
    bool ApplyClaimLocked(int player, int kind, int discarder, int tile);
    bool TryResolveClaimsLocked(int discarder, int tile);
    bool ShouldClaimLocked(int player, int kind, int tile) const;
    bool CanWinLocked(int player, int extra_tile = -1) const;
    bool CanHuOnDiscardLocked(int player, int tile) const;
    void FinishWinLocked(int player, int tile, bool self_draw);
    void HandleDiscardLocked(int player, int tile);
    void PassClaimLocked();
    bool HuLocked(int player, int tile, bool self_draw, std::string* error);
    int CountTileLocked(int tile) const;
    int RemainingVisibleLocked(int tile) const;
    bool ValidateLocked(std::string* error = nullptr) const;
    // 记牌器：真实录入的手牌 + 我的副露 + 我打出的弃牌，每种牌实物只有 4 张。
    // 超了就是识别错了，直接拒收，不把“不存在的第 5 张”写进牌局。
    bool CheckPhysicalLocked(const std::vector<int>& hand, std::string* error) const;

    std::array<int, 34> TileCountsLocked() const;
    std::array<int, 34> PublicTileCountsLocked(int seat) const;    int DiscardDangerLocked(int seat, int tile, const std::array<int, 34>& counts) const;
    // 把危险度翻成人话：哪一家在提防什么，为什么这张危险/安全。
    std::string DangerReasonLocked(int seat, int tile,
                                   const std::array<int, 34>& counts) const;
    // 手牌路线判断：哪门最多、对子几个、是否门清，决定走速度还是做大牌。
    std::string HandShapeHintLocked(int seat) const;
    // 对手画像：从副露和弃牌推断每家可能在收哪一门、离听牌远近。
    std::string OpponentProfileLocked(int seat) const;
    std::string TileCountsTextLocked(const std::array<int, 34>& counts) const;
    std::string MahjongAdvicePromptLocked(int seat) const;
    std::string PokerAdvicePromptLocked(int seat) const;
    void AdvanceAfterDiscardLocked(int player);
    bool DrawForPlayerLocked(int player);
    int ChooseDiscardLocked(int player) const;
    int TargetHandSizeLocked(int player) const;
    void SortHandLocked(int player);
    bool CanClaimLocked(int player, int kind, int tile) const;
    void BuildMeldsLocked(int player, PlayerView* out) const;
    std::string MeldTextLocked(const Meld& meld) const;
    AdviceView AdviceLocked(int seat) const;
    GameView ViewLocked(int seat) const;
    std::string StateTextLocked(int seat) const;
    // 换手牌的统一入口：校验张数 + 记牌器 + 同步牌墙/出牌状态
    bool ApplyMyHandLocked(const std::vector<int>& parsed, std::string* error);

    mutable std::mutex mutex_;
    bool active_ = false;
    bool finished_ = false;
    bool demo_ = false;
    bool waiting_for_discard_ = false;
    bool last_claimed_ = false;
    bool awaiting_claim_ = false;
    bool claim_can_chi_ = false;
    bool claim_can_peng_ = false;
    bool claim_can_hu_ = false;
    int claim_from_ = -1;
    int claim_tile_ = -1;
    // 语音报牌锚定：用户说“记下家的牌”后，无主语的报牌优先归这个座位。
    // -1 表示不锚定，按当前轮转推断。
    int reporter_seat_ = -1;
    int winner_ = -1;
    std::string result_;
    GameType type_ = GameType::kMahjong;
    int my_seat_ = 0;
    int current_player_ = 0;
    int turn_ = 1;
    int last_player_ = -1;
    int last_tile_ = -1;
    std::vector<int> wall_;
    std::array<std::vector<int>, 4> hands_;
    std::array<std::vector<int>, 4> discards_;
    std::array<std::vector<Meld>, 4> melds_;
    // 扑克读牌：画面最大一张和手里重复时，记下它等语音确认
    // （空串 = 没有待确认）。语音报出正确牌名后由 draw_card 消掉。
    std::string poker_pending_draw_;
    // 语音核对：摄像头连三帧对不上的那张牌
    bool pending_tile_ = false;
    int pending_recorded_ = -1;
    std::vector<int> pending_candidates_;
    PokerState poker_;
};
