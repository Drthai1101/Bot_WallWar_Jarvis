// Mô phỏng luật Bot WallWar: áp dụng hành động, tính lãnh thổ và điểm. Không phụ thuộc Windows/mạng.
#pragma once

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <vector>

#include "model.h"

namespace ww {

// Lưới có viền 1 ô: idx = (y + 1) * STRIDE + (x + 1). Viền mang st = OUT.
constexpr int STRIDE = 27, CELLS = 27 * 27, MAXM = 16;
enum : uint8_t { LAND = 0, OUT = 3 };  // cùng thang với POND = 1, CASTLE = 2
inline constexpr int DI[9] = {0, -STRIDE - 1, -STRIDE, -STRIDE + 1, 1, STRIDE + 1, STRIDE, STRIDE - 1, -1};
inline constexpr int ORTH[4] = {2, 4, 6, 8};

inline int cellOf(int x, int y) { return (y + 1) * STRIDE + x + 1; }
inline int cellX(int c) { return c % STRIDE - 1; }
inline int cellY(int c) { return c / STRIDE - 1; }

// Phần không đổi trong ván.
struct Map {
    int W = 0, H = 0, n = 0, turns = 0;
    int cw = 1, ct = 1, cc = 1;  // hệ số tường, ô lãnh thổ, lâu đài
    uint8_t st[CELLS];
    bool edge[CELLS];
    std::vector<int> cells, edges;
    // true: vùng bao bị hở vẫn giữ "lãnh thổ mở" như chữ trong đề; server thật chạy đúng như vậy (ván 101, 2026-12-26).
    bool keepOpen = true;

    void init(int w, int h) {
        W = w, H = h;
        std::fill(st, st + CELLS, (uint8_t)OUT);
        std::fill(edge, edge + CELLS, false);
        cells.clear(), edges.clear();
        for (int y = 0; y < h; y++)
            for (int x = 0; x < w; x++) {
                int c = cellOf(x, y);
                st[c] = LAND;
                cells.push_back(c);
                if (x == 0 || y == 0 || x == w - 1 || y == h - 1) edge[c] = true, edges.push_back(c);
            }
    }
    int cellValue(int c) const { return ct + (st[c] == CASTLE ? cc : 0); }
};

struct State {
    int turn = 0;               // số lượt đã xong
    int first = 0;              // đội chơi các lượt lẻ (0 = mình, 1 = địch)
    uint8_t wall[CELLS] = {};   // 0 không, 1 tường đội 0, 2 tường đội 1
    uint8_t occ[CELLS] = {};    // 0 trống, 1 + đội * MAXM + i
    int pos[2][MAXM] = {};
    int16_t lab[2][CELLS] = {};  // 0 = tường mình/ngoài sân, 1 = hở, >= 2 = mã vùng kín của đội
    std::vector<int> val[2];     // val[đội][mã vùng] = điểm của vùng đó
    uint8_t open[CELLS] = {};    // bitmask lãnh thổ mở (chỉ dùng khi keepOpen)
    int score[2] = {0, 0};

    int toMove() const { return (turn & 1) ? 1 - first : first; }
    bool closed(int t, int c) const { return lab[t][c] >= 2; }
    bool mine(int t, int c) const { return lab[t][c] >= 2 || (open[c] >> t & 1); }
};

// Tính lại vùng kín của đội t từ tường hiện có.
inline void relabel(const Map& m, State& s, int t) {
    int16_t* L = s.lab[t];
    std::memset(L, 0, sizeof(s.lab[t]));
    const uint8_t own = (uint8_t)(t + 1);
    int st[CELLS], n = 0;
    for (int c : m.edges)
        if (s.wall[c] != own) L[c] = 1, st[n++] = c;
    auto fill = [&](int16_t id, int& v) {
        while (n) {
            int c = st[--n];
            v += m.cellValue(c);
            for (int d : ORTH) {
                int q = c + DI[d];
                if (m.st[q] != OUT && !L[q] && s.wall[q] != own) L[q] = id, st[n++] = q;
            }
        }
    };
    int dummy = 0;
    fill(1, dummy);
    s.val[t].assign(2, 0);
    for (int c : m.cells)
        if (!L[c] && s.wall[c] != own) {
            int16_t id = (int16_t)s.val[t].size();
            int v = 0;
            L[c] = id, st[n++] = c;
            fill(id, v);
            s.val[t].push_back(v);
        }
}

inline void rescore(const Map& m, State& s) {
    s.score[0] = s.score[1] = 0;
    for (int c : m.cells)
        if (s.wall[c]) s.score[s.wall[c] - 1] += m.cw;
    for (int t = 0; t < 2; t++) {
        for (int v : s.val[t]) s.score[t] += v;
        if (m.keepOpen)
            for (int c : m.cells)
                if ((s.open[c] >> t & 1) && s.lab[t][c] == 1) s.score[t] += m.cellValue(c);
    }
}

inline void refresh(const Map& m, State& s) {
    relabel(m, s, 0), relabel(m, s, 1);
    rescore(m, s);
}

// Áp dụng một lượt của đội t. acts có m.n phần tử. ok (nếu có) nhận kết quả thành công từng thợ.
inline void apply(const Map& m, State& s, int t, const Action* acts, bool* ok = nullptr) {
    const uint8_t own = (uint8_t)(t + 1);
    bool good[MAXM] = {}, changed[2] = {false, false};
    uint8_t before[CELLS];
    if (m.keepOpen)
        for (int c : m.cells) before[c] = (uint8_t)((s.mine(0, c) ? 1 : 0) | (s.mine(1, c) ? 2 : 0));
    int tgt[MAXM];
    bool valid[MAXM];
    for (int i = 0; i < m.n; i++) {
        const Action& a = acts[i];
        bool dirOk = a.type == MOVE ? (a.dir >= 1 && a.dir <= 8)
                                    : (a.type == BUILD || a.type == DESTROY) && a.dir >= 2 && a.dir <= 8 && a.dir % 2 == 0;
        tgt[i] = dirOk ? s.pos[t][i] + DI[a.dir] : s.pos[t][i];
        valid[i] = dirOk && m.st[tgt[i]] != OUT;
        good[i] = a.type == STAY;
    }
    uint8_t removed[MAXM];
    for (int i = 0; i < m.n; i++) removed[i] = acts[i].type == DESTROY && valid[i] ? s.wall[tgt[i]] : 0;
    for (int i = 0; i < m.n; i++)
        if (removed[i]) good[i] = true, changed[removed[i] - 1] = true, s.wall[tgt[i]] = 0;
    for (int i = 0; i < m.n; i++)
        if (acts[i].type == BUILD && valid[i]) {
            int c = tgt[i];
            if (m.st[c] == CASTLE || s.occ[c] || s.wall[c] == 3 - own) continue;
            good[i] = true;
            if (!s.wall[c]) s.wall[c] = own, changed[t] = true;
        }
    for (int i = 0; i < m.n; i++) {
        if (acts[i].type != MOVE || !valid[i]) continue;
        int c = tgt[i];
        bool can = m.st[c] != POND && s.wall[c] != 3 - own && !s.occ[c];
        for (int j = 0; j < m.n && can; j++) can = j == i || acts[j].type != MOVE || !valid[j] || tgt[j] != c;
        good[i] = can;
    }
    for (int i = 0; i < m.n; i++)
        if (acts[i].type == MOVE && good[i]) {
            s.occ[s.pos[t][i]] = 0;
            s.pos[t][i] = tgt[i];
        }
    for (int i = 0; i < m.n; i++) s.occ[s.pos[t][i]] = (uint8_t)(1 + t * MAXM + i);
    s.turn++;
    if (ok) std::copy(good, good + m.n, ok);
    if (!changed[0] && !changed[1]) return;
    for (int k = 0; k < 2; k++)
        if (changed[k]) relabel(m, s, k);
    if (m.keepOpen)
        for (int c : m.cells) {
            uint8_t o = 0;
            for (int k = 0; k < 2; k++)
                if ((before[c] >> k & 1) && s.lab[k][c] == 1 && !s.wall[c] && !s.closed(1 - k, c)) o |= (uint8_t)(1 << k);
            s.open[c] = o;
        }
    rescore(m, s);
}

}  // namespace ww
