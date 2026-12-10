#include "local_game.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <functional>
#include <utility>
#include <esp_log.h>
#include <esp_random.h>
#include <random>

#define TAG "LocalGame"

namespace {

constexpr int kMahjongKinds = 34;
constexpr int kPokerCards = 54;

const char* kMahjongNames[kMahjongKinds] = {
    "一万", "二万", "三万", "四万", "五万", "六万", "七万", "八万", "九万",
    "一条", "二条", "三条", "四条", "五条", "六条", "七条", "八条", "九条",
    "一筒", "二筒", "三筒", "四筒", "五筒", "六筒", "七筒", "八筒", "九筒",
    "东", "南", "西", "北", "中", "发", "白",
};

const char* kSeatNames[4] = {"东", "南", "西", "北"};

std::string Upper(std::string value) {
    for (char& ch : value) {
        ch = static_cast<char>(std::toupper(static_cast<unsigned char>(ch)));
    }
    return value;
}

std::string Trim(std::string value) {
    value.erase(value.begin(), std::find_if(value.begin(), value.end(), [](unsigned char ch) {
        return !std::isspace(ch);
    }));
    value.erase(std::find_if(value.rbegin(), value.rend(), [](unsigned char ch) {
        return !std::isspace(ch);
    }).base(), value.end());
    return value;
}

std::string Join(const std::vector<int>& tiles, int limit, bool poker) {
    std::string out;
    int count = 0;
    for (int tile : tiles) {
        if (count >= limit) {
            out += "…";
            break;
        }
        if (!out.empty()) {
            out += "、";
        }
        if (poker) {
            static const char* suits[4] = {"黑", "红", "梅", "方"};
            static const char* ranks[13] = {"2", "3", "4", "5", "6", "7", "8", "9",
                                            "10", "J", "Q", "K", "A"};
            if (tile == 52) {
                out += "小王";
            } else if (tile == 53) {
                out += "大王";
            } else if (tile >= 0 && tile < 52) {
                out += ranks[tile % 13];
                out += suits[tile / 13];
            }
        } else if (tile >= 0 && tile < kMahjongKinds) {
            out += kMahjongNames[tile];
        }
        count++;
    }
    return out;
}

std::string TileName(int tile, bool poker) {
    return Join({tile}, 1, poker);
}

// 把“上家/对家/下家”换成座位号（相对自己）：下家+1、对家+2、上家+3。
// 注意：绝对不能把 0/1/2/3 写死当成下家/对家/上家 —— 自己坐哪一家是变的。
int SeatFromWho(int my_seat, const std::string& who) {
    if (who.empty()) return -1;
    if (who.find("上家") != std::string::npos || who == "shang" || who == "prev") {
        return (my_seat + 3) % 4;
    }
    if (who.find("对家") != std::string::npos || who == "dui" || who == "opposite") {
        return (my_seat + 2) % 4;
    }
    if (who.find("下家") != std::string::npos || who == "xia" || who == "next") {
        return (my_seat + 1) % 4;
    }
    if (who.find("我") != std::string::npos || who.find("自己") != std::string::npos ||
        who == "self") {
        return my_seat;
    }
    // 风位是固定的：东=0 南=1 西=2 北=3（和界面上的名字一致）
    static const char* kWinds[4] = {"东", "南", "西", "北"};
    for (int i = 0; i < 4; ++i) {
        if (who.find(kWinds[i]) != std::string::npos) return i;
    }
    return -1;
}

std::string NormalizeSeparators(std::string raw) {
    for (const char* sep : {"，", "、", "；"}) {
        size_t pos = 0;
        while ((pos = raw.find(sep, pos)) != std::string::npos) {
            raw.replace(pos, std::string(sep).size(), ",");
            pos += 1;
        }
    }
    return raw;
}

std::vector<std::string> SplitTiles(const std::string& raw) {
    std::string normalized = NormalizeSeparators(raw);
    std::vector<std::string> out;
    std::string current;
    for (char ch : normalized) {
        if (ch == ',' || ch == ' ' || ch == '\t' || ch == '\n' || ch == '\r') {
            if (!current.empty()) {
                out.push_back(Trim(current));
                current.clear();
            }
        } else {
            current.push_back(ch);
        }
    }
    if (!current.empty()) {
        out.push_back(Trim(current));
    }
    return out;
}

int ParseMahjongTile(const std::string& raw) {
    std::string value = Trim(raw);
    if (value.empty()) {
        return -1;
    }
    if (value == "红中") {
        return 31;
    }
    if (value == "幺鸡") {
        return 9;
    }
    if (value == "一饼") {
        return 18;
    }
    for (int i = 0; i < kMahjongKinds; ++i) {
        if (value == kMahjongNames[i]) {
            return i;
        }
    }
    // 摄像头协议可能输出阿拉伯数字 + 花色，例如 5万 / 5条 / 5筒。
    if (value.size() >= 4 && value[0] >= '1' && value[0] <= '9') {
        const std::string suffix = value.substr(1);
        int number = value[0] - '1';
        if (suffix == "万") return number;
        if (suffix == "条") return 9 + number;
        if (suffix == "筒") return 18 + number;
    }
    std::string upper = Upper(value);
    if (upper == "EA") return 27;
    if (upper == "SO") return 28;
    if (upper == "WE") return 29;
    if (upper == "NO") return 30;
    if (upper == "CE") return 31;
    if (upper == "GR") return 32;
    if (upper == "WH") return 33;
    if (upper.size() >= 2 && upper[0] >= '1' && upper[0] <= '9') {
        int number = upper[0] - '1';
        switch (upper[1]) {
            case 'W': return number;
            case 'B': return 9 + number;
            case 'P': return 18 + number;
            default: break;
        }
    }
    return -1;
}

bool IsPokerRankFirst(int a, int b) {
    int rank_a = a % 13;
    int rank_b = b % 13;
    if (rank_a != rank_b) return rank_a < rank_b;
    return a / 13 < b / 13;
}

// 5 张牌牌型；key 越大牌越好。0=高牌,1=一对,2=两对,3=三条,4=顺子,
// 5=同花,6=葫芦,7=四条,8=同花顺。
std::array<int, 6> EvalPoker5(const std::array<int, 5>& cards) {
    int counts[13] = {0};
    int suits[4] = {0};
    for (int card : cards) {
        counts[card % 13]++;
        suits[card / 13]++;
    }
    bool flush = false;
    for (int suit = 0; suit < 4; ++suit) {
        if (suits[suit] == 5) flush = true;
    }

    std::vector<int> unique;
    for (int rank = 0; rank < 13; ++rank) {
        if (counts[rank] > 0) unique.push_back(rank);
    }
    bool straight = false;
    int straight_high = -1;
    if (unique.size() == 5) {
        if (unique[4] - unique[0] == 4) {
            straight = true;
            straight_high = unique[4];
        } else if (unique[0] == 0 && unique[1] == 1 && unique[2] == 2 &&
                   unique[3] == 3 && unique[4] == 12) {
            straight = true;
            straight_high = 3;  // A-2-3-4-5，5 为最大
        }
    }

    std::vector<std::pair<int, int>> groups;  // (数量, 点数)
    for (int rank = 0; rank < 13; ++rank) {
        if (counts[rank] > 0) groups.push_back({counts[rank], rank});
    }
    std::sort(groups.begin(), groups.end(), [](const auto& a, const auto& b) {
        if (a.first != b.first) return a.first > b.first;
        return a.second > b.second;
    });

    int category = 0;
    if (groups[0].first == 5) category = 9;
    else if (straight && flush) category = 8;
    else if (groups[0].first == 4) category = 7;
    else if (groups[0].first == 3 && groups.size() > 1 && groups[1].first == 2) category = 6;
    else if (flush) category = 5;
    else if (straight) category = 4;
    else if (groups[0].first == 3) category = 3;
    else if (groups[0].first == 2 && groups.size() > 1 && groups[1].first == 2) category = 2;
    else if (groups[0].first == 2) category = 1;

    std::array<int, 6> key{};  // key[0]=牌型，key[1..] 为比较点数
    key[0] = category;
    if (category == 4 || category == 8) {
        key[1] = straight_high;
        return key;
    }
    if (category == 0 || category == 5) {
        for (int i = 0; i < 5; ++i) key[1 + i] = unique[4 - i];
        return key;
    }
    int pos = 1;
    for (const auto& group : groups) {
        for (int i = 0; i < group.first && pos < 6; ++i) {
            key[pos++] = group.second;
        }
    }
    return key;
}

std::array<int, 6> BestPokerEval5(const std::vector<int>& hand) {
    std::array<int, 6> best{};
    bool has = false;
    std::vector<int> base;
    std::vector<int> jokers;
    for (int card : hand) {
        if (card >= 52) jokers.push_back(card);
        else base.push_back(card);
    }
    auto consider = [&](const std::array<int, 5>& cards) {
        auto eval = EvalPoker5(cards);
        if (!has || eval > best) {
            best = eval;
            has = true;
        }
    };
    if (jokers.empty()) {
        if (base.size() != 5) return best;
        consider({base[0], base[1], base[2], base[3], base[4]});
        return best;
    }
    if (jokers.size() == 1) {
        for (int card = 0; card < 52; ++card) {
            consider({base[0], base[1], base[2], base[3], card});
        }
        return best;
    }
    if (jokers.size() == 2) {
        for (int c1 = 0; c1 < 52; ++c1) {
            for (int c2 = 0; c2 < 52; ++c2) {
                consider({base[0], base[1], base[2], c1, c2});
            }
        }
    }
    return best;
}

std::array<int, 6> BestPokerEvalFromHand(const std::vector<int>& hand) {
    std::array<int, 6> best{};
    bool has = false;
    if (hand.size() < 5) return best;
    if (hand.size() == 5) return BestPokerEval5(hand);
    for (size_t skip = 0; skip < hand.size(); ++skip) {
        std::vector<int> five;
        for (size_t i = 0; i < hand.size(); ++i) {
            if (i != skip) five.push_back(hand[i]);
        }
        if (five.size() != 5) continue;
        auto eval = BestPokerEval5(five);
        if (!has || eval > best) {
            best = eval;
            has = true;
        }
    }
    return best;
}

// 标准型和牌向听：4 个面子 + 1 个雀头。exposed 是已经吃/碰的面子数。
int ShantenFromCounts(int counts[kMahjongKinds], int exposed) {
    int best = 8;
    std::function<void(int, int, int)> dfs = [&](int pos, int melds, int partials) {
        if (exposed + melds > 4) {
            return;
        }
        while (pos < kMahjongKinds && counts[pos] == 0) {
            ++pos;
        }
        if (pos >= kMahjongKinds) {
            int m = std::min(4, exposed + melds);
            int t = std::min(partials, 4 - m);
            int shanten = 8 - 2 * m - t;
            if (shanten < best) {
                best = shanten;
            }
            return;
        }

        // 当作孤张跳过。
        counts[pos]--;
        dfs(pos, melds, partials);
        counts[pos]++;

        // 刻子。
        if (counts[pos] >= 3) {
            counts[pos] -= 3;
            dfs(pos, melds + 1, partials);
            counts[pos] += 3;
        }

        // 顺子。
        if (pos < 27 && pos % 9 <= 6 && counts[pos + 1] > 0 && counts[pos + 2] > 0) {
            counts[pos]--;
            counts[pos + 1]--;
            counts[pos + 2]--;
            dfs(pos, melds + 1, partials);
            counts[pos]++;
            counts[pos + 1]++;
            counts[pos + 2]++;
        }

        // 对子/搭子。
        if (counts[pos] >= 2) {
            counts[pos] -= 2;
            dfs(pos, melds, partials + 1);
            counts[pos] += 2;
        }
        if (pos < 27 && pos % 9 <= 7 && counts[pos + 1] > 0) {
            counts[pos]--;
            counts[pos + 1]--;
            dfs(pos, melds, partials + 1);
            counts[pos]++;
            counts[pos + 1]++;
        }
        if (pos < 27 && pos % 9 <= 6 && counts[pos + 2] > 0) {
            counts[pos]--;
            counts[pos + 2]--;
            dfs(pos, melds, partials + 1);
            counts[pos]++;
            counts[pos + 2]++;
        }
    };
    dfs(0, 0, 0);
    return std::max(0, std::min(8, best));
}

bool FindChiTiles(const std::vector<int>& hand, int tile, std::array<int, 3>* out) {
    if (tile < 0 || tile >= 27) return false;
    int suit = tile / 9;
    int rank = tile % 9;
    for (int start = rank - 2; start <= rank; ++start) {
        if (start < 0 || start + 2 > 8) continue;
        bool ok = true;
        for (int k = 0; k < 3; ++k) {
            int t = suit * 9 + start + k;
            if (t == tile) continue;  // 这张来自弃牌，不需要在手里
            if (std::count(hand.begin(), hand.end(), t) < 1) {
                ok = false;
                break;
            }
        }
        if (ok) {
            (*out) = {suit * 9 + start, suit * 9 + start + 1, suit * 9 + start + 2};
            return true;
        }
    }
    return false;
}

// 递归把 counts 拆成 need 个面子；用于标准型胡牌判断。
void CountHand(const std::vector<int>& hand, int counts[kMahjongKinds]);

bool TakeMelds(int counts[kMahjongKinds], int need) {
    if (need == 0) {
        for (int i = 0; i < kMahjongKinds; ++i) {
            if (counts[i] != 0) return false;
        }
        return true;
    }
    int pos = 0;
    while (pos < kMahjongKinds && counts[pos] == 0) ++pos;
    if (pos >= kMahjongKinds) return false;
    if (counts[pos] >= 3) {
        counts[pos] -= 3;
        if (TakeMelds(counts, need - 1)) {
            counts[pos] += 3;
            return true;
        }
        counts[pos] += 3;
    }
    if (pos < 27 && pos % 9 <= 6 && counts[pos + 1] > 0 && counts[pos + 2] > 0) {
        counts[pos]--;
        counts[pos + 1]--;
        counts[pos + 2]--;
        if (TakeMelds(counts, need - 1)) {
            counts[pos]++;
            counts[pos + 1]++;
            counts[pos + 2]++;
            return true;
        }
        counts[pos]++;
        counts[pos + 1]++;
        counts[pos + 2]++;
    }
    return false;
}

bool CanWinHand(const std::vector<int>& hand, int exposed) {
    if (exposed < 0 || exposed > 4) return false;
    int need = 4 - exposed;
    if (static_cast<int>(hand.size()) != need * 3 + 2) return false;
    int counts[kMahjongKinds];
    CountHand(hand, counts);
    for (int pair = 0; pair < kMahjongKinds; ++pair) {
        if (counts[pair] < 2) continue;
        counts[pair] -= 2;
        if (TakeMelds(counts, need)) {
            counts[pair] += 2;
            return true;
        }
        counts[pair] += 2;
    }
    // 七对：只在门清时判断。
    if (exposed == 0 && static_cast<int>(hand.size()) == 14) {
        int pairs = 0;
        for (int i = 0; i < kMahjongKinds; ++i) {
            if (counts[i] % 2 != 0) return false;
            if (counts[i] == 2) pairs++;
        }
        if (pairs == 7) return true;
    }
    return false;
}


void CountHand(const std::vector<int>& hand, int counts[kMahjongKinds]) {
    for (int i = 0; i < kMahjongKinds; ++i) counts[i] = 0;
    for (int tile : hand) {
        if (tile >= 0 && tile < kMahjongKinds) counts[tile]++;
    }
}

// 在手牌（3n+1 张）上逐张试补，返回所有能成胡的牌。
// “等摸牌”阶段用它算听牌，而不是去给一个打牌建议。
void CollectWaits(const std::vector<int>& hand, int exposed, std::vector<int>* waits) {
    if (waits == nullptr) return;
    waits->clear();
    for (int t = 0; t < kMahjongKinds; ++t) {
        std::vector<int> probe = hand;
        probe.push_back(t);
        if (CanWinHand(probe, exposed)) waits->push_back(t);
    }
}

int IsolationScore(const std::vector<int>& hand, int skip, int tile) {
    int same = 0;
    int neighbor = 0;
    int gap = 0;
    for (int i = 0; i < static_cast<int>(hand.size()); ++i) {
        if (i == skip) continue;
        int other = hand[i];
        if (other == tile) {
            same++;
        } else if (tile < 27 && other < 27 && tile / 9 == other / 9) {
            int distance = std::abs((tile % 9) - (other % 9));
            if (distance == 1) neighbor++;
            if (distance == 2) gap++;
        }
    }
    return same * 6 + neighbor * 3 + gap;
}

int BestMahjongDiscard(const std::vector<int>& hand, int exposed, int* shanten_out) {
    if (hand.empty()) return -1;
    int best = 0;
    int best_shanten = 99;
    int best_isolation = 999;
    for (int i = 0; i < static_cast<int>(hand.size()); ++i) {
        std::vector<int> remain = hand;
        remain.erase(remain.begin() + i);
        int counts[kMahjongKinds];
        CountHand(remain, counts);
        int shanten = ShantenFromCounts(counts, exposed);
        int isolation = IsolationScore(hand, i, hand[i]);
        if (shanten < best_shanten ||
            (shanten == best_shanten && isolation < best_isolation)) {
            best = i;
            best_shanten = shanten;
            best_isolation = isolation;
        }
    }
    if (shanten_out != nullptr) *shanten_out = best_shanten;
    return best;
}

int PokerKeepScore(const std::vector<int>& cards) {
    int ranks[13] = {0};
    int suits[4] = {0};
    for (int card : cards) {
        ranks[card % 13]++;
        suits[card / 13]++;
    }
    int pairs = 0;
    int trips = 0;
    int quads = 0;
    for (int count : ranks) {
        if (count == 2) pairs++;
        if (count == 3) trips++;
        if (count >= 4) quads++;
    }
    int max_suit = *std::max_element(suits, suits + 4);
    int score = pairs * 16 + trips * 36 + quads * 70;
    if (max_suit >= 5) score += 50;
    else if (max_suit == 4) score += 14;

    int straight = 0;
    for (int start = 0; start <= 8; ++start) {
        int run = 0;
        for (int i = start; i < 13 && ranks[i] > 0; ++i) run++;
        straight = std::max(straight, run);
    }
    if (straight >= 5) score += 40;
    else if (straight == 4) score += 10;

    int high = 0;
    for (int card : cards) high += card % 13;
    return score * 2 + high;
}

int BestPokerDiscard(const std::vector<int>& hand, int* reason_out) {
    if (hand.empty()) return -1;
    int best = 0;
    int best_keep = -1;
    for (int i = 0; i < static_cast<int>(hand.size()); ++i) {
        std::vector<int> remain = hand;
        remain.erase(remain.begin() + i);
        int keep = PokerKeepScore(remain);
        if (keep > best_keep) {
            best_keep = keep;
            best = i;
        }
    }
    if (reason_out != nullptr) *reason_out = best_keep;
    return best;
}

}  // namespace

LocalGame& LocalGame::Instance() {
    static LocalGame game;
    return game;
}

const char* LocalGame::TypeName(GameType type) {
    return type == GameType::kPoker ? "扑克" : "麻将";
}

const char* LocalGame::SeatName(int seat) {
    if (seat < 0 || seat > 3) {
        return "未知";
    }
    return kSeatNames[seat];
}

// 扑克牌名对外入口（TileName 在匿名命名空间里，别的编译单元拿不到）。
std::string LocalGame::CardName(int card) {
    return TileName(card, true);
}

void LocalGame::Start(GameType type, int my_seat, bool demo) {
    std::lock_guard<std::mutex> lock(mutex_);
    StartLocked(type, my_seat, demo);
}

void LocalGame::StartLocked(GameType type, int my_seat, bool demo) {
    type_ = type;
    my_seat_ = std::max(0, std::min(3, my_seat));
    demo_ = demo;
    if (type_ == GameType::kPoker) {
        StartPokerMatchLocked(my_seat_);
        return;
    }
    poker_ = PokerState{};
    active_ = true;
    finished_ = false;
    waiting_for_discard_ = false;
    last_claimed_ = false;
    awaiting_claim_ = false;
    claim_can_chi_ = false;
    claim_can_peng_ = false;
    claim_can_hu_ = false;
    claim_from_ = -1;
    claim_tile_ = -1;
    reporter_seat_ = -1;
    winner_ = -1;
    result_.clear();
    current_player_ = my_seat_;
    turn_ = 1;
    last_player_ = -1;
    last_tile_ = -1;
    wall_.clear();
    for (auto& hand : hands_) hand.clear();
    for (auto& discard : discards_) discard.clear();
    for (auto& meld : melds_) meld.clear();

    std::vector<int> deck;
    if (type_ == GameType::kMahjong) {
        for (int kind = 0; kind < kMahjongKinds; ++kind) {
            for (int copy = 0; copy < 4; ++copy) {
                deck.push_back(kind);
            }
        }
    } else {
        for (int card = 0; card < kPokerCards; ++card) {
            deck.push_back(card);
        }
    }

    std::mt19937 rng(esp_random());
    std::shuffle(deck.begin(), deck.end(), rng);

    int hand_size = type_ == GameType::kMahjong ? 13 : 5;
    for (int player = 0; player < 4; ++player) {
        // 真实牌桌：自己那手牌不随机发，等摄像头/语音读进来。
        // 否则开局就是一手假牌，之后每次比对都“14 张里 13 张不同”，永远对不上。
        if (type_ == GameType::kMahjong && !demo_ && player == my_seat_) {
            continue;
        }
        for (int i = 0; i < hand_size; ++i) {
            hands_[player].push_back(deck.back());
            deck.pop_back();
        }
        SortHandLocked(player);
    }
    wall_ = std::move(deck);
    ESP_LOGI(TAG, "started %s game, seat %s, wall %d", TypeName(type_),
             SeatName(my_seat_), static_cast<int>(wall_.size()));
    ValidateLocked();
}

void LocalGame::Stop() {
    std::lock_guard<std::mutex> lock(mutex_);
    active_ = false;
    finished_ = false;
    waiting_for_discard_ = false;
    awaiting_claim_ = false;
    reporter_seat_ = -1;
    winner_ = -1;
    result_.clear();
    poker_ = PokerState{};
    wall_.clear();
    for (auto& hand : hands_) hand.clear();
    for (auto& discard : discards_) discard.clear();
    for (auto& meld : melds_) meld.clear();
}

bool LocalGame::Tick() {
    std::lock_guard<std::mutex> lock(mutex_);
    return TickLocked();
}

bool LocalGame::DrawForMe() {
    std::lock_guard<std::mutex> lock(mutex_);
    if (type_ == GameType::kPoker) return false;
    if (!active_ || finished_ || demo_ || awaiting_claim_ || waiting_for_discard_ ||
        current_player_ != my_seat_) {
        return false;
    }
    if (!DrawForPlayerLocked(my_seat_)) {
        finished_ = true;
        result_ = "牌墙摸完，流局";
        return false;
    }
    waiting_for_discard_ = true;
    return true;
}

bool LocalGame::TickLocked() {
    if (!active_ || finished_) {
        return false;
    }
    if (type_ == GameType::kPoker) {
        return TickPokerLocked();
    }
    if (awaiting_claim_) {
        return false;  // 等玩家选择吃/碰/胡/过
    }
    // 真实牌桌（demo=false）：另外三家也由语音报牌驱动，引擎一个牌都不替他们摸打。
    // 以前这里会给 1~3 家自动出牌，导致真实牌局里摄像头看到的桌面和引擎完全对不上。
    if (!demo_) {
        return false;
    }

    int player = current_player_;
    if (player == my_seat_) {
        // 真实模式不在这里摸牌（没有虚拟摸牌），牌只由摄像头/语音进；
        // 演示/AI 陪玩模式在这里摸牌后停住。
        if (!demo_) return false;
    }
    if (!waiting_for_discard_) {
        if (wall_.empty()) {
            finished_ = true;
            result_ = "牌墙摸完，流局";
            ESP_LOGI(TAG, "game finished, wall empty");
            return true;
        }
        if (!DrawForPlayerLocked(player)) {
            finished_ = true;
            result_ = "牌墙摸完，流局";
            return true;
        }
        waiting_for_discard_ = true;
        if (CanWinLocked(player)) {
            if (player == my_seat_) {
                return true;  // 等玩家点“胡”或继续出牌
            }
            FinishWinLocked(player, hands_[player].back(), true);
            return true;
        }
        if (player == my_seat_) {
            ESP_LOGI(TAG, "demo stopped on my turn, waiting for touch discard");
            return true;
        }
    } else if (player == my_seat_) {
        return false;  // 等用户点手牌出牌或胡
    }

    int index = ChooseDiscardLocked(player);
    if (index < 0 || index >= static_cast<int>(hands_[player].size())) {
        index = static_cast<int>(hands_[player].size()) - 1;
    }
    int discarded = hands_[player][index];
    hands_[player].erase(hands_[player].begin() + index);
    waiting_for_discard_ = false;
    HandleDiscardLocked(player, discarded);
    return true;
}

bool LocalGame::DrawForPlayerLocked(int player) {
    if (wall_.empty()) return false;
    int tile = wall_.back();
    wall_.pop_back();
    hands_[player].push_back(tile);
    SortHandLocked(player);
    return true;
}

void LocalGame::HandleDiscardLocked(int player, int tile) {
    discards_[player].push_back(tile);
    last_tile_ = tile;
    last_player_ = player;
    last_claimed_ = false;
    waiting_for_discard_ = false;

    if (type_ == GameType::kMahjong && TryResolveClaimsLocked(player, tile)) {
        return;
    }
    current_player_ = (player + 1) % 4;
    if (current_player_ == my_seat_) {
        turn_++;
    }
}

void LocalGame::AdvanceAfterDiscardLocked(int player) {
    HandleDiscardLocked(player, last_tile_);
}

void LocalGame::StartPokerMatchLocked(int my_seat) {
    poker_ = PokerState{};
    poker_.active = true;
    poker_.my_seat = std::max(0, std::min(3, my_seat));
    poker_.opp_seat = (poker_.my_seat + 2) % 4;
    poker_.round = 1;
    poker_.scores[0] = 0;
    poker_.scores[1] = 0;
    active_ = true;
    finished_ = false;
    waiting_for_discard_ = false;
    awaiting_claim_ = false;
    winner_ = -1;
    result_.clear();
    StartPokerRoundLocked();
}

void LocalGame::StartPokerRoundLocked() {
    poker_pending_draw_.clear();
    poker_.hands[0].clear();
    poker_.hands[1].clear();
    poker_.wall.clear();
    poker_.discards.clear();
    poker_.discard_by.clear();
    poker_.current = 0;  // 每轮本家先手
    poker_.cabo_by = -1;
    poker_.awaiting_draw = true;
    poker_.awaiting_discard = false;
    poker_.round_over = false;
    poker_.match_over = false;
    poker_.opp_known = demo_;          // 陪玩模式下对家手牌由引擎掌握
    poker_.awaiting_opp_hand = false;
    poker_.winner = -1;
    poker_.result.clear();

    std::vector<int> deck;
    for (int card = 0; card < kPokerCards; ++card) deck.push_back(card);
    std::mt19937 rng(esp_random());
    std::shuffle(deck.begin(), deck.end(), rng);
    for (int i = 0; i < 5; ++i) {
        poker_.hands[0].push_back(deck.back());
        deck.pop_back();
        poker_.hands[1].push_back(deck.back());
        deck.pop_back();
    }
    std::sort(poker_.hands[0].begin(), poker_.hands[0].end(), IsPokerRankFirst);
    std::sort(poker_.hands[1].begin(), poker_.hands[1].end(), IsPokerRankFirst);
    poker_.wall = std::move(deck);
    active_ = true;
    finished_ = false;
    ESP_LOGI(TAG, "poker round %d started, wall %d, score %d:%d",
             poker_.round, static_cast<int>(poker_.wall.size()),
             poker_.scores[0], poker_.scores[1]);
}

bool LocalGame::TickPokerLocked() {
    if (!poker_.active || poker_.round_over || poker_.match_over) return false;
    if (!poker_.awaiting_draw && !poker_.awaiting_discard) return false;
    if (poker_.awaiting_draw && poker_.wall.empty()) {
        PokerShowdownLocked();
        return true;
    }
    if (poker_.current == 0) return false;  // 本家操作，等按钮
    // 真实牌桌：对家也由语音驱动，不替它摸打
    if (!demo_) return false;

    if (poker_.awaiting_draw) {
        if (poker_.wall.empty()) {
            PokerShowdownLocked();
            return true;
        }
        if (poker_.cabo_by < 0 && PokerShouldCaboLocked(poker_.current)) {
            std::string error;
            return CaboPokerLocked(&error);
        }
        bool take = BestPokerDrawChoiceLocked(poker_.current) == 1;
        std::string error;
        if (!DrawPokerLocked(take, &error)) {
            PokerShowdownLocked();
            return true;
        }
    }
    if (poker_.awaiting_discard) {
        int index = ChoosePokerDiscardLocked(poker_.current);
        std::string error;
        if (!DiscardPokerLocked(index, &error)) {
            return false;
        }
    }
    return true;
}

bool LocalGame::DrawPokerLocked(bool take_discard, std::string* error) {
    if (!poker_.active || poker_.round_over || poker_.match_over) {
        if (error) *error = "牌局已结束";
        return false;
    }
    if (!poker_.awaiting_draw) {
        if (error) *error = "现在不能抽牌";
        return false;
    }
    int card = -1;
    if (take_discard) {
        if (poker_.discards.empty()) {
            if (error) *error = "弃牌堆是空的";
            return false;
        }
        card = poker_.discards.back();
        poker_.discards.pop_back();
        if (!poker_.discard_by.empty()) poker_.discard_by.pop_back();
    } else {
        if (poker_.wall.empty()) {
            if (error) *error = "抽牌堆已经空了";
            return false;
        }
        card = poker_.wall.back();
        poker_.wall.pop_back();
    }
    poker_.hands[poker_.current].push_back(card);
    std::sort(poker_.hands[poker_.current].begin(), poker_.hands[poker_.current].end(),
              IsPokerRankFirst);
    poker_.awaiting_draw = false;
    poker_.awaiting_discard = true;
    return true;
}

bool LocalGame::DiscardPokerLocked(int index, std::string* error) {
    if (!poker_.active || poker_.round_over || poker_.match_over) {
        if (error) *error = "牌局已结束";
        return false;
    }
    if (!poker_.awaiting_discard) {
        if (error) *error = "请先摸一张牌（点“读牌”或说“我摸到X”），摸完再打";
        return false;
    }
    auto& hand = poker_.hands[poker_.current];
    if (index < 0 || index >= static_cast<int>(hand.size())) {
        if (error) *error = "手牌下标无效";
        return false;
    }
    int card = hand[index];
    hand.erase(hand.begin() + index);
    poker_.discards.push_back(card);
    poker_.awaiting_discard = false;
    poker_.awaiting_draw = true;

    if (poker_.cabo_by >= 0) {
        PokerShowdownLocked();
    } else if (poker_.wall.empty()) {
        PokerShowdownLocked();
    } else {
        poker_.current = 1 - poker_.current;
    }
    return true;
}

bool LocalGame::CaboPokerLocked(std::string* error) {
    if (!poker_.active || poker_.round_over || poker_.match_over) {
        if (error) *error = "牌局已结束";
        return false;
    }
    if (!poker_.awaiting_draw || poker_.cabo_by >= 0) {
        if (error) *error = "现在不能喊 Cabo";
        return false;
    }
    int caller = poker_.current;
    poker_.cabo_by = caller;
    poker_.current = 1 - caller;  // 对手获得最后一个回合
    poker_.awaiting_draw = true;
    poker_.awaiting_discard = false;
    poker_.result = caller == 0 ? "你喊了 Cabo，对手最后一回合" : "对手喊了 Cabo，你最后一回合";
    ESP_LOGI(TAG, "poker cabo by %d", caller);
    return true;
}

// 真实对局：对家摸牌（盲摸或拿弃牌堆顶）。只动对家手牌与牌墙/弃牌堆。
bool LocalGame::PokerOppDraw(bool take_discard, std::string* error) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!poker_.active || poker_.round_over || poker_.match_over) {
        if (error) *error = "牌局已结束";
        return false;
    }
    if (poker_.current != 1) {
        if (error) *error = "现在不是对家的回合";
        return false;
    }
    if (!poker_.awaiting_draw) {
        if (error) *error = "对家已经摸过了，请报他打的牌";
        return false;
    }
    int card = -1;
    if (take_discard) {
        if (poker_.discards.empty()) {
            if (error) *error = "弃牌堆是空的";
            return false;
        }
        card = poker_.discards.back();
        poker_.discards.pop_back();
        if (!poker_.discard_by.empty()) poker_.discard_by.pop_back();
    } else {
        if (poker_.wall.empty()) {
            if (error) *error = "抽牌堆已经空了";
            return false;
        }
        card = poker_.wall.back();
        poker_.wall.pop_back();
    }
    poker_.hands[1].push_back(card);
    std::sort(poker_.hands[1].begin(), poker_.hands[1].end(), IsPokerRankFirst);
    poker_.awaiting_draw = false;
    poker_.awaiting_discard = true;
    ESP_LOGI(TAG, "poker opp draw: %s", take_discard ? "take discard" : "blind");
    return true;
}

// 真实对局：对家喊 Cabo（不摸牌），进入我的最后一回合。
bool LocalGame::PokerOppCabo(std::string* error) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!poker_.active || poker_.round_over || poker_.match_over) {
        if (error) *error = "牌局已结束";
        return false;
    }
    if (poker_.cabo_by >= 0) {
        if (error) *error = "这一轮已经有人喊过 Cabo 了";
        return false;
    }
    if (poker_.current != 1) {
        // 真实牌桌以用户说的为准：他说“对家喊 Cabo”，那就是对家喊。
        // 不再因为回合指针/awaiting_draw 对不上就拒绝 —— 之前会把双方都卡死。
        ESP_LOGW(TAG, "poker opp cabo out of turn (cur=%d) -> re-anchor to opp",
                 poker_.current);
        poker_.current = 1;
    }
    poker_.cabo_by = 1;
    poker_.current = 0;
    poker_.awaiting_draw = true;
    poker_.awaiting_discard = false;
    poker_.result = "对手喊了 Cabo，你最后一回合";
    ESP_LOGI(TAG, "poker opp cabo");
    return true;
}

bool LocalGame::NextPokerRoundLocked(std::string* error) {
    if (!poker_.active || !poker_.round_over) {
        if (error) *error = "本轮还没有结束";
        return false;
    }
    if (poker_.match_over) {
        if (error) *error = "比赛已经结束";
        return false;
    }
    poker_.round++;
    StartPokerRoundLocked();
    return true;
}

void LocalGame::PokerShowdownLocked() {
    FinishPokerRoundLocked(poker_.cabo_by >= 0);
}

void LocalGame::FinishPokerRoundLocked(bool cabo) {
    // 真实牌局：对家暗牌不可见，先等用户报出 5 张再判胜负
    if (!demo_ && !poker_.opp_known) {
        poker_.awaiting_opp_hand = true;
        return;
    }
    auto a = BestPokerEvalFromHand(poker_.hands[0]);
    auto b = BestPokerEvalFromHand(poker_.hands[1]);
    int winner = -1;
    if (a > b) winner = 0;
    else if (b > a) winner = 1;
    poker_.winner = winner;

    int caller = poker_.cabo_by;
    std::string result;
    if (winner < 0) {
        result = "平局，本轮重发";
    } else if (cabo && caller >= 0) {
        if (winner == caller) {
            poker_.scores[winner] += 2;
            result = (winner == 0 ? "你" : "对手") + std::string(" Cabo 成功，+2");
        } else {
            poker_.scores[1 - caller] += 2;
            result = (caller == 0 ? "你" : "对手") + std::string(" Cabo 失败，") +
                     (winner == 0 ? "你" : "对手") + " +2";
        }
    } else {
        poker_.scores[winner] += 1;
        result = (winner == 0 ? "你" : "对手") + std::string(" 亮牌获胜，+1");
    }
    if (poker_.scores[0] >= 10 || poker_.scores[1] >= 10) {
        poker_.match_over = true;
        poker_.winner = poker_.scores[0] >= 10 ? 0 : 1;
        result += "；比赛结束，" + std::string(poker_.winner == 0 ? "你" : "对手") + "先到 10 分";
    }
    poker_.result = result;
    poker_.round_over = true;
    finished_ = true;
    result_ = result;
    ESP_LOGI(TAG, "poker showdown: %s (score %d:%d)", result.c_str(),
             poker_.scores[0], poker_.scores[1]);
}

int LocalGame::ChoosePokerDiscardLocked(int player) const {
    const auto& hand = poker_.hands[player];
    if (hand.size() <= 5) return 0;
    int best_index = 0;
    std::array<int, 6> best{};
    bool has = false;
    for (size_t i = 0; i < hand.size(); ++i) {
        std::vector<int> remain;
        for (size_t j = 0; j < hand.size(); ++j) {
            if (j != i) remain.push_back(hand[j]);
        }
        auto eval = BestPokerEvalFromHand(remain);
        if (!has || eval > best) {
            best = eval;
            best_index = static_cast<int>(i);
            has = true;
        }
    }
    return best_index;
}

int LocalGame::BestPokerDrawChoiceLocked(int player) const {
    if (poker_.discards.empty()) return 0;  // 盲抽
    auto current = BestPokerEvalFromHand(poker_.hands[player]);
    auto with_discard = poker_.hands[player];
    with_discard.push_back(poker_.discards.back());
    auto improved = BestPokerEvalFromHand(with_discard);
    return improved > current ? 1 : 0;
}

bool LocalGame::PokerShouldCaboLocked(int player) const {
    auto eval = BestPokerEvalFromHand(poker_.hands[player]);
    return eval[0] >= 3;  // 三条及以上就喊 Cabo；让 AI 有明确决策
}

int LocalGame::PokerHandScoreLocked(int player) const {
    auto eval = BestPokerEvalFromHand(poker_.hands[player]);
    return eval[0] * 100 + eval[1];
}

GameView LocalGame::ViewPokerLocked(int seat) const {
    GameView view;
    view.active = active_;
    view.finished = poker_.round_over;
    view.type = GameType::kPoker;
    view.poker = true;
    view.demo = demo_;
    view.my_seat = 0;
    view.current_player = poker_.current;
    view.wall_remaining = static_cast<int>(poker_.wall.size());
    view.turn = poker_.round;
    view.my_turn = poker_.current == 0;
    view.awaiting_discard = poker_.awaiting_discard;
    view.can_discard = poker_.current == 0 && poker_.awaiting_discard && !poker_.round_over;
    view.poker_can_draw = poker_.current == 0 && poker_.awaiting_draw &&
                          !poker_.round_over && !poker_.match_over && !poker_.wall.empty();
    view.poker_can_take = poker_.current == 0 && poker_.awaiting_draw &&
                          !poker_.round_over && !poker_.match_over && !poker_.discards.empty();
    // 不再要求 awaiting_draw：漏报一步时按钮会直接消失，人以为“喊不了 Cabo”。
    // 现在只要轮到我就给按钮，真不合法（比如刚摸完牌）点了会明确说原因。
    view.poker_can_cabo = poker_.current == 0 &&
                          !poker_.round_over && !poker_.match_over && poker_.cabo_by < 0;
    view.poker_round_over = poker_.round_over;
    view.poker_match_over = poker_.match_over;
    view.poker_waiting_opp_hand = poker_.awaiting_opp_hand;
    view.poker_score_me = poker_.scores[0];
    view.poker_score_opp = poker_.scores[1];
    view.poker_round = poker_.round;
    view.poker_result = poker_.result;
    view.winner = poker_.winner;
    view.result = poker_.result;
    view.current_name = poker_.current == 0 ? "你" : "对手";
    if (!poker_.discards.empty()) {
        view.last_discard = TileName(poker_.discards.back(), true);
        view.last_discard_player = -1;
    }
    view.players[0].name = "你";
    view.players[1].name = "对手";
    for (int p = 0; p < 2; ++p) {
        view.players[p].hand_count = static_cast<int>(poker_.hands[p].size());
        for (int card : poker_.hands[p]) {
            view.players[p].hand.push_back(TileName(card, true));
        }
    }
    // 弃牌堆是按人分两栏显示的：之前 ViewPokerLocked 根本没填 players[].discards，
    // 所以扑克界面上“我打出的牌”永远不显示（用户看到的就是弃牌堆空着）。
    for (size_t i = 0; i < poker_.discards.size(); ++i) {
        const int who = (i < poker_.discard_by.size()) ? poker_.discard_by[i] : 0;
        view.players[who == 1 ? 1 : 0].discards.push_back(TileName(poker_.discards[i], true));
    }
    view.my_hand = view.players[0].hand;
    if (seat >= 0 && seat < 4) {
        view.my_turn = seat == 0;
    }
    return view;
}

AdviceView LocalGame::AdvicePokerLocked(int seat) const {
    AdviceView advice;
    static const char* names[] = {"高牌", "一对", "两对", "三条", "顺子",
                                  "同花", "葫芦", "四条", "同花顺", "五条"};
    if (poker_.hands[0].empty()) {
        advice.action = "等待发牌";
        return advice;
    }
    if (poker_.awaiting_opp_hand) {
        advice.action = "亮牌：等待双方手牌";
        advice.reason = "请报双方各 5 张，机器比较后播报结果";
        return advice;
    }
    if (poker_.current != 0 && !poker_.round_over) {
        advice.action = "等待对手";
        advice.reason = poker_.cabo_by >= 0 ? "Cabo 后的最后一回合" : "对手正在抽牌/弃牌";
        return advice;
    }
    if (poker_.round_over) {
        advice.action = "本轮结束";
        advice.reason = poker_.result;
        return advice;
    }

    auto current_eval = BestPokerEvalFromHand(poker_.hands[0]);
    std::string current_name = (current_eval[0] >= 0 && current_eval[0] < 10)
                                   ? names[current_eval[0]]
                                   : "未知";
    if (poker_.current == 0 && poker_.awaiting_draw) {
        bool take_discard = false;
        int after_take_cat = -1;
        if (!poker_.discards.empty()) {
            auto with_top = poker_.hands[0];
            with_top.push_back(poker_.discards.back());
            after_take_cat = BestPokerEvalFromHand(with_top)[0];
            take_discard = after_take_cat > current_eval[0] ||
                           (after_take_cat == current_eval[0] &&
                            BestPokerEvalFromHand(with_top) > current_eval);
        }
        if (take_discard) {
            advice.action = "建议拿弃牌堆的 " + TileName(poker_.discards.back(), true);
            advice.reason = "拿这张能直接提升牌型；拿完再打掉最差的一张。";
        } else {
            advice.action = "建议盲摸";
            advice.reason = "弃牌堆顶不能提升当前牌型，盲摸保留更多成牌可能。";
        }
        advice.meta = "当前牌型：" + current_name + " · 牌墙 " +
                      std::to_string(poker_.wall.size()) + " 张 · 对手 " +
                      std::to_string(poker_.hands[1].size()) + " 张";
        if (poker_.cabo_by < 0 &&
            (current_eval[0] >= 3 ||
             (current_eval[0] == 2 && current_eval[1] >= 10))) {
            advice.reason += " 牌型已经较强，可以喊 Cabo 逼对手最后一回合后亮牌。";
        }
        return advice;
    }

    int index = ChoosePokerDiscardLocked(0);
    const auto& hand = poker_.hands[0];
    if (index >= 0 && index < static_cast<int>(hand.size())) {
        advice.action = "建议打 " + TileName(hand[index], true);
        advice.discard_index = index;
        int after_cat = BestPokerEvalFromHand(
                            [&]() {
                                std::vector<int> remain = hand;
                                remain.erase(remain.begin() + index);
                                return remain;
                            }())[0];
        advice.reason = "保留成牌潜力最大的 5 张；打掉这张后牌型为" +
                        std::string(after_cat >= 0 && after_cat < 10 ? names[after_cat] : "未知") +
                        "。";
    }
    advice.meta = std::string("当前牌型：") + current_name + " · 牌墙 " +
                  std::to_string(poker_.wall.size()) + " 张 · 对手 " +
                  std::to_string(poker_.hands[1].size()) + " 张";
    if (poker_.current == 0 && poker_.awaiting_draw && poker_.cabo_by < 0) {
        advice.reason += "；牌型足够强时可以喊 Cabo。";
    }
    return advice;
}

bool LocalGame::active() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return active_;
}

GameType LocalGame::type() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return type_;
}

int LocalGame::my_seat() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return my_seat_;
}

bool LocalGame::demo() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return demo_;
}

int LocalGame::TargetHandSizeLocked(int player) const {
    if (type_ == GameType::kPoker) return 5;
    return 13 - 3 * static_cast<int>(melds_[player].size());
}

void LocalGame::SortHandLocked(int player) {
    auto& hand = hands_[player];
    if (type_ == GameType::kPoker) {
        std::sort(hand.begin(), hand.end(), IsPokerRankFirst);
    } else {
        std::sort(hand.begin(), hand.end());
    }
}

bool LocalGame::SortHand(int player) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (player < 0 || player > 3) return false;
    SortHandLocked(player);
    return true;
}

bool LocalGame::SortMyHand() {
    std::lock_guard<std::mutex> lock(mutex_);
    SortHandLocked(my_seat_);
    return true;
}

int LocalGame::ChooseDiscardLocked(int player) const {
    const auto& hand = hands_[player];
    if (hand.empty()) return -1;
    if (type_ == GameType::kPoker) {
        return BestPokerDiscard(hand, nullptr);
    }
    return BestMahjongDiscard(hand, static_cast<int>(melds_[player].size()), nullptr);
}

bool LocalGame::CanClaimLocked(int player, int kind, int tile) const {
    if (player < 0 || player > 3 || player == last_player_ || tile < 0) return false;
    if (type_ != GameType::kMahjong) return false;
    if (last_tile_ != tile || discards_[last_player_].empty()) return false;
    if (discards_[last_player_].back() != tile) return false;
    // 只有出牌人的下家（也就是我的上家）才能吃
    if (kind == 0 && player != (last_player_ + 1) % 4) return false;
    const auto& hand = hands_[player];
    if (kind == 1) {
        return std::count(hand.begin(), hand.end(), tile) >= 2;
    }
    if (kind == 2) {
        // 明杠：别人打出第四张，手里正好还有三张。
        return std::count(hand.begin(), hand.end(), tile) >= 3;
    }
    std::array<int, 3> chi{};
    return FindChiTiles(hand, tile, &chi);
}

bool LocalGame::Gang(int player, const std::string& raw, std::string* error, int discarder) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!active_ || type_ != GameType::kMahjong) {
        if (error) *error = "牌局没在进行（或不是麻将）";
        return false;
    }
    const int tile = ParseMahjongTile(raw);
    if (tile < 0) {
        if (error) *error = "不认识的牌：" + raw;
        return false;
    }
    return GangLocked(player, tile, discarder, error);
}

// 杠的统一实现（调用方已持锁）。三种情况：
//   明杠：别人打出第四张（discarder 有效，手里 3 张）
//   补杠：之前碰过，现在又摸到一张（副露里有这个碰，手里 1 张）
//   暗杠：自己摸齐四张（discarder=-1，手里 4 张）
bool LocalGame::GangLocked(int player, int tile, int discarder, std::string* error) {
    if (!active_ || type_ != GameType::kMahjong) {
        if (error) *error = "牌局没在进行（或不是麻将）";
        return false;
    }
    if (player < 0 || player > 3 || tile < 0) {
        if (error) *error = "杠不了：座位或牌名无效";
        return false;
    }
    auto& hand = hands_[player];
    auto count_in = [&hand](int t) {
        return static_cast<int>(std::count(hand.begin(), hand.end(), t));
    };

    int d = discarder;
    if (d < 0 && !discards_[last_player_].empty() &&
        discards_[last_player_].back() == tile && !last_claimed_) {
        d = last_player_;   // 最近一张弃牌正好是它 -> 明杠
    }

    // 补杠：副露里已经有一个这个牌的碰，手里又摸到一张
    int peng_idx = -1;
    if (d < 0 && count_in(tile) == 1) {
        for (int i = 0; i < static_cast<int>(melds_[player].size()); ++i) {
            const Meld& m = melds_[player][i];
            if (!m.is_gang && m.kind == 1 && m.tiles[0] == tile) {
                peng_idx = i;
                break;
            }
        }
    }

    int need = 4;                 // 暗杠
    if (d >= 0) {
        need = 3;                 // 明杠
    } else if (peng_idx >= 0) {
        need = 1;                 // 补杠
    }

    const int have = count_in(tile);
    if (have < need) {
        if (error) {
            *error = std::string("杠不了：手里只有 ") + std::to_string(have) + " 张 " +
                     TileName(tile, false);
        }
        return false;
    }
    if (d >= 0) {
        auto& src = discards_[d];
        if (src.empty() || src.back() != tile) {
            if (error) *error = "杠不了：最近一张弃牌不是 " + TileName(tile, false);
            return false;
        }
        src.pop_back();
    }
    for (int i = 0; i < need; ++i) {
        auto it = std::find(hand.begin(), hand.end(), tile);
        if (it != hand.end()) hand.erase(it);
    }
    // 补杠时把原来的“碰”换成“杠”，不然会同时挂着碰和杠两组副露
    if (peng_idx >= 0) {
        melds_[player].erase(melds_[player].begin() + peng_idx);
    }
    Meld meld;
    meld.kind = 2;
    meld.is_gang = true;
    meld.tiles = {tile, tile, tile};
    melds_[player].push_back(meld);
    DrawForPlayerLocked(player);   // 杠后补摸一张
    SortHandLocked(player);
    current_player_ = player;
    waiting_for_discard_ = true;
    last_claimed_ = true;
    // 杠完必须把吃碰窗口关掉，否则界面会一直挂着“可以碰 X”
    awaiting_claim_ = false;
    claim_can_chi_ = claim_can_peng_ = claim_can_hu_ = false;
    claim_from_ = -1;
    claim_tile_ = -1;
    pending_tile_ = false;
    ESP_LOGI(TAG, "gang seat %d tile %s (need=%d peng=%d)", player,
             TileName(tile, false).c_str(), need, peng_idx);
    return true;
}

bool LocalGame::ApplyClaimLocked(int player, int kind, int discarder, int tile) {
    auto& hand = hands_[player];
    auto& source = discards_[discarder];
    if (source.empty() || source.back() != tile) return false;

    std::array<int, 3> meld_tiles{};
    if (kind == 1) {
        int removed = 0;
        for (int i = 0; i < static_cast<int>(hand.size()) && removed < 2;) {
            if (hand[i] == tile) {
                hand.erase(hand.begin() + i);
                removed++;
            } else {
                i++;
            }
        }
        if (removed != 2) return false;
        meld_tiles = {tile, tile, tile};
    } else {
        std::array<int, 3> chi{};
        if (!FindChiTiles(hand, tile, &chi)) return false;
        for (int t : chi) {
            if (t == tile) continue;
            auto it = std::find(hand.begin(), hand.end(), t);
            if (it == hand.end()) return false;
            hand.erase(it);
        }
        meld_tiles = chi;
    }

    source.pop_back();
    melds_[player].push_back(Meld{kind, meld_tiles});
    last_player_ = player;
    last_tile_ = tile;
    last_claimed_ = true;
    current_player_ = player;
    waiting_for_discard_ = true;
    awaiting_claim_ = false;
    claim_can_chi_ = claim_can_peng_ = claim_can_hu_ = false;
    SortHandLocked(player);
    return true;
}

bool LocalGame::CanWinLocked(int player, int extra_tile) const {
    if (player < 0 || player > 3 || type_ != GameType::kMahjong) return false;
    std::vector<int> hand = hands_[player];
    if (extra_tile >= 0) hand.push_back(extra_tile);
    return CanWinHand(hand, static_cast<int>(melds_[player].size()));
}

bool LocalGame::CanHuOnDiscardLocked(int player, int tile) const {
    return CanWinLocked(player, tile);
}

int LocalGame::CountTileLocked(int tile) const {
    int count = 0;
    for (const auto& hand : hands_) {
        count += static_cast<int>(std::count(hand.begin(), hand.end(), tile));
    }
    for (const auto& pile : discards_) {
        count += static_cast<int>(std::count(pile.begin(), pile.end(), tile));
    }
    for (const auto& melds : melds_) {
        for (const auto& meld : melds) {
            count += static_cast<int>(std::count(meld.tiles.begin(), meld.tiles.end(), tile));
        }
    }
    count += static_cast<int>(std::count(wall_.begin(), wall_.end(), tile));
    return count;
}

int LocalGame::RemainingVisibleLocked(int tile) const {
    int max_copies = type_ == GameType::kPoker ? 1 : 4;
    int seen = 0;
    for (const auto& hand : hands_) {
        seen += static_cast<int>(std::count(hand.begin(), hand.end(), tile));
    }
    for (const auto& pile : discards_) {
        seen += static_cast<int>(std::count(pile.begin(), pile.end(), tile));
    }
    for (const auto& melds : melds_) {
        for (const auto& meld : melds) {
            seen += static_cast<int>(std::count(meld.tiles.begin(), meld.tiles.end(), tile));
        }
    }
    return std::max(0, max_copies - seen);
}

std::array<int, 34> LocalGame::TileCountsLocked() const {
    std::array<int, 34> counts{};
    for (const auto& hand : hands_) {
        for (int tile : hand) {
            if (tile >= 0 && tile < 34) counts[tile]++;
        }
    }
    for (const auto& pile : discards_) {
        for (int tile : pile) {
            if (tile >= 0 && tile < 34) counts[tile]++;
        }
    }
    for (const auto& melds : melds_) {
        for (const auto& meld : melds) {
            for (int tile : meld.tiles) {
                if (tile >= 0 && tile < 34) counts[tile]++;
            }
        }
    }
    for (int tile : wall_) {
        if (tile >= 0 && tile < 34) counts[tile]++;
    }
    return counts;
}

std::array<int, 34> LocalGame::PublicTileCountsLocked(int seat) const {
    std::array<int, 34> counts{};
    if (seat >= 0 && seat <= 3) {
        for (int tile : hands_[seat]) {
            if (tile >= 0 && tile < 34) counts[tile]++;
        }
    }
    for (const auto& pile : discards_) {
        for (int tile : pile) {
            if (tile >= 0 && tile < 34) counts[tile]++;
        }
    }
    for (const auto& melds : melds_) {
        for (const auto& meld : melds) {
            for (int tile : meld.tiles) {
                if (tile >= 0 && tile < 34) counts[tile]++;
            }
        }
    }
    return counts;
}

int LocalGame::DiscardDangerLocked(int seat, int tile, const std::array<int, 34>& counts) const {
    if (type_ != GameType::kMahjong || tile < 0 || tile >= kMahjongKinds) return 0;
    if (counts[tile] >= 4) return 0;  // 四张都已见，不可能再点炮。

    int risk = 0;
    for (int p = 0; p < 4; ++p) {
        if (p == seat) continue;
        bool discarded = std::find(discards_[p].begin(), discards_[p].end(), tile) !=
                         discards_[p].end();
        if (discarded) {
            risk -= 22;  // 该家已经打过，至少不是这张的现物。
            continue;
        }

        int pressure = 8;
        int same_suit = 0;
        int near = 0;
        for (int d : discards_[p]) {
            if (tile < 27 && d < 27 && d / 9 == tile / 9) {
                same_suit++;
                if (std::abs((d % 9) - (tile % 9)) <= 2) near++;
            }
        }
        if (same_suit >= 6) pressure -= 6;
        else if (same_suit >= 3) pressure -= 2;
        else if (same_suit == 0) pressure += 4;
        if (near >= 2) pressure += 7;

        for (const auto& meld : melds_[p]) {
            for (int m : meld.tiles) {
                if (m >= 0 && tile < 27 && m < 27 && m / 9 == tile / 9) {
                    pressure += 9;
                    break;
                }
            }
        }
        if (melds_[p].size() >= 2) pressure += 7;
        if (hands_[p].size() <= 7) pressure += 10;  // 对手接近听牌。
        if (tile >= 27) pressure += 4;              // 字牌更容易被单钓/对倒。
        if (counts[tile] >= 3) pressure -= 8;        // 剩余少，成刻/成对的概率低。
        risk += pressure;
    }
    if (risk < 0) risk = 0;
    if (risk > 100) risk = 100;
    return risk;
}

// 对手画像：从副露和弃牌推断每家可能在收哪一门、离听牌远近。
std::string LocalGame::OpponentProfileLocked(int seat) const {
    static const char* suits[3] = {"万", "条", "筒"};
    std::string out;
    for (int p = 0; p < 4; ++p) {
        if (p == seat) continue;
        int meld_suit[3] = {0, 0, 0};
        for (const auto& meld : melds_[p]) {
            for (int t : meld.tiles) {
                if (t >= 0 && t < 27) meld_suit[t / 9]++;
            }
        }
        int best_m = -1;
        for (int s = 0; s < 3; ++s) {
            if (meld_suit[s] >= 2 && (best_m < 0 || meld_suit[s] > meld_suit[best_m])) best_m = s;
        }
        if (best_m >= 0) {
            out += std::string(SeatName(p)) + "：副露集中在" + suits[best_m] +
                   "子，可能在收这一门；\n";
        }

        int disc_suit[3] = {0, 0, 0};
        int disc_n = 0;
        for (int d : discards_[p]) {
            if (d >= 0 && d < 27) {
                disc_suit[d / 9]++;
                disc_n++;
            }
        }
        if (disc_n >= 4) {
            int best_d = 0;
            for (int s = 1; s < 3; ++s) {
                if (disc_suit[s] > disc_suit[best_d]) best_d = s;
            }
            if (disc_suit[best_d] >= 3 && disc_suit[best_d] * 2 >= disc_n) {
                out += std::string(SeatName(p)) + "：弃牌多是" + suits[best_d] +
                       "子，那一门对他相对安全；\n";
            }
        }

        const bool near_win = melds_[p].size() >= 2 ||
                              (!hands_[p].empty() && hands_[p].size() <= 7);
        if (near_win) {
            out += std::string(SeatName(p)) + "，接近听牌，他的同色牌要小心；\n";
        }
    }
    if (out.empty()) out = "暂时看不出在做哪一门";
    return out;
}

// 手牌路线判断：哪门最多、对子几个、是否门清，决定走速度还是做大牌。
std::string LocalGame::HandShapeHintLocked(int seat) const {
    if (seat < 0 || seat >= 4 || hands_[seat].empty()) return "手牌还没读全，先读手牌。";
    static const char* suits[3] = {"万", "条", "筒"};
    int suit_cnt[3] = {0, 0, 0};
    int honor = 0;
    int counts[kMahjongKinds] = {0};
    for (int t : hands_[seat]) {
        if (t < 0 || t >= kMahjongKinds) continue;
        counts[t]++;
        if (t < 27) {
            suit_cnt[t / 9]++;
        } else {
            honor++;
        }
    }
    int best = 0;
    for (int s = 1; s < 3; ++s) {
        if (suit_cnt[s] > suit_cnt[best]) best = s;
    }
    const int best_n = suit_cnt[best];

    std::string hint;
    if (best_n >= 9) {
        hint += std::string("手牌偏向") + suits[best] + "，有清一色余地；";
    } else if (best_n >= 7 && honor > 0) {
        hint += std::string("手牌偏向") + suits[best] + "，有混一色余地；";
    }
    int pairs = 0;
    for (int t = 0; t < kMahjongKinds; ++t) {
        if (counts[t] >= 2) pairs++;
    }
    if (pairs >= 4) {
        hint += "对子 " + std::to_string(pairs) + " 个，碰碰胡/七对子可做；";
    }
    if (melds_[seat].empty()) {
        hint += "目前门清，平和与七对都还开着；";
    }
    if (best_n < 6 || hint.empty()) {
        hint += "牌型比较散，优先追速度，别为了大牌拖慢向听。";
    }
    return hint;
}

// 把危险度翻成人话：哪一家在提防什么，为什么这张危险/安全。
std::string LocalGame::DangerReasonLocked(int seat, int tile,
                                          const std::array<int, 34>& counts) const {
    if (tile < 0 || tile >= kMahjongKinds) return "对各家都还算安全";
    if (counts[tile] >= 4) return "四张都已见，绝对安全";
    static const char* suits[3] = {"万", "条", "筒"};
    std::string out;
    for (int p = 0; p < 4; ++p) {
        if (p == seat) continue;
        const char* who = SeatName(p);
        if (std::find(discards_[p].begin(), discards_[p].end(), tile) != discards_[p].end()) {
            out += std::string("这张对") + who + "来说是现物，安全；";
            continue;
        }
        bool meld_same = false;
        for (const auto& meld : melds_[p]) {
            for (int m : meld.tiles) {
                if (m >= 0 && tile < 27 && m < 27 && m / 9 == tile / 9) {
                    meld_same = true;
                    break;
                }
            }
            if (meld_same) break;
        }
        if (meld_same) {
            out += std::string(who) + "有" + suits[tile / 9] + "子副露；";
            continue;
        }
        if (tile < 27) {
            bool any_same = false;
            for (int d : discards_[p]) {
                if (d >= 0 && d < 27 && d / 9 == tile / 9) {
                    any_same = true;
                    break;
                }
            }
            if (!any_same) {
                out += std::string(who) + suits[tile / 9] + "子都没打过（生张）；";
            }
        } else {
            bool any_honor = false;
            for (int d : discards_[p]) {
                if (d >= 27) {
                    any_honor = true;
                    break;
                }
            }
            if (!any_honor) out += std::string(who) + "没打过这张字牌；";
        }
    }
    if (out.empty()) out = "对各家都还算安全";
    return out;
}

std::string LocalGame::TileCountsTextLocked(const std::array<int, 34>& counts) const {
    std::string text;
    for (int t = 0; t < kMahjongKinds; ++t) {
        if (!text.empty()) text += "，";
        text += TileName(t, false) + " " + std::to_string(counts[t]) + "/4";
    }
    return text;
}

bool LocalGame::ValidateLocked(std::string* error) const {
    int max_copies = type_ == GameType::kPoker ? 1 : 4;
    int kinds = type_ == GameType::kPoker ? kPokerCards : kMahjongKinds;
    for (int tile = 0; tile < kinds; ++tile) {
        int count = CountTileLocked(tile);
        if (count > max_copies) {
            if (error) {
                *error = "牌张数量异常：" + TileName(tile, type_ == GameType::kPoker) +
                         " 出现 " + std::to_string(count) + " 张。";
            }
            ESP_LOGE(TAG, "tile invariant broken: %s count=%d", TileName(tile, false).c_str(),
                     count);
            return false;
        }
    }
    return true;
}

// 记牌器（板端硬校验）
// 一局麻将每种牌实物只有 4 张。这里只统计“真实录入”的部分：
//   我的手牌 + 我的副露 + 我打出去的弃牌。
// 其他三家的手牌是引擎虚拟发的，和真实桌面无关，算进来会误判。
bool LocalGame::CheckPhysicalLocked(const std::vector<int>& hand, std::string* error) const {
    if (type_ != GameType::kMahjong) return true;
    int counts[kMahjongKinds] = {0};
    for (int t : hand) {
        if (t >= 0 && t < kMahjongKinds) counts[t]++;
    }
    for (const auto& meld : melds_[my_seat_]) {
        for (int t : meld.tiles) {
            if (t >= 0 && t < kMahjongKinds) counts[t]++;
        }
    }
    for (int t : discards_[my_seat_]) {
        if (t >= 0 && t < kMahjongKinds) counts[t]++;
    }
    for (int t = 0; t < kMahjongKinds; ++t) {
        if (counts[t] <= 4) continue;
        if (error) {
            *error = TileName(t, false) + " 一共记到 " + std::to_string(counts[t]) +
                     " 张（实物只有 4 张），识别结果不符合实际，请重读手牌。";
        }
        return false;
    }
    return true;
}

bool LocalGame::ShouldClaimLocked(int player, int kind, int tile) const {
    if (!CanClaimLocked(player, kind, tile)) return false;
    int before = 8;
    BestMahjongDiscard(hands_[player], static_cast<int>(melds_[player].size()), &before);
    std::vector<int> after = hands_[player];
    if (kind == 1) {
        int removed = 0;
        for (int i = 0; i < static_cast<int>(after.size()) && removed < 2;) {
            if (after[i] == tile) {
                after.erase(after.begin() + i);
                removed++;
            } else {
                i++;
            }
        }
        if (removed != 2) return false;
    } else {
        std::array<int, 3> chi{};
        if (!FindChiTiles(after, tile, &chi)) return false;
        for (int t : chi) {
            if (t == tile) continue;
            auto it = std::find(after.begin(), after.end(), t);
            if (it == after.end()) return false;
            after.erase(it);
        }
    }
    int after_shanten = 8;
    BestMahjongDiscard(after, static_cast<int>(melds_[player].size()) + 1, &after_shanten);
    return after_shanten < before;
}

bool LocalGame::TryResolveClaimsLocked(int discarder, int tile) {
    if (type_ != GameType::kMahjong || tile < 0) return false;
    for (int offset = 1; offset < 4; ++offset) {
        int player = (discarder + offset) % 4;
        if (player == discarder) continue;
        if (player == my_seat_) {
            bool hu = CanHuOnDiscardLocked(player, tile);
            bool chi = CanClaimLocked(player, 0, tile);
            bool peng = CanClaimLocked(player, 1, tile);
            if (hu || chi || peng) {
                awaiting_claim_ = true;
                claim_from_ = discarder;
                claim_tile_ = tile;
                claim_can_chi_ = chi;
                claim_can_peng_ = peng;
                claim_can_hu_ = hu;
                current_player_ = discarder;
                ESP_LOGI(TAG, "player claim window: hu=%d chi=%d peng=%d tile=%s", hu, chi,
                         peng, TileName(tile, false).c_str());
                return true;
            }
            continue;
        }
        // 真实牌桌：不知道也别假定别家的手牌，不替他们胡/碰/吃
        if (!demo_) continue;
        if (CanHuOnDiscardLocked(player, tile)) {
            FinishWinLocked(player, tile, false);
            return true;
        }
        // AI 先碰后吃；只有能改善向听才吃碰。
        if (ShouldClaimLocked(player, 1, tile) &&
            ApplyClaimLocked(player, 1, discarder, tile)) {
            ESP_LOGI(TAG, "seat %d peng %s", player, TileName(tile, false).c_str());
            return true;
        }
        if (ShouldClaimLocked(player, 0, tile) &&
            ApplyClaimLocked(player, 0, discarder, tile)) {
            ESP_LOGI(TAG, "seat %d chi %s", player, TileName(tile, false).c_str());
            return true;
        }
    }
    return false;
}

void LocalGame::FinishWinLocked(int player, int tile, bool self_draw) {
    if (player < 0 || player > 3) return;
    if (!self_draw && last_player_ >= 0 && last_player_ < 4 && !discards_[last_player_].empty() &&
        discards_[last_player_].back() == tile) {
        discards_[last_player_].pop_back();
        hands_[player].push_back(tile);
        SortHandLocked(player);
    }
    finished_ = true;
    winner_ = player;
    waiting_for_discard_ = false;
    awaiting_claim_ = false;
    claim_can_chi_ = claim_can_peng_ = claim_can_hu_ = false;
    current_player_ = player;
    last_tile_ = tile;
    last_player_ = player;
    last_claimed_ = true;
    result_ = std::string(SeatName(player)) + (self_draw ? " 自摸 " : " 胡 ") +
              TileName(tile, false);
    ESP_LOGI(TAG, "%s", result_.c_str());
}

bool LocalGame::HuLocked(int player, int tile, bool self_draw, std::string* error) {
    if (!active_ || finished_) {
        if (error) *error = "当前没有进行中的牌局。";
        return false;
    }
    if (type_ != GameType::kMahjong) {
        if (error) *error = "扑克牌局不支持胡牌。";
        return false;
    }
    if (!CanWinLocked(player, self_draw ? -1 : tile)) {
        if (error) *error = "这手牌还没有成胡。";
        return false;
    }
    FinishWinLocked(player, tile, self_draw);
    return true;
}

bool LocalGame::Hu(std::string* error) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!waiting_for_discard_ || current_player_ != my_seat_) {
        if (error) *error = "还没轮到你胡牌。";
        return false;
    }
    int tile = hands_[my_seat_].empty() ? -1 : hands_[my_seat_].back();
    return HuLocked(my_seat_, tile, true, error);
}

void LocalGame::PassClaimLocked() {
    if (!awaiting_claim_) return;
    awaiting_claim_ = false;
    claim_can_chi_ = claim_can_peng_ = claim_can_hu_ = false;
    int from = claim_from_;
    claim_from_ = -1;
    claim_tile_ = -1;
    current_player_ = (from + 1) % 4;
    if (current_player_ == my_seat_) turn_++;
}

bool LocalGame::PassClaim(std::string* error) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!awaiting_claim_) {
        if (error) *error = "当前没有可吃碰的牌。";
        return false;
    }
    PassClaimLocked();
    return true;
}

bool LocalGame::PokerDraw(std::string* error) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (type_ != GameType::kPoker || poker_.current != 0) {
        if (error) *error = "还没轮到你抽牌。";
        return false;
    }
    return DrawPokerLocked(false, error);
}

bool LocalGame::PokerTakeDiscard(std::string* error) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (type_ != GameType::kPoker || poker_.current != 0) {
        if (error) *error = "还没轮到你拿弃牌。";
        return false;
    }
    return DrawPokerLocked(true, error);
}

bool LocalGame::PokerDiscard(int index, std::string* error) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (type_ != GameType::kPoker) {
        if (error) *error = "当前不是扑克牌局。";
        return false;
    }
    if (poker_.current != 0) {
        // 真实牌桌以玩家的动作为准：他点自己的手牌就是要打牌。
        // 引擎因为漏报对家动作还停在对面时，这里把回合拉回来，避免“点了没反应”。
        ESP_LOGW(TAG, "poker discard out of turn (cur=%d) -> re-anchor to me", poker_.current);
        poker_.current = 0;
    }
    return DiscardPokerLocked(index, error);
}

bool LocalGame::PokerCabo(std::string* error) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (type_ != GameType::kPoker) {
        if (error) *error = "当前不是扑克牌局。";
        return false;
    }
    if (poker_.current != 0) {
        // 真实牌桌以用户说的为准：他说“我喊 Cabo”，那就是他喊。
        // 引擎可能因为漏报对家动作还停在对面，这里把回合拉回来。
        ESP_LOGW(TAG, "poker cabo out of turn (cur=%d) -> re-anchor to me", poker_.current);
        poker_.current = 0;
    }
    return CaboPokerLocked(error);
}

bool LocalGame::PokerNextRound(std::string* error) {
    std::lock_guard<std::mutex> lock(mutex_);
    return NextPokerRoundLocked(error);
}

int PokerCardFromName(const std::string& in);   // 定义在文件后面

// 真实扑克：我摸到的牌（自己的牌是私下的，只有本人报）
LocalGame::PokerDrawResult LocalGame::PokerDrawCardEx(const std::string& raw,
                                                     std::string* error) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!poker_.active || poker_.round_over || poker_.match_over) {
        if (error) *error = "牌局已结束";
        return PokerDrawResult::kBlocked;
    }
    // 先看手牌张数：已经 6 张就说明上一步的“出牌”还没记上，
    // 这时点读牌不能被当成“又轮到我”，否则会把对家的回合抢回来，
    // 结果就是双方都走不动、也喊不了 Cabo。
    auto& hand = poker_.hands[0];
    if (hand.size() >= 6) {
        if (error) *error = "手牌已经 6 张了，请先点一张打出去再摸";
        return PokerDrawResult::kBlocked;
    }
    if (poker_.current != 0) {
        // 真实牌桌以本人动作和摄像头结果为准：用户把牌放到镜头前、说“读这张”，
        // 就说明他真的摸牌了。引擎因为漏报对家的动作还停在对面时，把回合拉回来，
        // 否则会出现“明明摸了牌，系统说不是你的回合”。
        ESP_LOGW(TAG, "poker draw out of turn (cur=%d) -> re-anchor to me", poker_.current);
        poker_.current = 0;
        poker_.awaiting_draw = true;
    }
    if (!poker_.awaiting_draw) {
        if (error) *error = "现在不能摸牌（已经摸过了，该打牌）";
        return PokerDrawResult::kBlocked;
    }
    const int card = PokerCardFromName(raw);
    if (card < 0) {
        if (error) *error = "不认识的牌：" + raw;
        return PokerDrawResult::kBlocked;
    }
    if (std::find(hand.begin(), hand.end(), card) != hand.end()) {
        if (error) *error = "画面里最大的是 " + TileName(card, true) + "，和你手里已有的重了";
        return PokerDrawResult::kDuplicate;
    }
    hand.push_back(card);
    std::sort(hand.begin(), hand.end(), IsPokerRankFirst);
    if (!poker_.wall.empty()) poker_.wall.pop_back();   // 真实摸牌也算消耗一张牌堆
    poker_.awaiting_draw = false;
    poker_.awaiting_discard = true;
    poker_pending_draw_.clear();
    ESP_LOGI(TAG, "poker voice draw: %s", TileName(card, true).c_str());
    return PokerDrawResult::kOk;
}

bool LocalGame::PokerDrawCard(const std::string& raw, std::string* error) {
    return PokerDrawCardEx(raw, error) == PokerDrawResult::kOk;
}

void LocalGame::SetPendingDrawCard(const std::string& name) {
    std::lock_guard<std::mutex> lock(mutex_);
    poker_pending_draw_ = name;
}

std::string LocalGame::PendingDrawCard() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return poker_pending_draw_;
}

void LocalGame::ClearPendingDrawCard() {
    std::lock_guard<std::mutex> lock(mutex_);
    poker_pending_draw_.clear();
}

// 真实扑克：谁打出了哪张（弃牌堆是公开信息，别家的也要记）
// 真实扑克：摄像头认不准时，用户报完整手牌兜底
bool LocalGame::PokerSetHand(const std::string& raw, std::string* error) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!poker_.active || poker_.match_over) {
        if (error) *error = "现在没有进行中的扑克牌局";
        return false;
    }
    std::vector<int> cards;
    for (const auto& tk : SplitTiles(raw)) {
        const int card = PokerCardFromName(tk);
        if (card < 0) {
            if (error) *error = "不认识的牌：" + tk;
            return false;
        }
        if (std::find(cards.begin(), cards.end(), card) != cards.end()) {
            if (error) *error = "重复的牌：" + tk;
            return false;
        }
        cards.push_back(card);
    }
    if (cards.size() != 5) {
        if (error) *error = "要报完整 5 张，现在只解析到 " + std::to_string(cards.size()) + " 张";
        return false;
    }
    poker_.hands[0] = cards;
    std::sort(poker_.hands[0].begin(), poker_.hands[0].end(), IsPokerRankFirst);
    poker_pending_draw_.clear();
    ESP_LOGI(TAG, "poker hand set by voice: %d cards", static_cast<int>(cards.size()));
    return true;
}

// 真实扑克：摄像头直接读手牌（中局只换自己的 5/6 张，
// 不动牌堆、弃牌和比分）。6 张 = 摸完还没打，5 张 = 等摸牌。
bool LocalGame::PokerSyncHand(const std::string& raw, std::string* error) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!poker_.active || poker_.match_over) {
        if (error) *error = "现在没有进行中的扑克牌局";
        return false;
    }
    if (poker_.round_over) {
        if (error) *error = "这一轮已经结束了，等下一轮再读手牌";
        return false;
    }
    std::vector<int> cards;
    for (const auto& tk : SplitTiles(raw)) {
        const int card = PokerCardFromName(tk);
        if (card < 0) {
            if (error) *error = "不认识的牌：" + tk;
            return false;
        }
        if (std::find(cards.begin(), cards.end(), card) != cards.end()) {
            if (error) *error = "重复的牌：" + tk;
            return false;
        }
        cards.push_back(card);
    }
    if (cards.size() != 5 && cards.size() != 6) {
        if (error) {
            *error = std::to_string(cards.size()) +
                      " 张，扑克手牌应该是 5 张（摸牌后 6 张）";
        }
        return false;
    }
    // 只替换自己的暗手；牌墙、弃牌堆、比分一律不动
    poker_.hands[0] = cards;
    std::sort(poker_.hands[0].begin(), poker_.hands[0].end(), IsPokerRankFirst);
    poker_pending_draw_.clear();
    // 轮到自己时，按张数校正“该摸牌 / 该出牌”的状态
    if (poker_.current == 0) {
        if (cards.size() == 6) {
            poker_.awaiting_draw = false;
            poker_.awaiting_discard = true;
        } else {
            poker_.awaiting_draw = true;
            poker_.awaiting_discard = false;
        }
    }
    ESP_LOGI(TAG, "poker sync hand: %d cards", static_cast<int>(cards.size()));
    return true;
}

// 真实扑克：亮牌时用户报出对家的 5 张牌，报完才判胜负。
bool LocalGame::PokerSetOppHand(const std::string& raw, std::string* error) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!poker_.active || poker_.match_over) {
        if (error) *error = "现在没有进行中的扑克牌局";
        return false;
    }
    if (!poker_.awaiting_opp_hand) {
        if (error) *error = "现在还没到亮牌";
        return false;
    }
    std::vector<int> cards;
    for (const auto& tk : SplitTiles(raw)) {
        const int card = PokerCardFromName(tk);
        if (card < 0) {
            if (error) *error = "不认识的牌：" + tk;
            return false;
        }
        if (std::find(cards.begin(), cards.end(), card) != cards.end()) {
            if (error) *error = "重复的牌：" + tk;
            return false;
        }
        cards.push_back(card);
    }
    if (cards.size() != 5) {
        if (error) {
            *error = "要报完整 5 张，现在只解析到 " + std::to_string(cards.size()) + " 张";
        }
        return false;
    }
    poker_.hands[1] = cards;
    std::sort(poker_.hands[1].begin(), poker_.hands[1].end(), IsPokerRankFirst);
    poker_.opp_known = true;
    poker_.awaiting_opp_hand = false;
    ESP_LOGI(TAG, "poker opp hand set: %d cards", static_cast<int>(cards.size()));
    FinishPokerRoundLocked(poker_.cabo_by >= 0);
    return true;
}

// 亮牌：双方各报 5 张，比较大小、生成原因并记分。
bool LocalGame::PokerShowdownHands(const std::string& mine, const std::string& opp,
                                   std::string* result, std::string* error) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!poker_.active || poker_.round_over || poker_.match_over) {
        if (error) *error = "牌局已结束";
        return false;
    }
    if (!poker_.awaiting_opp_hand) {
        if (error) *error = "现在还没到亮牌";
        return false;
    }
    auto parse = [](const std::string& raw, std::vector<int>* out, std::string* err) -> bool {
        for (const auto& tk : SplitTiles(raw)) {
            const int card = PokerCardFromName(tk);
            if (card < 0) {
                if (err) *err = "不认识的牌：" + tk;
                return false;
            }
            if (std::find(out->begin(), out->end(), card) != out->end()) {
                if (err) *err = "重复的牌：" + tk;
                return false;
            }
            out->push_back(card);
        }
        if (out->size() != 5) {
            if (err) *err = "要报完整 5 张，现在只解析到 " + std::to_string(out->size()) + " 张";
            return false;
        }
        return true;
    };
    std::vector<int> a;
    std::vector<int> b;
    std::string err;
    if (mine.empty()) {
        // 我的手牌已经由摄像头/语音读过时，可以只报对家的 5 张
        a = poker_.hands[0];
        if (a.size() != 5) {
            if (error) *error = "我的手牌还没读到，请把双方各 5 张一起报";
            return false;
        }
    } else if (!parse(mine, &a, &err)) {
        if (error) *error = "你的手牌：" + err;
        return false;
    }
    if (!parse(opp, &b, &err)) {
        if (error) *error = "对家的手牌：" + err;
        return false;
    }

    poker_.hands[0] = a;
    poker_.hands[1] = b;
    std::sort(poker_.hands[0].begin(), poker_.hands[0].end(), IsPokerRankFirst);
    std::sort(poker_.hands[1].begin(), poker_.hands[1].end(), IsPokerRankFirst);
    poker_.opp_known = true;
    poker_.awaiting_opp_hand = false;

    static const char* names[] = {"高牌", "一对", "两对", "三条", "顺子",
                                  "同花", "葫芦", "四条", "同花顺", "五条"};
    auto ea = BestPokerEvalFromHand(poker_.hands[0]);
    auto eb = BestPokerEvalFromHand(poker_.hands[1]);
    const int ta = (ea[0] >= 0 && ea[0] < 10) ? ea[0] : -1;
    const int tb = (eb[0] >= 0 && eb[0] < 10) ? eb[0] : -1;
    std::string reason = std::string("你 ") + (ta >= 0 ? names[ta] : "未知") + "，对家 " +
                         (tb >= 0 ? names[tb] : "未知");
    if (ea == eb) {
        reason += "：平局";
    } else if (ea > eb) {
        reason += "：你赢，";
        reason += (ta != tb) ? (std::string("因为") + names[ta] + "大于" + names[tb])
                             : "因为同牌型，关键牌更大";
    } else {
        reason += "：对家赢，";
        reason += (ta != tb) ? (std::string("因为") + names[tb] + "大于" + names[ta])
                             : "因为同牌型，关键牌更大";
    }

    FinishPokerRoundLocked(poker_.cabo_by >= 0);
    poker_.result = reason + "；" + poker_.result;
    result_ = poker_.result;
    if (result) *result = poker_.result;
    ESP_LOGI(TAG, "poker showdown hands: %s", reason.c_str());
    return true;
}

bool LocalGame::PokerDiscardCard(const std::string& raw, const std::string& who,
                                 std::string* error) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!poker_.active || poker_.round_over || poker_.match_over) {
        if (error) *error = "牌局已结束";
        return false;
    }
    const int card = PokerCardFromName(raw);
    if (card < 0) {
        if (error) *error = "不认识的牌：" + raw;
        return false;
    }
    // 归属判定：
    //   1) 用户明说“我/自己” → 我；“对家/对手/他” → 对家；
    //   2) 没说 → 看这张牌在不在我手里：在 → 我打的；不在 → 算对家打的。
    //      （不能默认按“当前回合”，漏报一步就会把对手的牌记成我的。）
    int side = poker_.current;
    if (!who.empty()) {
        side = (who.find("我") != std::string::npos ||
                who.find("自己") != std::string::npos) ? 0 : 1;
        if (side != poker_.current) {
            // 真实牌桌以报牌为准，把回合拉回来
            ESP_LOGW(TAG, "poker side resync %d -> %d", poker_.current, side);
            poker_.current = side;
        }
    } else {
        const auto& my = poker_.hands[0];
        const bool in_my_hand = std::find(my.begin(), my.end(), card) != my.end();
        side = in_my_hand ? 0 : 1;
        if (side != poker_.current) {
            ESP_LOGW(TAG, "poker side by hand %d -> %d", poker_.current, side);
            poker_.current = side;
        }
    }
    if (side == 0) {
        auto& hand = poker_.hands[0];
        auto it = std::find(hand.begin(), hand.end(), card);
        if (it == hand.end()) {
            if (error) *error = "你手里没有 " + TileName(card, true);
            return false;
        }
        if (!poker_.awaiting_discard) {
            // 真实牌桌以报牌为准：漏报“摸牌”也允许直接报打出。
            // 之前这里直接拒绝，一旦弃牌没记上就会永远卡在“该出牌”，
            // 连带 Cabo（要求 awaiting_draw）也喊不出来。
            ESP_LOGW(TAG, "poker discard without draw (hand=%d)",
                     static_cast<int>(hand.size()));
        }
        hand.erase(it);
    }
    // 别家的手牌未知，不做校验（他的摸牌是私下的，我们看不到）
    if (side == 1) {
        // 已经用“对家盲摸/拿弃牌”报过摸牌时，这里不再消耗牌墙
        if (!poker_.awaiting_discard && !poker_.wall.empty()) {
            poker_.hands[1].push_back(poker_.wall.back());
            poker_.wall.pop_back();   // 没报摸牌，默认他盲摸了一张
        }
        auto& opp = poker_.hands[1];
        auto it = std::find(opp.begin(), opp.end(), card);
        if (it != opp.end()) opp.erase(it);
        else if (!opp.empty()) opp.pop_back();   // 虚拟手牌对不上时按张数处理
    }
    poker_.discards.push_back(card);
    poker_.awaiting_discard = false;
    poker_.awaiting_draw = true;
    if (poker_.cabo_by >= 0 || poker_.wall.empty()) {
        PokerShowdownLocked();
    } else {
        poker_.current = 1 - poker_.current;
    }
    ESP_LOGI(TAG, "poker voice discard: side %d %s", side, TileName(card, true).c_str());
    return true;
}


bool LocalGame::SetHand(int player, const std::string& raw, std::string* error) {
    std::lock_guard<std::mutex> lock(mutex_);
    return SetHandLocked(player, raw, error);
}

bool LocalGame::SyncMyHand(const std::string& raw, std::string* error) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!active_ || type_ != GameType::kMahjong) {
        if (error) *error = "牌局没在进行（或不是麻将）";
        return false;
    }
    auto tokens = SplitTiles(raw);
    if (tokens.empty()) {
        if (error) *error = "没有读到牌";
        return false;
    }
    std::vector<int> parsed;
    for (const auto& token : tokens) {
        int tile = ParseMahjongTile(token);
        if (tile < 0) {
            if (error) *error = "不认识的牌：" + token;
            return false;
        }
        parsed.push_back(tile);
    }
    return ApplyMyHandLocked(parsed, error);
}

// 纠错：只替换手里的一张，不重报整手（避免对面听到全部手牌）。
bool LocalGame::ReplaceHandTile(const std::string& wrong, const std::string& now,
                                std::string* error) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!active_) {
        if (error) *error = "当前没有进行中的牌局";
        return false;
    }

    if (type_ == GameType::kPoker) {
        int bad = PokerCardFromName(wrong);
        if (bad < 0) {
            if (error) *error = "不认识读错的那张：" + wrong;
            return false;
        }
        const int good = PokerCardFromName(now);
        if (good < 0) {
            if (error) *error = "不认识的牌：" + now;
            return false;
        }
        auto& hand = poker_.hands[0];
        auto it = std::find(hand.begin(), hand.end(), bad);
        if (it == hand.end()) {
            // 花色认错是常态（这副牌里梅花老被读成黑桃）。用户说的是“真正那张”的名字，
            // 手里记的却是同一副牌的另一张，所以直接按字符串找必然找不到。
            // 同点数在手里只有一张时，就认定是它。
            int cand = -1;
            int same_rank = 0;
            for (int c : hand) {
                if (c >= 0 && c < 52 && bad >= 0 && bad < 52 && c % 13 == bad % 13) {
                    cand = c;
                    ++same_rank;
                }
            }
            if (same_rank == 1) {
                it = std::find(hand.begin(), hand.end(), cand);
                ESP_LOGW(TAG, "poker correct: %s 不在手里，按同点数 %s 改", wrong.c_str(),
                         TileName(cand, true).c_str());
                bad = cand;
            } else if (same_rank > 1) {
                if (error) {
                    *error = "手里没有" + wrong + "，点数相同的还有两张，请说清楚是哪一张";
                }
                return false;
            } else {
                if (error) *error = "手里没有" + wrong;
                return false;
            }
        }
        if (good != bad && std::find(hand.begin(), hand.end(), good) != hand.end()) {
            if (error) {
                *error = "读到的还是你手里已有的 " + now + "，没有看到新牌";
            }
            return false;
        }
        *it = good;
        std::sort(hand.begin(), hand.end(), IsPokerRankFirst);
        ESP_LOGI(TAG, "poker correct: %s -> %s", wrong.c_str(), now.c_str());
        return true;
    }

    const int bad = ParseMahjongTile(wrong);
    if (bad < 0) {
        if (error) *error = "不认识读错的那张：" + wrong;
        return false;
    }
    const int good = ParseMahjongTile(now);
    if (good < 0) {
        if (error) *error = "不认识的牌：" + now;
        return false;
    }
    auto& hand = hands_[my_seat_];
    auto it = std::find(hand.begin(), hand.end(), bad);
    if (it == hand.end()) {
        if (error) *error = "手里没有" + wrong;
        return false;
    }
    *it = good;
    std::sort(hand.begin(), hand.end());
    ESP_LOGI(TAG, "mahjong correct: %s -> %s", wrong.c_str(), now.c_str());
    return true;
}

bool LocalGame::ApplyMyHandLocked(const std::vector<int>& parsed, std::string* error) {
    const int melds = static_cast<int>(melds_[my_seat_].size());
    const int want_lo = 13 - 3 * melds;
    const int want_hi = 14 - 3 * melds;
    const int n = static_cast<int>(parsed.size());
    if (n != want_lo && n != want_hi) {
        if (error) {
            *error = "应读到 " + std::to_string(want_lo) + " 或 " + std::to_string(want_hi) +
                     " 张（已亮 " + std::to_string(melds) + " 组），实际 " +
                     std::to_string(n) + " 张";
        }
        return false;
    }
    // 记牌器：真实录入的手牌 + 我的副露 + 我打出的弃牌，同一种牌不能超过 4 张。
    // 不再用 ValidateLocked：那会把引擎虚拟发给另外三家的牌也算进来，
    // 真实手牌和虚拟牌撞车时会被误判成“牌张异常”。
    if (!CheckPhysicalLocked(parsed, error)) {
        return false;
    }
    const int old_n = static_cast<int>(hands_[my_seat_].size());
    hands_[my_seat_] = parsed;
    SortHandLocked(my_seat_);
    // 真实模式下引擎不再替玩家虚拟摸牌，手牌只由摄像头/语音进：
    // 手牌 +1 张就对应一次摸牌，这里扣掉牌墙一张，“牌墙剩余”不会虚高。
    if (old_n + 1 == n && !wall_.empty()) {
        wall_.pop_back();
    }
    // 14-3k 张 = 该出牌；13-3k 张 = 还得等摸牌。
    // 必须在这里置位，否则摄像头读到 14 张后点手牌会报“请先摸牌”。
    waiting_for_discard_ = (n == 14 - 3 * melds);
    // 手牌到了“该出牌”的张数，就说明现在确实轮到我。
    // 语音漏报别家出牌时，引擎的轮转指针可能还停在别人身上；
    // 不拉回来的话，就会变成“明明摸牌了但系统认为不是我的回合”，手牌一直不更新。
    if (waiting_for_discard_ && current_player_ != my_seat_) {
        current_player_ = my_seat_;
        turn_++;
        ESP_LOGW(TAG, "turn re-anchored to my seat %d", my_seat_);
    }
    pending_tile_ = false;   // 手牌被重新写过，之前的待确认作废
    ESP_LOGI(TAG, "sync hand: %d 张（已亮 %d 组）", n, melds);
    return true;
}

// 在现有手牌上做增/删/换，不用整手重报。
// 语音场景：“我手里还有一张三条” / “七筒读错了没有七筒” / “那张五条其实是六条”。
bool LocalGame::EditMyHand(const std::string& add, const std::string& remove,
                           const std::string& replace_old, const std::string& replace_new,
                           std::string* error) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!active_ || finished_ || type_ != GameType::kMahjong) {
        if (error) *error = "现在没有进行中的麻将牌局。";
        return false;
    }
    if (add.empty() && remove.empty() && replace_old.empty() && replace_new.empty()) {
        if (error) *error = "没说清要改哪张牌。";
        return false;
    }
    if (replace_old.empty() != replace_new.empty()) {
        if (error) *error = "换牌要同时说“原来是什么、改成什么”。";
        return false;
    }

    std::vector<int> hand = hands_[my_seat_];
    auto take = [&hand](int t) -> bool {
        auto it = std::find(hand.begin(), hand.end(), t);
        if (it == hand.end()) return false;
        hand.erase(it);
        return true;
    };

    if (!replace_old.empty()) {
        const int old_t = ParseMahjongTile(replace_old);
        const int new_t = ParseMahjongTile(replace_new);
        if (old_t < 0) {
            if (error) *error = "不认识的牌：" + replace_old;
            return false;
        }
        if (new_t < 0) {
            if (error) *error = "不认识的牌：" + replace_new;
            return false;
        }
        if (!take(old_t)) {
            if (error) *error = "手里没有 " + replace_old + "，改不了。";
            return false;
        }
        hand.push_back(new_t);
    }

    if (!remove.empty()) {
        const int t = ParseMahjongTile(remove);
        if (t < 0) {
            if (error) *error = "不认识的牌：" + remove;
            return false;
        }
        if (!take(t)) {
            if (error) *error = "手里没有 " + remove + "，删不了。";
            return false;
        }
    }

    if (!add.empty()) {
        for (const auto& tk : SplitTiles(add)) {
            const int t = ParseMahjongTile(tk);
            if (t < 0) {
                if (error) *error = "不认识的牌：" + tk;
                return false;
            }
            hand.push_back(t);
        }
    }

    // 张数、同种牌≤4、牌墙/出牌状态都由统一入口校验
    std::string e2;
    if (!ApplyMyHandLocked(hand, &e2)) {
        if (error) *error = e2;
        return false;
    }
    ESP_LOGI(TAG, "edit hand: add=%s remove=%s %s->%s", add.c_str(), remove.c_str(),
             replace_old.c_str(), replace_new.c_str());
    return true;
}

bool LocalGame::SetReporter(const std::string& who, std::string* error) {
    std::lock_guard<std::mutex> lock(mutex_);
    const std::string w = who;
    if (w.empty() || w == "取消" || w == "清空" || w == "随便" || w == "不指定") {
        reporter_seat_ = -1;
        ESP_LOGI(TAG, "reporter anchor cleared");
        return true;
    }
    const int seat = SeatFromWho(my_seat_, w);
    if (seat < 0 || seat > 3) {
        if (error) *error = "不确定是谁，请说上家/对家/下家，或东家/南家/西家/北家。";
        return false;
    }
    if (seat == my_seat_) {
        if (error) *error = "你自己打牌说“我打 X”就行，不用锚定。";
        return false;
    }
    reporter_seat_ = seat;
    ESP_LOGI(TAG, "reporter anchored to seat %d", seat);
    return true;
}

void LocalGame::SetPendingTile(const std::string& recorded,
                               const std::vector<std::string>& candidates) {
    std::lock_guard<std::mutex> lock(mutex_);
    pending_candidates_.clear();
    for (const auto& name : candidates) {
        const int tile = ParseMahjongTile(name);
        if (tile < 0) continue;
        if (std::find(pending_candidates_.begin(), pending_candidates_.end(), tile) ==
            pending_candidates_.end()) {
            pending_candidates_.push_back(tile);
        }
    }
    pending_recorded_ = ParseMahjongTile(recorded);
    pending_tile_ = (pending_recorded_ >= 0) && pending_candidates_.size() >= 2;
}

void LocalGame::ClearPendingTile() {
    std::lock_guard<std::mutex> lock(mutex_);
    pending_tile_ = false;
    pending_recorded_ = -1;
    pending_candidates_.clear();
}

bool LocalGame::HasPendingTile() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return pending_tile_;
}

std::string LocalGame::PendingTileQuestion() const {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!pending_tile_) return "";
    std::string list;
    for (size_t i = 0; i < pending_candidates_.size(); ++i) {
        if (i != 0) list += "、";
        list += TileName(pending_candidates_[i], false);
    }
    return "手牌里这张没认准，是 " + list + " 哪一张？";
}

bool LocalGame::ResolvePendingTile(const std::string& raw, std::string* error) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!pending_tile_) {
        if (error) *error = "现在没有待确认的牌。";
        return false;
    }
    if (!active_ || type_ != GameType::kMahjong) {
        if (error) *error = "牌局没在进行。";
        return false;
    }
    const int tile = ParseMahjongTile(raw);
    if (tile < 0) {
        if (error) *error = "不认识的牌：" + raw;
        return false;
    }
    if (std::find(pending_candidates_.begin(), pending_candidates_.end(), tile) ==
        pending_candidates_.end()) {
        std::string list;
        for (size_t i = 0; i < pending_candidates_.size(); ++i) {
            if (i != 0) list += "、";
            list += TileName(pending_candidates_[i], false);
        }
        if (error) *error = "候选里没有这张，应该是 " + list + " 之一。";
        return false;
    }
    if (tile == pending_recorded_) {
        pending_tile_ = false;   // 记录里那张就是对的，什么都不用改
        return true;
    }
    std::vector<int> hand = hands_[my_seat_];
    auto it = std::find(hand.begin(), hand.end(), pending_recorded_);
    if (it == hand.end()) {
        if (error) *error = "手牌里找不到要替换的牌。";
        return false;
    }
    hand.erase(it);
    hand.push_back(tile);
    if (!ApplyMyHandLocked(hand, error)) return false;
    ESP_LOGI(TAG, "pending tile resolved: %s", TileName(tile, false).c_str());
    return true;
}

// 牌名解析：不依赖引擎内部短名，兼容多种写法
//   「7梅花」「7梅」「梅花7」「♣7」「7♣」以及「小王 / 大王」。
static int PokerSuitIndex(const std::string& s) {
    if (s == "黑桃" || s == "黑" || s == "♠") return 0;
    if (s == "红心" || s == "红桃" || s == "红" || s == "♥") return 1;
    if (s == "梅花" || s == "草花" || s == "梅" || s == "♣") return 2;
    if (s == "方片" || s == "方块" || s == "方" || s == "♦") return 3;
    return -1;
}

static int PokerRankIndex(const std::string& in) {
    static const char* kRanks[13] = {"2", "3", "4", "5", "6", "7", "8", "9",
                                     "10", "J", "Q", "K", "A"};
    std::string r;
    for (char c : in) {
        if (c >= 'a' && c <= 'z') c = static_cast<char>(c - 'a' + 'A');
        r += c;
    }
    for (int i = 0; i < 13; ++i) {
        if (r == kRanks[i]) return i;
    }
    return -1;
}

int PokerCardFromName(const std::string& in) {
    std::string t;
    for (char c : in) {
        if (c == ' ' || c == '\t' || c == '\r' || c == '\n') continue;
        t += c;
    }
    if (t == "小王") return 52;
    if (t == "大王") return 53;
    for (size_t cut = 1; cut < t.size(); ++cut) {
        const std::string a = t.substr(0, cut);
        const std::string b = t.substr(cut);
        int suit = PokerSuitIndex(a);
        int rank = PokerRankIndex(b);
        if (suit >= 0 && rank >= 0) return suit * 13 + rank;
        suit = PokerSuitIndex(b);
        rank = PokerRankIndex(a);
        if (suit >= 0 && rank >= 0) return suit * 13 + rank;
    }
    return -1;
}

bool LocalGame::CheckPokerHand(const std::string& raw, std::string* error) {
    auto tokens = SplitTiles(raw);
    if (tokens.size() != 5) {
        if (error) *error = "扑克手牌应为 5 张，实际 " + std::to_string(tokens.size()) + " 张";
        return false;
    }
    std::vector<int> ids;
    for (const auto& token : tokens) {
        const int id = PokerCardFromName(token);
        if (id < 0) {
            if (error) *error = "不认识的牌：" + token;
            return false;
        }
        if (std::find(ids.begin(), ids.end(), id) != ids.end()) {
            if (error) *error = "有重复的牌：" + token;
            return false;
        }
        ids.push_back(id);
    }
    return true;
}

bool LocalGame::SetPokerHand(int player, const std::string& raw, std::string* error) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (type_ != GameType::kPoker || !active_ || !poker_.active) {
        if (error) *error = "扑克牌局还没开始。";
        return false;
    }
    auto tokens = SplitTiles(raw);
    if (tokens.size() != 5) {
        if (error) *error = "扑克手牌应为 5 张，实际 " + std::to_string(tokens.size()) + " 张。";
        return false;
    }
    std::vector<int> parsed;
    for (const auto& tk : tokens) {
        int id = PokerCardFromName(tk);
        if (id < 0) {
            if (error) *error = "不认识的牌：" + tk;
            return false;
        }
        if (std::find(parsed.begin(), parsed.end(), id) != parsed.end()) {
            if (error) *error = "同一张牌出现了两次：" + tk;
            return false;
        }
        parsed.push_back(id);
    }
    const int slot = (player == poker_.my_seat) ? 0 : 1;
    auto erase_all = [](std::vector<int>& v, int id) {
        v.erase(std::remove(v.begin(), v.end(), id), v.end());
    };
    auto& other = poker_.hands[1 - slot];
    for (int id : parsed) {
        erase_all(poker_.wall, id);
        erase_all(poker_.discards, id);
        auto it = std::find(other.begin(), other.end(), id);
        if (it != other.end()) {
            // 对家手里也有这张牌：从牌墙补一张，保证张数不变
            if (!poker_.wall.empty()) {
                *it = poker_.wall.back();
                poker_.wall.pop_back();
            } else {
                other.erase(it);
            }
        }
    }
    poker_.hands[slot] = parsed;
    std::sort(poker_.hands[slot].begin(), poker_.hands[slot].end(), IsPokerRankFirst);
    return true;
}

bool LocalGame::SetHandLocked(int player, const std::string& raw, std::string* error) {
    if (player < 0 || player > 3) {
        if (error) *error = "座位号必须是 0-3。";
        return false;
    }
    if (type_ == GameType::kPoker && active_) {
        if (error) *error = "扑克牌局不需要读入手牌。";
        return false;
    }
    auto tokens = SplitTiles(raw);
    if (tokens.empty()) {
        if (error) *error = "没有听清手牌，请再说一遍。";
        return false;
    }

    std::vector<int> parsed;
    for (const auto& token : tokens) {
        int tile = ParseMahjongTile(token);
        if (tile < 0) {
            if (error) *error = "不认识的牌：" + token;
            return false;
        }
        parsed.push_back(tile);
    }
    if (parsed.size() < 13 || parsed.size() > 14) {
        if (error) *error = "麻将手牌应为 13 或 14 张，现在收到 " +
                            std::to_string(parsed.size()) + " 张。";
        return false;
    }

    if (!active_ || type_ != GameType::kMahjong) {
        StartLocked(GameType::kMahjong, player, false);
    }
    type_ = GameType::kMahjong;
    my_seat_ = player;
    demo_ = false;

    // 重建整副牌：先扣掉读入的 13/14 张，再给另外三家发牌。
    // 这样牌墙/手牌/弃牌/副露里同一张牌永远不会超过 4 张。
    std::vector<int> deck;
    for (int kind = 0; kind < kMahjongKinds; ++kind) {
        for (int copy = 0; copy < 4; ++copy) {
            deck.push_back(kind);
        }
    }
    for (int tile : parsed) {
        auto it = std::find(deck.begin(), deck.end(), tile);
        if (it == deck.end()) {
            if (error) {
                *error = "读入的手牌里 " + TileName(tile, false) + " 超过 4 张。";
            }
            return false;
        }
        deck.erase(it);
    }
    for (auto& hand : hands_) hand.clear();
    for (auto& pile : discards_) pile.clear();
    for (auto& meld : melds_) meld.clear();
    hands_[player] = parsed;
    SortHandLocked(player);

    std::mt19937 rng(esp_random());
    std::shuffle(deck.begin(), deck.end(), rng);
    for (int seat = 0; seat < 4; ++seat) {
        if (seat == player) continue;
        for (int i = 0; i < 13; ++i) {
            if (deck.empty()) break;
            hands_[seat].push_back(deck.back());
            deck.pop_back();
        }
        SortHandLocked(seat);
    }
    wall_ = std::move(deck);
    current_player_ = player;
    turn_ = 1;
    last_player_ = -1;
    last_tile_ = -1;
    last_claimed_ = false;
    awaiting_claim_ = false;
    claim_can_chi_ = claim_can_peng_ = claim_can_hu_ = false;
    claim_from_ = -1;
    claim_tile_ = -1;
    winner_ = -1;
    result_.clear();
    active_ = true;
    finished_ = false;
    waiting_for_discard_ =
        (static_cast<int>(hands_[player].size()) ==
         14 - 3 * static_cast<int>(melds_[player].size()));
    ESP_LOGI(TAG, "hand set for seat %d, %d tiles, wall %d", player,
             static_cast<int>(hands_[player].size()), static_cast<int>(wall_.size()));
    return ValidateLocked(error);
}

bool LocalGame::RecordDiscard(int player, const std::string& raw, std::string* error) {
    std::lock_guard<std::mutex> lock(mutex_);
    return RecordDiscardLocked(player, raw, error);
}

// 语音报牌：别家报“一筒/南风/发财”，按当前轮到的座位记入弃牌并推进。
// 真实牌桌不替任何人摸牌，所以这里只处理“打出”这一动作。
bool LocalGame::VoiceDiscard(const std::string& raw, const std::string& who,
                             std::string* error) {
    // 反方向：没说是谁、又正好轮到我、手牌已经摸到 14-3k，就当我打这张。
    bool forward = false;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        forward = who.empty() && active_ && !finished_ &&
                  type_ == GameType::kMahjong && current_player_ == my_seat_ &&
                  waiting_for_discard_ && !awaiting_claim_;
    }
    if (forward) {
        return DiscardTile(my_seat_, raw, error);
    }
    std::lock_guard<std::mutex> lock(mutex_);
    if (!active_ || finished_) {
        if (error) *error = "现在没有进行中的牌局。";
        return false;
    }
    if (type_ != GameType::kMahjong) {
        if (error) *error = "只有麻将才有报牌。";
        return false;
    }
    if (awaiting_claim_) {
        if (error) *error = "先处理吃/碰/胡，再说下一张。";
        return false;
    }
    const int tile = ParseMahjongTile(raw);
    if (tile < 0) {
        if (error) *error = "不认识的牌：" + raw;
        return false;
    }
    int p = SeatFromWho(my_seat_, who);
    if (p < 0 || p > 3) {
        // 没说是谁打的：优先用用户锚定的报牌人，其次按当前轮转推断
        p = (reporter_seat_ >= 0 && reporter_seat_ != my_seat_) ? reporter_seat_
                                                                : current_player_;
    }
    if (p == my_seat_) {
        if (error) *error = "轮到你出牌，请自己报“我打 X”。";
        return false;
    }
    // 真实牌桌下别家的手牌是未知的，不要去碰它（显示张数按 13-3*副露 推算）。
    // 一句报牌 = 他摸了一张又打出，牌墙相应 -1。
    if (!wall_.empty()) wall_.pop_back();
    waiting_for_discard_ = false;
    HandleDiscardLocked(p, tile);
    if (wall_.empty() && !finished_) {
        finished_ = true;
        result_ = "牌墙摸完，流局";
    }
    ESP_LOGI(TAG, "voice discard: seat %d -> %s", p, TileName(tile, false).c_str());
    return true;
}

// 真实牌桌：别人喊“胡了”。我方胡牌走 Hu()，这里只包别人的。
// 真实牌桌：摄像头没框出来/认错时，用户自己报“我摸到白板”。
bool LocalGame::DrawTileByName(const std::string& raw, std::string* error) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!active_ || finished_ || type_ != GameType::kMahjong) {
        if (error) *error = "现在没有进行中的麻将牌局。";
        return false;
    }
    if (awaiting_claim_) {
        if (error) *error = "先处理吃/碰/胡，再说摸牌。";
        return false;
    }
    const int tile = ParseMahjongTile(raw);
    if (tile < 0) {
        if (error) *error = "不认识的牌：" + raw;
        return false;
    }
    const int melds = static_cast<int>(melds_[my_seat_].size());
    const int want = 13 - 3 * melds;
    if (static_cast<int>(hands_[my_seat_].size()) != want) {
        if (error) {
            *error = "手牌现在是 " + std::to_string(hands_[my_seat_].size()) +
                     " 张，应该是 " + std::to_string(want) + " 张才能摸牌。";
        }
        return false;
    }
    int have = 0;
    for (int t : hands_[my_seat_]) {
        if (t == tile) have++;
    }
    if (have >= 4) {
        if (error) *error = TileName(tile, false) + " 已经有 4 张了。";
        return false;
    }
    std::vector<int> hand = hands_[my_seat_];
    hand.push_back(tile);
    if (!ApplyMyHandLocked(hand, error)) return false;
    ESP_LOGI(TAG, "voice draw: %s", TileName(tile, false).c_str());
    return true;
}

bool LocalGame::VoiceWin(const std::string& who, std::string* error) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!active_ || finished_ || type_ != GameType::kMahjong) {
        if (error) *error = "现在没有进行中的麻将牌局。";
        return false;
    }
    int player = SeatFromWho(my_seat_, who);
    if (player < 0) {
        if (error) *error = "不确定是谁胡的，请说“对家胡了”。";
        return false;
    }
    if (player == my_seat_) {
        if (error) *error = "自己胡请说“我胡了”。";
        return false;
    }
    awaiting_claim_ = false;
    finished_ = true;
    winner_ = player;
    result_ = std::string(SeatName(player)) + "家胡了";
    if (last_tile_ >= 0) {
        result_ += "（" + TileName(last_tile_, false) + "）";
    }
    ESP_LOGI(TAG, "voice win: seat %d", player);
    return true;
}

// 真实牌桌：别家喊“碰”“杠”，把他刚摸到的那张弃牌收走，记成他的副露。
// 别家的手牌未知，所以只动公开信息（弃牌堆 + 副露）。
bool LocalGame::VoiceMeld(const std::string& kind, const std::string& who,
                          const std::string& tile_name, const std::string& meld_tiles,
                          std::string* error) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!active_ || finished_ || type_ != GameType::kMahjong) {
        if (error) *error = "现在没有进行中的麻将牌局。";
        return false;
    }
    // 用户点名了哪张牌（“我的二条被下家吃了”）：如果这张还没被记成弃牌，
    // 先看是不是我自己刚打出的（手牌已摸到 14-3k 且手里有这张），补记一下再算吃碰。
    if (!tile_name.empty()) {
        const int named = ParseMahjongTile(tile_name);
        if (named < 0) {
            if (error) *error = "不认识的牌：" + tile_name;
            return false;
        }
        const bool on_top = last_player_ >= 0 && last_player_ < 4 &&
                            !discards_[last_player_].empty() &&
                            discards_[last_player_].back() == named;
        if (!on_top) {
            const int melds_now = static_cast<int>(melds_[my_seat_].size());
            if (static_cast<int>(hands_[my_seat_].size()) == 14 - 3 * melds_now) {
                auto it = std::find(hands_[my_seat_].begin(), hands_[my_seat_].end(), named);
                if (it != hands_[my_seat_].end()) {
                    hands_[my_seat_].erase(it);
                    waiting_for_discard_ = false;
                    HandleDiscardLocked(my_seat_, named);
                    ESP_LOGI(TAG, "implicit my discard: %s", TileName(named, false).c_str());
                }
            }
        }
        if (last_player_ < 0 || last_player_ > 3 || discards_[last_player_].empty() ||
            discards_[last_player_].back() != named) {
            if (error) {
                *error = (last_player_ == my_seat_)
                    ? "牌桌上找不到刚打出的 " + tile_name + "，请先说“我打" + tile_name + "”。"
                    : std::string(SeatName(last_player_)) +
                          "家最近打出的不是你报的那张，请确认顺序。";
            }
            return false;
        }
    }
    if (last_player_ < 0 || last_player_ > 3 || discards_[last_player_].empty()) {
        if (error) *error = "还没有可碰的牌。";
        return false;
    }
    int k = 1;   // 1=碰 2=杠 0=吃
    if (kind == "gang" || kind == "杠" || kind == "明杠") {
        k = 2;
    } else if (kind == "chi" || kind == "吃") {
        k = 0;
    }
    int p = SeatFromWho(my_seat_, who);
    if (k == 0) {
        // 吃只能由出牌人的下家吃，座位是唯一的，不需要问是谁
        const int forced = (last_player_ + 1) % 4;
        if (p >= 0 && p != forced) {
            if (error) *error = "吃只能由出牌人的下家吃，这次不是他。";
            return false;
        }
        p = forced;
    }
    if (p < 0) {
        if (error) {
            *error = std::string("不确定是谁") + (k == 2 ? "杠" : "碰") +
                     "的，请说“对家碰”或“上家碰”。";
        }
        return false;
    }
    if (p == my_seat_) {
        if (error) *error = std::string("这是你自己") + (k == 0 ? "吃" : (k == 2 ? "杠" : "碰")) +
                            "，请说“我" + (k == 0 ? "吃" : (k == 2 ? "杠" : "碰")) + " X”。";
        return false;
    }
    // 出牌的人不可能同时吃/碰/杠自己打出的牌：出现这种就是座位认错了
    if (p == last_player_) {
        if (error) {
            *error = std::string(SeatName(last_player_)) +
                     "家刚打出这张，他就是出牌的人，不能再吃碰自己打的牌。"
                     "如果是你自己想碰这张，请说“我碰 X”，走 self.mahjong.claim。";
        }
        return false;
    }
    // 我这边还有吃碰窗口时要按优先级处理：
    // 胡 > 碰/杠 > 吃；别人碰/杠了，我只能吃的窗口应该直接关掉
    if (awaiting_claim_) {
        if (claim_can_hu_) {
            if (error) *error = "这张你能胡，先说胡不胡。";
            return false;
        }
        if (claim_can_peng_) {
            if (error) *error = "这张你也能碰，先说你碰不碰。";
            return false;
        }
        PassClaimLocked();   // 我只能吃，别人碰/杠优先
    }
    const int tile = discards_[last_player_].back();
    discards_[last_player_].pop_back();
    // 杠要从牌尾补摸一张再打（别家的手牌我们不知道，但牌墙要相应减一张）
    if (k == 2 && !wall_.empty()) {
        wall_.pop_back();
    }
    // 副露的三张牌：碰/杠是同一张；吃必须凑成顺子，用户没报全就用 +2张未知 占位
    std::array<int, 3> mt = {tile, -1, -1};
    bool known = (k != 0);
    if (k != 0) {
        mt = {tile, tile, tile};
    } else if (!meld_tiles.empty()) {
        std::vector<int> vals;
        for (const auto& tk : SplitTiles(meld_tiles)) {
            const int v = ParseMahjongTile(tk);
            if (v >= 0) vals.push_back(v);
        }
        // 用户可能只说另外两张（“三条和五条吃了四条”）：把被吃的那张补进来
        if (vals.size() == 2 &&
            std::find(vals.begin(), vals.end(), tile) == vals.end()) {
            vals.push_back(tile);
        }
        if (vals.size() == 3 &&
            std::find(vals.begin(), vals.end(), tile) != vals.end()) {
            std::sort(vals.begin(), vals.end());
            mt = {vals[0], vals[1], vals[2]};
            known = true;
        }
    }
    melds_[p].push_back(Meld{k, mt, k == 2, known});
    last_player_ = p;
    last_tile_ = tile;
    last_claimed_ = true;
    current_player_ = p;
    waiting_for_discard_ = false;   // 他碰完自己报下一张
    ESP_LOGI(TAG, "voice meld: seat %d %s %s", p, kind.c_str(),
             TileName(tile, false).c_str());
    return true;
}

bool LocalGame::RecordDiscardLocked(int player, const std::string& raw, std::string* error) {
    if (!active_ || finished_) {
        if (error) *error = "当前没有进行中的牌局。";
        return false;
    }
    if (player < 0 || player > 3) {
        if (error) *error = "座位号必须是 0-3。";
        return false;
    }
    if (type_ == GameType::kPoker) {
        if (error) *error = "扑克牌请直接在界面上记录。";
        return false;
    }
    int tile = ParseMahjongTile(raw);
    if (tile < 0) {
        if (error) *error = "不认识的牌：" + raw;
        return false;
    }
    auto& hand = hands_[player];
    auto it = std::find(hand.begin(), hand.end(), tile);
    if (it == hand.end()) {
        if (error) *error = "手牌里没有这张牌：" + raw;
        return false;
    }
    hand.erase(it);
    waiting_for_discard_ = false;
    HandleDiscardLocked(player, tile);
    return ValidateLocked(error);
}

bool LocalGame::DiscardIndex(int player, int index, std::string* error) {
    std::lock_guard<std::mutex> lock(mutex_);
    return DiscardIndexLocked(player, index, error);
}

bool LocalGame::DiscardIndexLocked(int player, int index, std::string* error) {
    if (!active_ || finished_) {
        if (error) *error = "当前没有进行中的牌局。";
        return false;
    }
    if (player < 0 || player > 3 || player != current_player_) {
        if (error) *error = "还没轮到你出牌。";
        return false;
    }
    if (!waiting_for_discard_) {
        if (error) *error = "请先摸牌/读入手牌，再出牌。";
        return false;
    }
    auto& hand = hands_[player];
    if (index < 0 || index >= static_cast<int>(hand.size())) {
        if (error) *error = "手牌序号无效。";
        return false;
    }
    int tile = hand[index];
    hand.erase(hand.begin() + index);
    waiting_for_discard_ = false;
    HandleDiscardLocked(player, tile);
    return ValidateLocked(error);
}

bool LocalGame::DiscardTile(int player, const std::string& raw, std::string* error) {
    // 用户只报了牌名、没说是谁打的：如果不是我的回合，就把这张记到
    // “当前该出牌的人”头上，而不是报“还没轮到你出牌”。
    bool forward = false;
    int forward_seat = -1;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        forward = active_ && !finished_ && type_ == GameType::kMahjong &&
                  player == my_seat_ && current_player_ != my_seat_ && !awaiting_claim_;
        forward_seat = current_player_;
    }
    if (forward) {
        ESP_LOGI(TAG, "discard_tile(no actor) -> seat %d's discard", forward_seat);
        return VoiceDiscard(raw, "", error);
    }
    std::lock_guard<std::mutex> lock(mutex_);
    if (!active_ || finished_) {
        if (error) *error = "当前没有进行中的牌局。";
        return false;
    }
    if (player < 0 || player > 3 || player != current_player_) {
        if (error) *error = "还没轮到你出牌。";
        return false;
    }
    int tile = ParseMahjongTile(raw);
    if (tile < 0) {
        if (error) *error = "不认识的牌：" + raw;
        return false;
    }
    auto it = std::find(hands_[player].begin(), hands_[player].end(), tile);
    if (it == hands_[player].end()) {
        if (error) *error = "手里没有这张牌：" + raw;
        return false;
    }
    int index = static_cast<int>(it - hands_[player].begin());
    return DiscardIndexLocked(player, index, error);
}

bool LocalGame::Claim(int player, const std::string& kind, std::string* error) {
    std::lock_guard<std::mutex> lock(mutex_);
    return ClaimLocked(player, kind, error);
}

bool LocalGame::ClaimLocked(int player, const std::string& kind, std::string* error) {
    if (!active_ || finished_ || type_ != GameType::kMahjong) {
        if (error) *error = "当前没有可吃碰的麻将牌局。";
        return false;
    }
    if (player < 0 || player > 3 || player != my_seat_ || !awaiting_claim_) {
        if (error) *error = "现在没有可吃碰的牌。";
        return false;
    }
    if (kind == "hu" || kind == "胡" || kind == "胡牌") {
        if (!claim_can_hu_) {
            if (error) *error = "这张牌不能胡。";
            return false;
        }
        int tile = claim_tile_;
        awaiting_claim_ = false;
        return HuLocked(player, tile, false, error);
    }
    if (kind == "gang" || kind == "杠" || kind == "明杠" || kind == "暗杠") {
        const int tile = claim_tile_;
        const int from = claim_from_;
        if (tile < 0 || !CanClaimLocked(player, 2, tile)) {
            if (error) {
                *error = "杠不了：手里要正好还有三张 " +
                         (tile >= 0 ? TileName(tile, false) : std::string("这张牌"));
            }
            return false;
        }
        return GangLocked(player, tile, from, error);
    }
    if (kind == "pass" || kind == "过" || kind == "不要") {
        PassClaimLocked();
        return true;
    }
    int claim_kind = 1;
    if (kind == "chi" || kind == "吃" || kind == "吃牌") claim_kind = 0;
    else if (kind == "peng" || kind == "碰" || kind == "碰牌") claim_kind = 1;
    else {
        if (error) *error = "只支持吃、碰、胡或过。";
        return false;
    }
    // 不拿窗口时的旧标志做硬门（手牌可能在窗口期间被自动同步更新），
    // 统一按当前状态重算；失败时给出具体原因，避免一句“不能吃”让人不知道错在哪。
    if (!CanClaimLocked(player, claim_kind, claim_tile_)) {
        if (claim_kind == 1) {
            if (error) *error = "手里没有两张一样的牌，碰不了这张。";
            return false;
        }
        if (claim_tile_ < 0 || last_player_ < 0) {
            if (error) *error = "现在没有可吃的牌。";
            return false;
        }
        if (player != (last_player_ + 1) % 4) {
            if (error) *error = "吃只能吃上家打出的牌。";
            return false;
        }
        std::array<int, 3> chi{};
        if (!FindChiTiles(hands_[player], claim_tile_, &chi)) {
            if (error) {
                *error = "手里没有能和 " + TileName(claim_tile_, false) +
                         " 组成顺子的两张牌（4+5、5+7、7+8 都可以）。";
            }
            return false;
        }
        if (error) *error = "这张已经不是最新弃牌，吃不了了。";
        return false;
    }
    if (!ApplyClaimLocked(player, claim_kind, claim_from_, claim_tile_)) {
        if (error) *error = "吃碰失败。";
        return false;
    }
    return true;
}

GameView LocalGame::View() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return ViewLocked(my_seat_);
}

GameView LocalGame::ViewFor(int seat) const {
    std::lock_guard<std::mutex> lock(mutex_);
    return ViewLocked(seat);
}

std::string LocalGame::MeldTextLocked(const Meld& meld) const {
    if (!meld.tiles_known) {
        return std::string("吃 ") + TileName(meld.tiles[0], false) + "+2张未知";
    }
    std::string text = meld.is_gang ? "杠 " : (meld.kind == 1 ? "碰 " : "吃 ");
    for (int i = 0; i < 3; ++i) {
        if (i > 0) text += "-";
        text += TileName(meld.tiles[i], false);
    }
    return text;
}

void LocalGame::BuildMeldsLocked(int player, PlayerView* out) const {
    out->melds.clear();
    out->meld_count = static_cast<int>(melds_[player].size());
    for (const auto& meld : melds_[player]) {
        out->melds.push_back(MeldTextLocked(meld));
    }
}

GameView LocalGame::ViewLocked(int seat) const {
    if (type_ == GameType::kPoker && active_) {
        return ViewPokerLocked(seat);
    }
    GameView view;
    view.active = active_;
    view.finished = finished_;
    view.demo = demo_;
    view.type = type_;
    view.my_seat = seat;
    view.current_player = current_player_;
    view.current_name = SeatName(current_player_);
    view.wall_remaining = static_cast<int>(wall_.size());
    view.turn = turn_;
    view.winner = winner_;
    view.result = result_;
    view.my_turn = active_ && current_player_ == seat;
    view.awaiting_discard = waiting_for_discard_;
    view.can_discard = view.my_turn && !finished_ && waiting_for_discard_ && !awaiting_claim_;
    view.can_hu = active_ && !finished_ && current_player_ == seat && waiting_for_discard_ &&
                  CanWinLocked(seat);
    view.awaiting_claim = awaiting_claim_;
    view.can_chi = awaiting_claim_ && claim_from_ >= 0 && seat == my_seat_ && claim_can_chi_;
    view.can_peng = awaiting_claim_ && claim_from_ >= 0 && seat == my_seat_ && claim_can_peng_;
    view.claim_can_hu = awaiting_claim_ && claim_from_ >= 0 && seat == my_seat_ && claim_can_hu_;
    view.claim_can_gang = awaiting_claim_ && claim_from_ >= 0 && seat == my_seat_ &&
                          claim_tile_ >= 0 &&
                          std::count(hands_[seat].begin(), hands_[seat].end(), claim_tile_) >= 3;
    view.claim_from = claim_from_;
    if (claim_tile_ >= 0) {
        view.claim_tile = TileName(claim_tile_, type_ == GameType::kPoker);
    }
    view.last_claimed = last_claimed_;
    view.last_discard_player = last_player_;
    if (last_tile_ >= 0) {
        view.last_discard = TileName(last_tile_, type_ == GameType::kPoker);
    }
    for (int i = 0; i < 4; ++i) {
        view.players[i].name = SeatName(i);
        if (!demo_ && i != seat) {
            int n = 13 - 3 * static_cast<int>(melds_[i].size());
            // 轮到某家出牌（包括刚吃/碰/杠完）时，他手上会多一张待打。
            // 例：吃一副后应显示 11 张，等他报出打了哪张才变 10 张。
            if (current_player_ == i && !awaiting_claim_ && !finished_) n += 1;
            view.players[i].hand_count = std::max(0, n);
        } else {
            view.players[i].hand_count = static_cast<int>(hands_[i].size());
        }
        view.players[i].discards.clear();
        view.players[i].hand.clear();
        // 只暴露自己的暗牌：能看到的只有别家的弃牌和副露。
        // AI 陪玩也一样，看得到别家手牌就是作弊。
        if (i == seat) {
            for (int tile : hands_[i]) {
                view.players[i].hand.push_back(TileName(tile, type_ == GameType::kPoker));
            }
        }
        for (int tile : discards_[i]) {
            view.players[i].discards.push_back(TileName(tile, type_ == GameType::kPoker));
        }
        BuildMeldsLocked(i, &view.players[i]);
    }
    if (seat >= 0 && seat <= 3) {
        view.my_hand = view.players[seat].hand;
    }
    return view;
}

AdviceView LocalGame::Advice() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return AdviceLocked(my_seat_);
}

AdviceView LocalGame::AdviceFor(int seat) const {
    std::lock_guard<std::mutex> lock(mutex_);
    return AdviceLocked(seat);
}

std::string LocalGame::AdvicePrompt() const {
    int seat = 0;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        seat = my_seat_;
    }
    return AdvicePromptFor(seat);
}

std::string LocalGame::AdvicePromptFor(int seat) const {
    std::lock_guard<std::mutex> lock(mutex_);
    if (type_ == GameType::kPoker) {
        return PokerAdvicePromptLocked(seat);
    }
    return MahjongAdvicePromptLocked(seat);
}

AdviceView LocalGame::AdviceLocked(int seat) const {
    if (type_ == GameType::kPoker && active_) {
        return AdvicePokerLocked(seat);
    }
    AdviceView advice;
    if (!active_) {
        advice.action = "尚未开始牌局";
        advice.reason = "点击“开始牌局”或“AI 陪玩”。";
        return advice;
    }
    if (finished_) {
        advice.action = winner_ >= 0 ? "本局已胡" : "本局已结束";
        advice.reason = result_.empty() ? "点击“菜单”重新开始。" : result_;
        return advice;
    }
    if (seat < 0 || seat > 3 || hands_[seat].empty()) {
        advice.action = "等待手牌";
        advice.reason = "还没有读到你的手牌。";
        return advice;
    }
    if (seat == my_seat_ && awaiting_claim_) {
        std::string tile_name = TileName(claim_tile_, false);
        if (claim_can_hu_) {
            advice.action = "建议胡";
            advice.reason = "别家打出 " + tile_name + " 可以成胡；一般先胡，除非你正在追明显更大的牌型且余张足够。";
        } else {
            bool peng_ok = claim_can_peng_ && ShouldClaimLocked(seat, 1, claim_tile_);
            bool chi_ok = claim_can_chi_ && ShouldClaimLocked(seat, 0, claim_tile_);
            if (peng_ok && chi_ok) {
                advice.action = "建议碰或吃";
                advice.reason = "别家打出 " + tile_name + "，碰/吃都能改善牌型；优先选不拆对子、保留进张更多的一边。";
            } else if (peng_ok) {
                advice.action = "建议碰";
                advice.reason = "别家打出 " + tile_name + "，碰后向听数会下降，且不会破坏当前搭子。";
            } else if (chi_ok) {
                advice.action = "建议吃";
                advice.reason = "别家打出 " + tile_name + "，吃后向听数会下降，可以保留两面进张。";
            } else {
                advice.action = "建议过";
                advice.reason = "别家打出 " + tile_name + "，现在吃/碰会拆掉有效搭子或让向听变差，先保持手牌结构。";
            }
            if (claim_can_peng_ && claim_can_chi_) {
                advice.meta = "点下方按钮；不操作时牌局会暂停。";
            }
        }
        advice.meta = advice.meta.empty() ? "点下方按钮；不操作时牌局会暂停。" : advice.meta;
        return advice;
    }
    if (seat == my_seat_ && waiting_for_discard_ && CanWinLocked(seat)) {
        advice.action = "建议胡";
        advice.reason = "当前手牌已经成胡；除非你在追清一色/七对等明显更大的牌型且所需牌还有余张，否则直接胡。";
        advice.meta = "自摸/荣和按牌型自动判断";
        return advice;
    }

    if (type_ == GameType::kPoker) {
        int index = BestPokerDiscard(hands_[seat], nullptr);
        if (index < 0 || index >= static_cast<int>(hands_[seat].size())) {
            advice.action = "暂无建议";
            return advice;
        }
        advice.discard_index = index;
        advice.action = "建议打 " + TileName(hands_[seat][index], true);
        std::vector<int> remain = hands_[seat];
        remain.erase(remain.begin() + index);
        int ranks[13] = {0};
        int suits[4] = {0};
        for (int card : remain) {
            ranks[card % 13]++;
            suits[card / 13]++;
        }
        int pairs = 0;
        int trips = 0;
        for (int count : ranks) {
            if (count == 2) pairs++;
            if (count == 3) trips++;
        }
        int flush = *std::max_element(suits, suits + 4);
        advice.reason = "保留成牌潜力更大的五张：对子/三条优先，其次同花和顺子；不保留断开的单张。";
        advice.meta = "5 张牌 · 对子 " + std::to_string(pairs) + " · 三条 " +
                      std::to_string(trips) + " · 同花 " + std::to_string(flush);
        return advice;
    }

    // ---- 张数门：3n+1 张（13/10/7/4/1）是“等摸牌”，这一步根本没有可打的牌 ----
    // 旧实现不看张数，13 张也会逐张试打：去掉一张变 12 张喂给
    // ShantenFromCounts，公式会少算 1~2 向听，等于给了一个错的建议。
    const int melds_now = static_cast<int>(melds_[seat].size());
    const int hand_now = static_cast<int>(hands_[seat].size());
    const int wait_count = 13 - 3 * melds_now;
    const int play_count = 14 - 3 * melds_now;
    if (hand_now == wait_count) {
        const bool my_turn = (current_player_ == seat);
        std::vector<int> waits;
        CollectWaits(hands_[seat], melds_now, &waits);
        int counts_now[kMahjongKinds];
        CountHand(hands_[seat], counts_now);
        const int shanten = ShantenFromCounts(counts_now, melds_now);
        const std::string size_note = "手牌 " + std::to_string(hand_now) + " 张 · 牌墙 " +
                                      std::to_string(wall_.size()) + " 张";

        advice.action = my_turn ? "轮到你，请摸牌" : "等别家出牌";
        if (!waits.empty()) {
            std::string list;
            int left_total = 0;
            for (size_t i = 0; i < waits.size(); ++i) {
                if (i != 0) list += "、";
                list += TileName(waits[i], false);
                left_total += std::max(0, 4 - CountTileLocked(waits[i]));
            }
            advice.reason = "已听牌：等 " + list + "，还剩约 " +
                            std::to_string(left_total) + " 张。";
        } else if (shanten <= 0) {
            advice.reason = "听牌了，但所等的牌已经现完，可以考虑换听。";
        } else {
            advice.reason = "还差 " + std::to_string(shanten) +
                            " 向听；摸到牌后再给打牌建议。";
        }
        advice.meta = size_note;
        return advice;
    }
    if (hand_now != play_count) {
        advice.action = "手牌张数不对";
        advice.reason = "现在 " + std::to_string(hand_now) + " 张，应为 " +
                        std::to_string(wait_count) + " 或 " + std::to_string(play_count) +
                        " 张（已亮 " + std::to_string(melds_now) + " 组）。先核对再出牌。";
        advice.meta = "张数不对时不给建议，避免按错牌型打牌。";
        return advice;
    }

    struct Candidate {
        int index;
        int tile;
        int shanten;
        int ukeire;
        int danger;
    };
    std::vector<Candidate> candidates;
    std::array<int, 34> all_counts = PublicTileCountsLocked(seat);
    std::vector<int> seen_tiles;
    int exposed = static_cast<int>(melds_[seat].size());
    for (int i = 0; i < static_cast<int>(hands_[seat].size()); ++i) {
        int tile = hands_[seat][i];
        if (std::find(seen_tiles.begin(), seen_tiles.end(), tile) != seen_tiles.end()) continue;
        seen_tiles.push_back(tile);

        std::vector<int> remain = hands_[seat];
        remain.erase(remain.begin() + i);
        int counts[kMahjongKinds];
        CountHand(remain, counts);
        int shanten = ShantenFromCounts(counts, exposed);
        int ukeire = 0;
        for (int t = 0; t < kMahjongKinds; ++t) {
            int visible = std::max(0, 4 - all_counts[t]);
            if (visible <= 0) continue;
            counts[t]++;
            int next = ShantenFromCounts(counts, exposed);
            counts[t]--;
            if (next < shanten) ukeire += visible;
        }
        candidates.push_back({i, tile, shanten, ukeire,
                              DiscardDangerLocked(seat, tile, all_counts)});
    }
    if (candidates.empty()) {
        advice.action = "暂无建议";
        return advice;
    }
    std::sort(candidates.begin(), candidates.end(), [](const Candidate& a, const Candidate& b) {
        if (a.shanten != b.shanten) return a.shanten < b.shanten;
        int score_a = a.ukeire * 5 - a.danger * 4;
        int score_b = b.ukeire * 5 - b.danger * 4;
        if (score_a != score_b) return score_a > score_b;
        return a.danger < b.danger;
    });
    const Candidate& best = candidates.front();
    advice.discard_index = best.index;
    std::string name = TileName(best.tile, false);
    advice.action = "建议打 " + name;

    if (best.danger >= 60) {
        advice.reason = "这张牌危险度较高，附近有对手副露/连续舍牌；如果有同向听且更安全的牌，优先换打。";
    } else if (best.shanten <= 0) {
        advice.reason = "打后已经听牌；优先选择进张最多、且对手舍牌覆盖更多的听牌。";
    } else if (best.shanten <= 2) {
        advice.reason = "接近听牌：这张牌让向听数最低，同时保留两面搭子和对子。";
    } else {
        advice.reason = "向听偏远：先处理真正孤立的牌，保留同花色连续牌和可成对的牌。";
    }
    if (best.ukeire == 0) {
        advice.reason += " 目前没有能降低向听的未见牌，可能需要改追其他牌型。";
    }
    advice.meta = "向听 " + std::to_string(best.shanten) + " · 进张约 " +
                  std::to_string(best.ukeire) + " 张（未见） · 危险度 " +
                  std::to_string(best.danger) + "/100 · 牌墙 " +
                  std::to_string(wall_.size()) + " 张";
    return advice;
}

std::string LocalGame::MahjongAdvicePromptLocked(int seat) const {
    if (!active_) {
        return "当前没有进行中的麻将牌局。请告诉用户先开始牌局或开始 AI 陪玩。";
    }
    if (finished_) {
        return "本局已经结束：" + result_ +
               "。请简短复盘关键原因，不要编造未发生的牌。";
    }
    if (seat < 0 || seat > 3 || hands_[seat].empty()) {
        return "当前座位没有读到有效手牌。请提示用户先用摄像头读手牌或用语音 set_hand，不要凭空给建议。";
    }

    // 同样按张数分派：3n+1 张是等摸牌，不许让模型编一个“打哪张”。
    {
        const int melds_n = static_cast<int>(melds_[seat].size());
        const int hand_n = static_cast<int>(hands_[seat].size());
        const int wait_n = 13 - 3 * melds_n;
        const int play_n = 14 - 3 * melds_n;
        if (hand_n == wait_n) {
            std::vector<int> waits;
            CollectWaits(hands_[seat], melds_n, &waits);
            std::string list;
            int left_total = 0;
            for (size_t i = 0; i < waits.size(); ++i) {
                if (i != 0) list += "、";
                list += TileName(waits[i], false);
                left_total += std::max(0, 4 - CountTileLocked(waits[i]));
            }
            std::string early = "你是 BGA4E 桌面棋牌助手，正在用中文给一位麻将玩家做实战建议。\n";
            early += "【重要】玩家现在手牌 " + std::to_string(hand_n) +
                     " 张，处于“等摸牌”状态，这一步没有可打的牌。\n";
            early += "不要建议打哪张牌。只回答：是不是听牌、在等哪些牌；摸到牌之后我再问你。\n";
            early += "【我的手牌】" + Join(hands_[seat], 20, false) + "\n";
            if (!waits.empty()) {
                early += "【已听牌】等 " + list + "，约剩 " + std::to_string(left_total) + " 张\n";
            } else {
                early += "【未听牌】告诉玩家还差几步，并让他先摸牌。\n";
            }
            early += "【牌墙】剩余 " + std::to_string(wall_.size()) + " 张\n";
            return early;
        }
        if (hand_n != play_n) {
            return "玩家手牌是 " + std::to_string(hand_n) + " 张，应为 " +
                   std::to_string(wait_n) + " 或 " + std::to_string(play_n) +
                   " 张（已亮 " + std::to_string(melds_n) +
                   " 组）。请让用户先核对或重读手牌，不要在这时候给打牌建议。";
        }
    }

    const auto public_counts = PublicTileCountsLocked(seat);
    std::string prompt;
    prompt += "你是 BGA4E 桌面棋牌助手，正在用中文给一位麻将玩家做实战建议。\n";
    prompt += "只使用下面列出的公开事实，不要臆造未出现的牌，不要把对手暗牌说成已知。\n";
    prompt += "目标：在保证不点炮/不便宜对手的前提下，选择让胡牌成功率最高的打法。\n\n";

    prompt += "【按这个顺序推理（心里走一遍，别念出来）】\n";
    prompt += "1. 先看四家弃牌：谁在打哪一门？那一门对他相对安全。\n";
    prompt += "2. 再看四家副露：谁亮得多、在收哪一门？亮得多的家接近听牌，他的同色牌是危险牌。\n";
    prompt += "3. 看我的手牌路线：哪门最多、对子几个、门清还是副露，决定追速度还是做大牌。\n";
    prompt += "4. 最后在候选弃牌里选：向听最低、进张最多，同时危险度可以接受的那张。\n";
    prompt += "5. 如果首选牌危险度高，明确说“这张可能点炮”，并给出替代牌。\n\n";

    prompt += "【牌局】\n";
    prompt += "你是" + std::string(SeatName(seat)) + "；当前轮到" +
              SeatName(current_player_) + "；牌墙剩余 " + std::to_string(wall_.size()) +
              " 张；本局已进行 " + std::to_string(turn_) + " 巡。\n";
    if (last_tile_ >= 0) {
        prompt += "最近出牌：" + std::string(SeatName(last_player_)) + " 打出 " +
                  TileName(last_tile_, false) + "。\n";
    }

    prompt += "【我的手牌】\n" + Join(hands_[seat], 20, false) + "\n";
    prompt += "【我的副露】\n";
    if (melds_[seat].empty()) {
        prompt += "无（门清）\n";
    } else {
        for (const auto& meld : melds_[seat]) {
            prompt += MeldTextLocked(meld) + "\n";
        }
    }

    prompt += "【我的手牌路线】\n";
    prompt += HandShapeHintLocked(seat) + "\n";

    prompt += "【四家弃牌】\n";
    for (int p = 0; p < 4; ++p) {
        prompt += std::string(SeatName(p)) + "：" +
                  (discards_[p].empty() ? "无" : Join(discards_[p], 40, false)) + "\n";
    }
    prompt += "【四家副露】\n";
    for (int p = 0; p < 4; ++p) {
        prompt += std::string(SeatName(p)) + "：";
        if (melds_[p].empty()) {
            prompt += "无";
        } else {
            for (size_t i = 0; i < melds_[p].size(); ++i) {
                if (i > 0) prompt += "；";
                const auto& meld = melds_[p][i];
                prompt += MeldTextLocked(meld);
            }
        }
        prompt += "\n";
    }

    prompt += "【对手画像】\n";
    prompt += OpponentProfileLocked(seat) + "\n";

    prompt += "【公开牌张统计：已见/4】\n";
    prompt += TileCountsTextLocked(public_counts) + "\n";
    prompt += "说明：对手手牌和牌墙不可见；未见的牌不等于一定在牌墙，可能已被对手握在手里。\n";

    struct Candidate {
        int tile;
        int shanten;
        int ukeire;
        int danger;
    };
    std::vector<Candidate> candidates;
    std::vector<int> seen_tiles;
    int exposed = static_cast<int>(melds_[seat].size());
    for (int i = 0; i < static_cast<int>(hands_[seat].size()); ++i) {
        int tile = hands_[seat][i];
        if (std::find(seen_tiles.begin(), seen_tiles.end(), tile) != seen_tiles.end()) continue;
        seen_tiles.push_back(tile);
        std::vector<int> remain = hands_[seat];
        remain.erase(remain.begin() + i);
        int counts[kMahjongKinds];
        CountHand(remain, counts);
        int shanten = ShantenFromCounts(counts, exposed);
        int ukeire = 0;
        for (int t = 0; t < kMahjongKinds; ++t) {
            int visible = std::max(0, 4 - public_counts[t]);
            if (visible <= 0) continue;
            counts[t]++;
            int next = ShantenFromCounts(counts, exposed);
            counts[t]--;
            if (next < shanten) ukeire += visible;
        }
        candidates.push_back(
            {tile, shanten, ukeire, DiscardDangerLocked(seat, tile, public_counts)});
    }
    std::sort(candidates.begin(), candidates.end(), [](const Candidate& a, const Candidate& b) {
        if (a.shanten != b.shanten) return a.shanten < b.shanten;
        int score_a = a.ukeire * 5 - a.danger * 4;
        int score_b = b.ukeire * 5 - b.danger * 4;
        if (score_a != score_b) return score_a > score_b;
        return a.danger < b.danger;
    });

    prompt += "【候选弃牌（按向听、进张、危险度排序）】\n";
    for (size_t i = 0; i < candidates.size() && i < 6; ++i) {
        const auto& c = candidates[i];
        prompt += "- " + TileName(c.tile, false) + "：打后向听 " +
                  std::to_string(c.shanten) + "，进张约 " + std::to_string(c.ukeire) +
                  " 张，剩余" +
                  std::to_string(std::max(0, 4 - public_counts[c.tile])) + "｜";
        if (c.danger >= 60) {
            prompt += "危险偏高：";
        } else if (c.danger >= 30) {
            prompt += "中等风险：";
        } else {
            prompt += "比较安全：";
        }
        prompt += DangerReasonLocked(seat, c.tile, public_counts) + "\n";
    }

    if (awaiting_claim_) {
        prompt += "【当前必须抉择】\n";
        prompt += "别家刚打出 " + TileName(claim_tile_, false) + "；";
        prompt += std::string("可胡=") + (claim_can_hu_ ? "是" : "否") +
                  "，可碰=" + (claim_can_peng_ ? "是" : "否") +
                  "，可吃=" + (claim_can_chi_ ? "是" : "否") + "。\n";
        if (claim_can_hu_) {
            prompt += "胡牌优先级最高；只有明显更大的牌型且余张足够时才考虑不胡。\n";
        } else {
            prompt += "请判断吃/碰是否拆掉有效搭子，是否让向听变差；不划算就过。\n";
        }
    } else if (waiting_for_discard_ && CanWinLocked(seat)) {
        prompt += "【当前必须抉择】已经自摸成胡；一般直接胡。\n";
    } else {
        prompt += "【当前必须抉择】请从候选弃牌中选一张打出。\n";
    }

    AdviceView local = AdviceLocked(seat);
    prompt += "\n【规则引擎初判（仅作参考，可推翻）】\n";
    prompt += local.action;
    if (!local.reason.empty()) prompt += "；" + local.reason;
    if (!local.meta.empty()) prompt += "；" + local.meta;
    prompt += "\n\n【回答要求】\n";
    prompt += "1. 先一句话说危险：这几张里哪张可能点炮、点给谁，为什么（例如“别家已有万子副露，八万危险”）。\n";
    prompt += "2. 再给明确动作：“打X”，不要含糊。\n";
    prompt += "3. 然后说明打完后的进张和下一步目标（例如“还差一步听牌，进张 12 张”）。\n";
    prompt += "4. 有更安全的替代就说出来，没有就直说“安全牌里没有更好的”。\n";
    prompt += "5. 中文口语，90 字以内（屏幕上最多三行），适合语音播报。\n";
    prompt += "6. 禁止空话：“综合来看”“建议谨慎”“根据牌型”“注意防守”这类不要出现。\n";
    return prompt;
}

std::string LocalGame::PokerAdvicePromptLocked(int seat) const {
    (void)seat;
    if (!active_ || poker_.hands[0].empty()) {
        return "当前没有进行中的扑克牌局。请提示用户先开始牌局。";
    }
    if (poker_.awaiting_opp_hand) {
        return "亮牌阶段：双方手牌都要报。请让用户说“我的是 …，对家的是 …”，各 5 张；报完我比较大小并说明原因。";
    }
    static const char* names[] = {"高牌", "一对", "两对", "三条", "顺子",
                                  "同花", "葫芦", "四条", "同花顺", "五条"};
    auto eval = BestPokerEvalFromHand(poker_.hands[0]);
    std::string prompt;
    prompt += "你是 BGA4E 桌面棋牌助手，正在给一位两人 Cabo 扑克玩家做实战建议。\n";
    prompt += "只使用下面的事实，不要臆造对手暗牌。\n\n";
    prompt += "【牌局】\n";
    prompt += "第 " + std::to_string(poker_.round) + " 轮；你 " +
              std::to_string(poker_.scores[0]) + " 分，对手 " +
              std::to_string(poker_.scores[1]) + " 分；先到 10 分获胜。\n";
    prompt += "牌墙剩余 " + std::to_string(poker_.wall.size()) + " 张；对手手牌 " +
              std::to_string(poker_.hands[1].size()) + " 张。\n";
    prompt += "你的手牌：" + Join(poker_.hands[0], 10, true) + "\n";
    if (eval[0] >= 0 && eval[0] < 10) {
        prompt += std::string("当前最佳五张：") + names[eval[0]] + "（同类型比较值 " +
                  std::to_string(eval[1]) + "）。\n";
    }
    if (!poker_.discards.empty()) {
        prompt += "弃牌堆顶：" + TileName(poker_.discards.back(), true) + "。\n";
    }
    prompt += "当前轮到：" + std::string(poker_.current == 0 ? "你" : "对手") + "；";
    prompt += poker_.awaiting_draw ? "等待抽牌。\n" : "等待弃牌。\n";
    if (poker_.cabo_by >= 0) {
        prompt += std::string("已经有人喊 Cabo：") +
                  (poker_.cabo_by == 0 ? "你" : "对手") + "，本回合后亮牌。\n";
    }

    if (poker_.current == 0 && poker_.awaiting_draw) {
        prompt += "【可选动作】盲抽一张，或拿弃牌堆顶；也可以喊 Cabo。\n";
        if (!poker_.discards.empty()) {
            auto with_top = poker_.hands[0];
            with_top.push_back(poker_.discards.back());
            auto top_eval = BestPokerEvalFromHand(with_top);
            prompt += "拿弃牌顶后的最佳牌型：" +
                      std::string(top_eval[0] >= 0 && top_eval[0] < 10 ? names[top_eval[0]]
                                                                      : "未知") +
                      "。\n";
        }
        prompt += "Cabo 规则：喊了之后对手再走一回合，然后亮牌；赢 +2，输则对方 +2。\n";
    } else if (poker_.current == 0 && poker_.awaiting_discard) {
        int idx = ChoosePokerDiscardLocked(0);
        if (idx >= 0 && idx < static_cast<int>(poker_.hands[0].size())) {
            prompt += "规则引擎建议弃：" + TileName(poker_.hands[0][idx], true) + "。\n";
        }
    }

    AdviceView local = AdvicePokerLocked(0);
    prompt += "\n【规则引擎初判（仅作参考）】\n" + local.action;
    if (!local.reason.empty()) prompt += "；" + local.reason;
    if (!local.meta.empty()) prompt += "；" + local.meta;
    prompt += "\n\n【回答要求】\n";
    prompt += "1. 明确说：盲抽、拿弃牌顶、弃哪张、是否喊 Cabo。\n";
    prompt += "2. 结合当前牌型、牌墙剩余、对手手牌数和 Cabo 分值说明理由。\n";
    prompt += "3. 中文口语化，80 字以内。\n";
    return prompt;
}

std::string LocalGame::StateText() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return StateTextLocked(my_seat_);
}

std::string LocalGame::StateTextFor(int seat) const {
    std::lock_guard<std::mutex> lock(mutex_);
    return StateTextLocked(seat);
}

std::string LocalGame::StateTextLocked(int seat) const {
    if (!active_) {
        return "当前没有进行中的牌局。点击“开始牌局”或“AI 陪玩”即可开局。";
    }
    if (type_ == GameType::kPoker) {
        std::string text = "这是离线扑克 Cabo 牌局，第 " + std::to_string(poker_.round) +
                           " 轮，你 " + std::to_string(poker_.scores[0]) + " 分，对手 " +
                           std::to_string(poker_.scores[1]) + " 分。当前轮到" +
                           (poker_.current == 0 ? "你" : "对手") + "。";
        if (poker_.round_over) {
            text += "本轮结束：" + poker_.result + "。";
        } else {
            text += poker_.awaiting_discard ? "请弃一张牌。" : "请摸牌或拿弃牌堆顶。";
        }
        text += "你的手牌是：" + Join(poker_.hands[0], 8, true) + "。";
        if (!poker_.discards.empty()) {
            text += "弃牌堆顶是：" + TileName(poker_.discards.back(), true) + "。";
        }
        return text;
    }
    std::string text = "这是离线" + std::string(TypeName(type_)) + "牌局，你坐在" +
                       SeatName(seat) + "。当前轮到" + SeatName(current_player_) +
                       "，牌墙还有 " + std::to_string(wall_.size()) + " 张。";
    if (finished_) {
        text += "本局已经结束。";
    }
    if (seat >= 0 && seat <= 3) {
        text += "我的手牌是：" + Join(hands_[seat], 14, type_ == GameType::kPoker) + "。";
        if (!melds_[seat].empty()) {
            text += "已副露：";
            for (const auto& meld : melds_[seat]) {
                text += MeldTextLocked(meld);
                text += "；";
            }
        }
    }
    if (last_tile_ >= 0) {
        text += "最近出牌：" + std::string(SeatName(last_player_)) + "打了" +
                TileName(last_tile_, type_ == GameType::kPoker) + "。";
    }
    std::string discard_text;
    for (int i = 0; i < 4; ++i) {
        if (discards_[i].empty()) continue;
        discard_text += std::string(SeatName(i)) + "：" +
                        Join(discards_[i], 8, type_ == GameType::kPoker) + "；";
    }
    if (!discard_text.empty()) {
        text += "各家弃牌：" + discard_text;
    }
    return text;
}

std::string LocalGame::AdviceText() const {
    std::lock_guard<std::mutex> lock(mutex_);
    AdviceView advice = AdviceLocked(my_seat_);
    std::string text = advice.action;
    if (!advice.reason.empty()) {
        text += " " + advice.reason;
    }
    if (!advice.meta.empty()) {
        text += " " + advice.meta;
    }
    return text;
}

std::string LocalGame::AdviceTextFor(int seat) const {
    std::lock_guard<std::mutex> lock(mutex_);
    AdviceView advice = AdviceLocked(seat);
    std::string text = advice.action;
    if (!advice.reason.empty()) {
        text += " " + advice.reason;
    }
    if (!advice.meta.empty()) {
        text += " " + advice.meta;
    }
    return text;
}
