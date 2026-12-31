// Chiến thuật của đội. Phần tính toán nằm trong engine.h (tìm kiếm) và sim.h (luật).
#include "strategy.h"

#include <map>

#include "engine.h"

using namespace ww;

namespace {

struct Session {
    Map m;
    Engine engine;
    bool ready = false;
    State seen;           // trạng thái lần gần nhất nhận từ server
    bool hasSeen = false;
};
std::map<long long, Session> sessions;

void initMap(Session& s, const GameInfo& g, const Board& b) {
    if (s.ready) return;
    s.m.init(b.width, b.height);
    for (int c : s.m.cells) s.m.st[c] = (uint8_t)b.structures[cellY(c)][cellX(c)];
    s.m.turns = g.turns;
    s.m.cw = g.bonusWall, s.m.ct = g.bonusTerritory, s.m.cc = g.bonusCastle;
    s.m.n = (int)my_masons(b).size();
    s.ready = true;
}

State toState(Session& ss, const GameInfo& g, const Board& b, int turn) {
    Map& m = ss.m;
    State s;
    s.turn = turn, s.first = g.first ? 0 : 1;
    for (int c : m.cells) {
        const int x = cellX(c), y = cellY(c), k = b.masons[y][x];
        if (!b.walls.empty()) s.wall[c] = (uint8_t)b.walls[y][x];
        if (k && std::abs(k) <= m.n) {
            const int t = k > 0 ? 0 : 1, i = std::abs(k) - 1;
            s.pos[t][i] = c, s.occ[c] = (uint8_t)(1 + t * MAXM + i);
        }
    }
    refresh(m, s);
    if (!b.territories.empty()) {
        for (int c : m.cells) {
            const int v = b.territories[cellY(c)][cellX(c)];
            for (int t = 0; t < 2; t++)
                if ((v >> t & 1) && s.lab[t][c] == 1) s.open[c] |= (uint8_t)(1 << t);
            if (s.open[c] && !m.keepOpen) {
                m.keepOpen = true;
                printf("CHÚ Ý: server vẫn giữ lãnh thổ đã hở ở (%d, %d) -> chuyển sang luật lãnh thổ mở như trong đề\n", cellX(c), cellY(c));
            }
        }
        if (m.keepOpen) rescore(m, s);
    }
    return s;
}

}  // namespace

std::vector<Action> decide(const GameInfo& game, const Board& board, int turn, int ms, int lead, std::string* note) {
    Session& ss = sessions[game.id];
    initMap(ss, game, board);
    State s = toState(ss, game, board, turn);
    const int now = s.score[0] - s.score[1];
    if (s.toMove() == 1) {  // lượt địch: đoán nước của địch bằng policy
        Rng rng(1);
        Action a[MAXM];
        if (!ss.engine.catalog) ss.engine.catalog = std::make_shared<Catalog>(ss.m);
        policy(ss.m, s, 1, Planner(ss.m, s, 1, *ss.engine.catalog).make({1.0f, 0.15f, 14, 0.05f}), PolicyParam(), rng, a);
        apply(ss.m, s, 1, a);
    }
    EngineConfig cfg;
    cfg.ms = ms;
    cfg.threads = std::max(1, std::min(6, (int)std::thread::hardware_concurrency() / 2));
    cfg.seed = (uint64_t)turn + 1;
    cfg.lead = (float)lead;
    EngineInfo info;
    std::vector<Action> r = ss.engine.choose(ss.m, s, cfg, &info);
    if (note)
        *note = "hiệu điểm " + std::to_string(now) + ", dự báo " + std::to_string((int)info.value) + ", thợ phá " +
                std::to_string(info.raiders) + (info.guard ? ", có cản vùng địch sắp khép" : "") + ", chơi thử " + std::to_string(info.rollouts);
    return r;
}

std::string verify_rules(const GameInfo& game, const Board& board, int turn, const std::vector<TurnLog>& logs) {
    Session& ss = sessions[game.id];
    initMap(ss, game, board);
    const Map& m = ss.m;
    State now = toState(ss, game, board, turn);
    std::string bad;
    if (!board.territories.empty())
        for (int c : m.cells) {
            const int v = board.territories[cellY(c)][cellX(c)];
            for (int t = 0; t < 2 && bad.empty(); t++)
                if (now.closed(t, c) && !(v >> t & 1))
                    bad = "ô (" + std::to_string(cellX(c)) + "," + std::to_string(cellY(c)) + ") mô phỏng là lãnh thổ, server thì không";
        }
    if (ss.hasSeen && ss.seen.turn < turn) {
        State p = ss.seen;
        for (const TurnLog& l : logs) {
            if (l.turn != p.turn + 1 || l.turn > turn || (int)l.actions.size() != m.n) continue;
            bool ok[MAXM] = {};
            const int t = p.toMove();
            apply(m, p, t, l.actions.data(), ok);
            for (int i = 0; i < m.n && bad.empty(); i++)
                if (ok[i] != l.ok[i])
                    bad = "lượt " + std::to_string(l.turn) + " đội " + (t ? "địch" : "mình") + " thợ " + std::to_string(i + 1) + " type " +
                          std::to_string(l.actions[i].type) + " dir " + std::to_string(l.actions[i].dir) + ": server " +
                          (l.ok[i] ? "thành công" : "thất bại") + ", mô phỏng ngược lại";
        }
        if (p.turn == turn)
            for (int c : m.cells)
                if (bad.empty() && (p.wall[c] != now.wall[c] || p.occ[c] != now.occ[c]))
                    bad = "tường/thợ ở (" + std::to_string(cellX(c)) + "," + std::to_string(cellY(c)) + ") khác server";
    }
    ss.seen = now, ss.hasSeen = true;
    return bad;
}
