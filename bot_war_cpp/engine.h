// Bộ não của bot:
//  1. Planner  : tìm chuỗi Vùng bao đáng xây nhất theo hệ số điểm (tường / ô trống / lâu đài) trên công sức bỏ ra.
//  2. policy   : luật chọn nước nhanh cho MỘT đội (xây theo kế hoạch, vá tường, phá tường địch, xây lấp).
//  3. Engine   : chơi thử tới trước nhiều lượt, cả hai đội đều dùng policy, để chọn kế hoạch rồi cải thiện từng thợ.
#pragma once

#include <atomic>
#include <chrono>
#include <cmath>
#include <functional>
#include <memory>
#include <thread>

#include "sim.h"

namespace ww {

typedef std::chrono::steady_clock Clock;

struct Rng {
    uint64_t s;
    explicit Rng(uint64_t seed = 1) : s(seed * 0x9E3779B97F4A7C15ull + 0x1234567ull) {}
    uint32_t next() {
        s ^= s << 13, s ^= s >> 7, s ^= s << 17;
        return (uint32_t)(s >> 32);
    }
    float f() { return (float)(next() >> 8) * (1.0f / 16777216.0f); }
    int below(int n) { return (int)(((uint64_t)next() * (uint64_t)n) >> 32); }
};

// Điểm hơn địch có thêm khi đội t bao kín ô c. Điểm chỉ tính ở thế trận cuối ván, nên đất hở của mình
// (đang có điểm nhưng địch có thể bao đè) cũng đáng được khép lại: phần `prot` giá trị ô.
inline float encloseGain(const Map& m, const State& s, int t, int c, float prot) {
    const float v = (float)m.cellValue(c);
    float g = !s.mine(t, c) ? v : s.lab[t][c] == 1 ? prot * v : 0.0f;
    if (m.keepOpen && (s.open[c] >> (1 - t) & 1) && s.lab[1 - t][c] == 1) g += v;  // cướp đất hở của địch
    return g;
}

// ================================ Kế hoạch ================================
struct Region {
    std::vector<int> in, ring;  // ô bên trong, vòng tường cần có
};
typedef std::vector<Region> Plan;

struct Shape {
    int a, b;
    std::vector<int> in, ring;  // độ lệch so với ô góc trên trái
};

inline const std::vector<Shape>& shapes() {
    static const std::vector<Shape> all = [] {
        std::vector<Shape> r;
        for (int a = 1; a <= 7; a++)
            for (int b = 1; b <= 7; b++)
                for (int cut = 0; cut <= (std::min(a, b) - 1) / 2 + (std::min(a, b) > 3 ? 1 : 0); cut++) {
                    bool g[11][11] = {};
                    for (int y = 0; y < b; y++)
                        for (int x = 0; x < a; x++) {
                            int u = std::min(x, a - 1 - x), v = std::min(y, b - 1 - y);
                            g[y + 1][x + 1] = u + v >= cut;
                        }
                    Shape s{a, b, {}, {}};
                    for (int y = 0; y < b + 2; y++)
                        for (int x = 0; x < a + 2; x++) {
                            int off = (y - 1) * STRIDE + x - 1;
                            if (g[y][x]) s.in.push_back(off);
                            else if ((y && g[y - 1][x]) || g[y + 1][x] || (x && g[y][x - 1]) || g[y][x + 1]) s.ring.push_back(off);
                        }
                    r.push_back(s);
                }
        return r;
    }();
    return all;
}

struct PlanParam {
    float travel;   // trọng số quãng đường tới vùng
    float enemy;    // né vùng gần địch hơn mình
    int maxCells;   // số ô bên trong tối đa
    float size;     // phạt vòng tường dài (lâu xong, dễ bị cản)
};

// Danh mục mọi vùng bao mẫu của một sân. Lâu đài nằm trên đường tường (không xây được) thì được
// nuốt luôn vào bên trong, nên các cụm lâu đài đều có vùng bao hợp lệ.
struct Catalog {
    std::vector<Region> all;

    static bool close(const Map& m, Region& r) {  // từ r.in tính r.ring; false nếu chạm mép sân
        uint8_t mark[CELLS] = {};
        for (int c : r.in) mark[c] = 1;
        r.ring.clear();
        for (size_t i = 0; i < r.in.size(); i++) {
            const int c = r.in[i];
            if (m.edge[c] || m.st[c] == OUT) return false;
            for (int d : ORTH) {
                const int q = c + DI[d];
                if (mark[q]) continue;
                mark[q] = 2;
                if (m.st[q] == CASTLE) mark[q] = 1, r.in.push_back(q);
                else r.ring.push_back(q);
            }
        }
        return true;
    }

    explicit Catalog(const Map& m) {
        std::vector<uint64_t> seen;
        for (const Shape& q : shapes())
            for (int y = 1; y + q.b < m.H; y++)
                for (int x = 1; x + q.a < m.W; x++) {
                    Region r;
                    for (int d : q.in) r.in.push_back(cellOf(x, y) + d);
                    if (!close(m, r) || r.in.size() > 36) continue;
                    all.push_back(std::move(r));
                    seen.push_back(key(all.back()));
                }
        // bỏ các vùng trùng nhau sau khi nuốt lâu đài
        std::vector<int> id(all.size());
        for (size_t i = 0; i < id.size(); i++) id[i] = (int)i;
        std::sort(id.begin(), id.end(), [&](int a, int b) { return seen[a] != seen[b] ? seen[a] < seen[b] : a < b; });
        std::vector<Region> u;
        for (size_t i = 0; i < id.size(); i++)
            if (!i || seen[id[i]] != seen[id[i - 1]]) u.push_back(std::move(all[id[i]]));
        all.swap(u);
    }

    static uint64_t key(const Region& r) {
        uint64_t h = 0;
        for (int c : r.in) {
            uint64_t z = (uint64_t)(c + 1) * 0x9E3779B97F4A7C15ull;
            z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
            h += z ^ (z >> 27);
        }
        return h;
    }
};

class Planner {
public:
    Planner(const Map& m, const State& s, int t, const Catalog& cat, float prot = 0.25f) : m(m), s(s), t(t) {
        for (int c : m.cells) {
            int me = 99, op = 99;
            for (int i = 0; i < m.n; i++) {
                me = std::min(me, dist(c, s.pos[t][i]));
                op = std::min(op, dist(c, s.pos[1 - t][i]));
            }
            base.dMe[c] = me, base.dOp[c] = op;
            const bool own = s.wall[c] == t + 1;
            base.gain[c] = own ? 0 : encloseGain(m, s, t, c, prot);
            base.need[c] = own ? 0 : s.wall[c] == 2 - t ? 2 : 1;
            base.ring[c] = own ? 0 : (float)m.cw - (s.mine(t, c) ? (float)m.cellValue(c) : 0);
        }
        // Mỗi (ô tâm, cỡ vùng) chỉ giữ ứng viên tốt nhất: ít mà vẫn trải khắp sân.
        std::vector<int> slot(CELLS * 4, -1);
        auto offer = [&](const Region& r) {
            Cand c{&r, 0, 0, 0, 0};
            if (!eval(c, base)) return;
            const size_t z = r.in.size();
            int& k = slot[(size_t)r.in[z / 2] * 4 + (z <= 4 ? 0 : z <= 10 ? 1 : z <= 20 ? 2 : 3)];
            if (k < 0) k = (int)cands.size(), cands.push_back(c);
            else if (c.gain * (cands[k].need + 2) > cands[k].gain * (c.need + 2)) cands[k] = c;
        };
        for (const Region& r : cat.all) offer(r);
        grow();
        for (const Region& r : grown) offer(r);
    }

    Plan make(const PlanParam& p) const {
        Plan plan;
        std::vector<Cand> cs = cands;
        Field f = base;
        const int left = std::max(1, (m.turns - s.turn + 1) / 2);
        const float budget = 1.3f * (float)(left * m.n);
        float used = 0;
        while (used < budget && plan.size() < 16) {
            const Cand* best = nullptr;
            float bs = 0, bc = 0;
            for (const Cand& c : cs) {
                if (c.gain <= 0 || (int)c.r->in.size() > p.maxCells) continue;
                const float work = 1.6f * c.need + 0.5f, cost = work + p.travel * (float)c.me;
                if ((float)c.me + work / (float)std::min(m.n, 4) > (float)left) continue;  // không kịp xong
                float g = c.gain / (1.0f + p.size * c.need);
                if (c.op < c.me) g /= 1.0f + p.enemy * (float)(c.me - c.op);
                if (g / cost > bs) bs = g / cost, best = &c, bc = work;
            }
            if (!best) break;
            const Region& q = *best->r;
            bool touched[CELLS] = {};
            for (int c : q.in) {
                touched[c] = true, f.gain[c] = 0;
                if (f.need[c]) f.ring[c] = (float)(m.cw - m.cellValue(c));  // sau này xây lên đây là mất ô
            }
            for (int c : q.ring) touched[c] = true, f.gain[c] = 0, f.ring[c] = 0, f.need[c] = 0;
            plan.push_back(q);
            used += bc;
            for (Cand& c : cs) {
                if (c.gain <= 0) continue;
                bool hit = false;
                for (int z : c.r->ring) hit |= touched[z];
                for (int z : c.r->in) hit |= touched[z];
                if (hit) eval(c, f);
            }
        }
        return plan;
    }

private:
    struct Cand {
        const Region* r;
        float need, gain;
        int me, op;
    };
    struct Field {
        float gain[CELLS] = {};  // lợi khi ô nằm trong vùng bao
        float ring[CELLS] = {};  // lợi khi ô thành tường (âm nếu phá mất đất của mình)
        float need[CELLS] = {};  // số hành động để ô thành tường
        int dMe[CELLS] = {}, dOp[CELLS] = {};
    };
    const Map& m;
    const State& s;
    int t;
    Field base;
    std::vector<Cand> cands;
    std::vector<Region> grown;

    static int dist(int a, int b) { return std::max(std::abs(cellX(a) - cellX(b)), std::abs(cellY(a) - cellY(b))); }

    static bool eval(Cand& c, const Field& f) {
        float need = 0, gain = 0;
        int me = 99, op = 99;
        for (int z : c.r->ring)
            if (f.need[z] > 0) need += f.need[z], gain += f.ring[z], me = std::min(me, f.dMe[z]), op = std::min(op, f.dOp[z]);
        for (int z : c.r->in) gain += f.gain[z];
        c.need = need, c.gain = need > 0 ? gain : 0, c.me = me, c.op = op;
        return c.gain > 0;
    }

    // Vùng mọc động: từ mỗi lâu đài chưa chiếm, lần lượt nuốt thêm ô làm tỉ lệ điểm / công tốt nhất.
    // Tận dụng tường sẵn có nên tự ghép nối các vùng và các cụm lâu đài cạnh nhau.
    void grow() {
        for (int seed : m.cells) {
            if (m.st[seed] != CASTLE || base.gain[seed] <= 0 || m.edge[seed]) continue;
            Region cur;
            cur.in = {seed};
            if (!Catalog::close(m, cur)) continue;
            for (int step = 0; step < 10 && cur.in.size() < 30; step++) {
                grown.push_back(cur);
                // Nuốt ô q: q rời vòng tường, các ô kề mới của q vào vòng tường.
                bool mark[CELLS] = {};
                for (int c : cur.in) mark[c] = true;
                for (int c : cur.ring) mark[c] = true;
                Cand now{&cur, 0, 0, 0, 0};
                eval(now, base);
                int pick = -1;
                float bs = -1e9f;
                for (int q : cur.ring) {
                    if (m.edge[q]) continue;
                    float need = now.need - base.need[q], gain = (now.need > 0 ? now.gain : 0) - base.ring[q] + base.gain[q];
                    for (int d : ORTH) {
                        const int z = q + DI[d];
                        if (mark[z]) continue;
                        if (m.st[z] == CASTLE) gain += base.gain[z], need += 1.5f;
                        else need += base.need[z], gain += base.ring[z];
                    }
                    const float v = gain / (1.6f * need + 3.0f);
                    if (v > bs) bs = v, pick = q;
                }
                if (pick < 0) break;
                Region n;
                n.in = cur.in, n.in.push_back(pick);
                if (!Catalog::close(m, n)) break;
                cur = std::move(n);
            }
        }
    }
};

// ================================ Policy ================================
struct PolicyParam {
    float attack = 0.35f;  // phần giá trị vùng địch được tính khi phá thủng
    float noise = 0.0f;
    float fill = 0.5f;     // xây lấp lấy điểm tường
    float reach = -0.5f;   // cộng vào quãng đường khi chia giá trị: âm thì ưu tiên việc ở gần
    float prot = 0.25f;    // giá trị của việc khép lại đất hở của mình
    float guard = 0.0f;    // mức ưu tiên cản vùng địch sắp khép (0 = bỏ qua)
    uint32_t raiders = 0;  // bitmask thợ chuyên phá: ưu tiên cản điểm địch hơn là xây thêm
};

// threats: các vùng địch có khả năng khép trong vài lượt tới (kế hoạch dự đoán của địch).
inline void policy(const Map& m, const State& s, int t, const Plan& plan, const PolicyParam& pp, Rng& rng, Action* out,
                   const Plan* threats = nullptr) {
    const uint8_t own = (uint8_t)(t + 1), opp = (uint8_t)(2 - t);
    const int left = std::max(1, (m.turns - s.turn + 1) / 2);  // số lượt còn lại của đội t, kể cả lượt này
    float bv[CELLS] = {}, dv[CELLS] = {};
    bool planned[CELLS] = {};
    float maxV = 0;
    for (const Region& r : plan) {
        int need = 0;
        for (int c : r.ring) need += s.wall[c] == own ? 0 : s.wall[c] == opp ? 2 : 1;
        for (int c : r.in) planned[c] = true;
        if (!need || need > left * m.n) continue;
        float g = 0;
        for (int c : r.in)
            if (s.wall[c] != own) g += encloseGain(m, s, t, c, pp.prot);
        float v = g / (float)need;
        if (pp.noise > 0) v *= 1.0f + pp.noise * (rng.f() - 0.5f);
        for (int c : r.ring)
            if (s.wall[c] == opp) dv[c] += v;
            else if (!s.wall[c]) bv[c] += v;
    }
    // Vùng kín của địch nằm trong vùng kín của mình: phá thủng là địch mất phần chung, còn mình giữ nguyên.
    std::vector<float> shared(s.val[1 - t].size(), 0.0f);
    if (m.keepOpen)
        for (int c : m.cells)
            if (s.closed(t, c) && s.closed(1 - t, c)) shared[s.lab[1 - t][c]] += (float)m.cellValue(c);
    const float endBoost = left <= 3 ? 1.0f : pp.attack;
    const float fill = pp.fill * (float)m.cw;
    for (int c : m.cells) {
        if (s.wall[c] == opp) {
            float v = (float)m.cw;
            bool leak = m.edge[c];
            int seen[4], k = 0;
            for (int d : ORTH) {
                int l = s.lab[1 - t][c + DI[d]];
                if (l == 1) leak = true;
                else if (l >= 2 && std::find(seen, seen + k, l) == seen + k) seen[k++] = l;
            }
            if (leak)
                for (int j = 0; j < k; j++) v += m.keepOpen ? shared[seen[j]] : endBoost * (float)s.val[1 - t][seen[j]];
            dv[c] += v;
        } else if (!s.wall[c] && m.st[c] != CASTLE) {
            if (s.mine(t, c)) bv[c] += (float)(m.cw - m.cellValue(c));  // xây trong lãnh thổ của mình: mất ô
            else if (bv[c] > 0) bv[c] += (float)m.cw;
            else if (!planned[c]) bv[c] += fill;
        }
        maxV = std::max(maxV, std::max(bv[c], dv[c]));
    }

    // Cản vùng địch SẮP khép: phá một ô tường đã có, hoặc xây chặn vào ô còn thiếu của vòng tường.
    // (Vùng đã khép rồi thì phá không làm địch mất điểm nên không tính.) Giá trị cao khi vùng lớn và gần xong.
    struct Threat { const Region* r; float v; };
    Threat th[16];
    int nth = 0;
    if (pp.guard > 0 && threats)
        for (const Region& r : *threats) {
            int need = 0;
            for (int c : r.ring) need += s.wall[c] == opp ? 0 : s.wall[c] == own ? 2 : 1;
            if (!need || need > 2 * m.n || need > left * m.n || nth == 16) continue;
            float g = 0;
            for (int c : r.in)
                if (s.wall[c] != opp) g += encloseGain(m, s, 1 - t, c, 0.0f);
            const float v = pp.guard * g / (float)(need + 1);
            if (v <= (float)m.cw) continue;
            th[nth++] = {&r, v};
        }
    auto addThreat = [&](const Threat& h, float sign) {
        for (int c : h.r->ring) {
            if (s.wall[c] == opp) dv[c] += sign * h.v;
            else if (!s.wall[c] && m.st[c] != CASTLE) bv[c] += sign * h.v;
            maxV = std::max(maxV, std::max(bv[c], dv[c]));
        }
    };
    for (int k = 0; k < nth; k++) addThreat(th[k], 1.0f);

    // Tổng giá trị quanh mỗi chỗ đứng: dùng để dừng tìm đường sớm.
    float around[CELLS], maxAround = 0;
    for (int c : m.cells) {
        float x = 0;
        for (int e : ORTH) x += std::max(0.0f, std::max(bv[c + DI[e]], dv[c + DI[e]]));
        around[c] = x, maxAround = std::max(maxAround, x);
    }

    int order[MAXM];
    for (int i = 0; i < m.n; i++) order[i] = i;
    if (pp.noise > 0)
        for (int i = m.n - 1; i > 0; i--) std::swap(order[i], order[rng.below(i + 1)]);
    if (nth) {  // thợ gần mối đe dọa lớn nhất được chọn việc trước
        int top = 0;
        for (int k = 1; k < nth; k++) if (th[k].v > th[top].v) top = k;
        int dist[MAXM];
        for (int i = 0; i < m.n; i++) {
            dist[i] = 99;
            for (int c : th[top].r->ring)
                dist[i] = std::min(dist[i], std::max(std::abs(cellX(c) - cellX(s.pos[t][i])), std::abs(cellY(c) - cellY(s.pos[t][i]))));
        }
        std::swap(order[0], *std::min_element(order, order + m.n, [&](int a, int b) { return dist[a] < dist[b]; }));
    }
    bool reserved[CELLS] = {};
    for (int oi = 0; oi < m.n; oi++) {
        const int i = order[oi], src = s.pos[t][i];
        const bool raider = pp.raiders >> i & 1;
        const float kb = raider ? 0.2f : 1.0f, kd = raider ? 3.0f : 1.0f;
        uint8_t firstDir[CELLS];
        uint8_t seen[CELLS] = {};
        int queue[CELLS], qh = 0, qt = 0, depth[CELLS];
        queue[qt++] = src, seen[src] = 1, depth[src] = 0, firstDir[src] = 0;
        float best = 0;
        int bestCell = -1;
        while (qh < qt) {
            const int c = queue[qh++], d = depth[c];
            const float d1 = (float)(d + 1) + pp.reach;
            if (d >= left || best * (d1 + 3) >= 4.0f * maxV * kd || best * d1 >= maxAround * kd) break;
            const bool useful = around[c] * kd > best * d1;
            float v[4];
            int k = 0;
            if (useful) for (int e : ORTH) {
                const int q = c + DI[e];
                if (m.st[q] == OUT) continue;
                float x = s.wall[q] == opp ? kd * dv[q] : kb * bv[q];
                if (s.wall[q] != opp && s.occ[q] && !(s.occ[q] == s.occ[src] && d > 0)) x *= d ? 0.3f : 0.0f;
                if (x > 0) {
                    int j = k++;
                    while (j > 0 && v[j - 1] < x) v[j] = v[j - 1], j--;
                    v[j] = x;
                }
            }
            float sum = 0;
            for (int j = 0; j < k && d + j < left; j++) {
                sum += v[j];
                float r = sum / ((float)(d + j + 1) + pp.reach);
                if (r > best) best = r, bestCell = c;
            }
            for (int e = 1; e <= 8; e++) {
                const int q = c + DI[e];
                if (seen[q] || m.st[q] == OUT || m.st[q] == POND || s.wall[q] == opp) continue;
                if (d == 0 && (s.occ[q] || reserved[q])) continue;
                seen[q] = 1, depth[q] = d + 1, firstDir[q] = d ? firstDir[c] : (uint8_t)e;
                queue[qt++] = q;
            }
        }
        out[i] = {STAY, 0};
        if (bestCell < 0) continue;
        if (bestCell == src) {
            float bx = 0;
            for (int e : ORTH) {
                const int q = src + DI[e];
                if (m.st[q] == OUT) continue;
                bool des = s.wall[q] == opp;
                float x = des ? kd * dv[q] : s.occ[q] ? 0 : kb * bv[q];
                if (x > bx) bx = x, out[i] = {des ? DESTROY : BUILD, e};
            }
            if (out[i].type != STAY) {
                int q = src + DI[out[i].dir];
                // phá xong thì đồng đội kề bên có thể xây ngay trong cùng lượt
                if (out[i].type == BUILD) bv[q] = 0;
                else dv[q] = 0;
            }
        } else {
            out[i] = {MOVE, firstDir[bestCell]};
            reserved[src + DI[out[i].dir]] = true;
        }
        for (int k = 0; k < nth; k++) {  // mỗi mối đe dọa chỉ cần một thợ; ai thuận lợi nhất lượt này thì nhận
            bool taken = false;
            for (int c : th[k].r->ring)
                for (int e : ORTH) taken |= c == bestCell + DI[e];
            if (taken) addThreat(th[k], -1.0f), th[k--] = th[--nth];
        }
        for (int e : ORTH) bv[bestCell + DI[e]] *= 0.15f, dv[bestCell + DI[e]] *= 0.15f;
    }
}

// ================================ Engine ================================
struct EngineConfig {
    int ms = 1000;          // thời gian nghĩ
    int threads = 1;
    int horizon = 12;       // số lượt (cả hai đội) chơi thử tới trước
    bool improve = true;    // cải thiện từng thợ bằng chơi thử
    float partial = 0.5f;   // giá trị việc dở ở cuối tầm nhìn
    float tau = 6.0f;       // sau tau lượt của mình thì giá trị việc dở còn khoảng 37%
    uint64_t seed = 1;
    float guard = 0.8f;     // mức cản vùng địch sắp khép cao nhất được đem ra thử
    float fill = 0.5f, reach = -0.5f, prot = 0.25f, early = 0.0f;
    float lead = 0;         // điểm đang dẫn từ ván trước của cùng trận
    float winScale = 0;     // > 0: chấm theo khả năng THẮNG thay vì hiệu điểm thô
    bool roles = true;      // thử cả phương án giữ vài thợ chuyên phá
};

struct EngineInfo {
    int plans = 0, rollouts = 0, changed = 0, raiders = 0;
    bool guard = false;
    float value = 0;
};

class Engine {
public:
    std::shared_ptr<Catalog> catalog;  // danh mục vùng của sân, dựng một lần
    Plan last;  // kế hoạch đang theo, giữ giữa các lượt để không đổi ý liên tục

    // Chọn hành động cho đội 0. Yêu cầu s.toMove() == 0.
    std::vector<Action> choose(const Map& m, const State& s, const EngineConfig& cfg, EngineInfo* info = nullptr) {
        const auto t0 = Clock::now();
        deadline = t0 + std::chrono::milliseconds(cfg.ms);
        rolls = 0;
        if (!catalog) catalog = std::make_shared<Catalog>(m);
        std::vector<Plan> mine, theirs;
        if (!last.empty()) mine.push_back(last);
        {
            Planner a(m, s, 0, *catalog, cfg.prot), b(m, s, 1, *catalog, cfg.prot);
            static const PlanParam ps[] = {{1.0f, 0.15f, 14, 0.05f}, {1.0f, 0.15f, 5, 0.0f},   {1.0f, 0.15f, 36, 0.05f},
                                           {0.4f, 0.0f, 20, 0.02f},  {2.5f, 0.3f, 9, 0.03f}, {0.5f, 0.15f, 36, 0.0f}};
            for (const PlanParam& p : ps) {
                mine.push_back(a.make(p));
                if (Clock::now() - t0 > std::chrono::milliseconds(cfg.ms / 3)) break;
            }
            theirs.push_back(b.make(ps[0]));
            theirs.push_back(b.make(ps[2]));
        }
        // --- Bước 1: chọn kế hoạch bằng chơi thử ---
        std::vector<Cand> cands;
        const std::vector<uint32_t> squads = raidSquads(m, s, cfg.roles);
        for (int k = 0; k < (int)mine.size(); k++)
            for (int j = 0; j < (int)squads.size() + 1; j++) {
                if (k > 2 && j > 1) continue;  // kế hoạch phụ chỉ thử vài cách phân vai
                if (j == 1 && cfg.guard <= 0 && m.keepOpen) continue;
                Cand c;
                c.plan = k, c.attack = j ? 0.9f : 0.35f, c.raiders = j ? squads[j - 1] : 0, c.guard = j ? cfg.guard : 0;
                Rng r(cfg.seed);
                PolicyParam pp;
                pp.attack = c.attack, pp.raiders = c.raiders, pp.fill = cfg.fill, pp.reach = cfg.reach, pp.prot = cfg.prot, pp.guard = c.guard;
                policy(m, s, 0, mine[k], pp, r, c.act, &theirs[0]);
                cands.push_back(c);
            }
        auto evalAll = [&](std::vector<Cand>& cs, int seeds) { return evaluate(m, s, cfg, mine, theirs, cs, seeds); };
        size_t best = 0;
        for (int seeds : {4, 8, 16}) {  // loại dần phương án kém
            if (!evalAll(cands, seeds)) break;
            std::stable_sort(cands.begin(), cands.end(), [](const Cand& a, const Cand& b) { return a.mean() > b.mean(); });
            if (cands.size() > 2) cands.resize(std::max<size_t>(2, cands.size() / 3));
        }
        Cand cur = cands[best];
        // --- Bước 2: thử thay hành động của từng thợ, giữ thay đổi nếu tốt hơn rõ ---
        int changed = 0;
        if (cfg.improve) {
            // Lặp tới khi hết giờ; vòng nào không đổi được gì thì tăng số lần chơi thử để soi kỹ hơn.
            int mult = 1;
            while (mult <= 8 && !timeUp()) {
                bool any = false;
                for (int i = 0; i < m.n && !timeUp(); i++) {
                    std::vector<Cand> alt(1, cur);
                    alt[0].clear();
                    for (const Action& a : legal(m, s, i)) {
                        if (a.type == cur.act[i].type && a.dir == cur.act[i].dir) continue;
                        Cand c = cur;
                        c.clear();
                        c.act[i] = a;
                        alt.push_back(c);
                    }
                    if (!evalAll(alt, 6 * mult)) break;
                    std::stable_sort(alt.begin() + 1, alt.end(), [](const Cand& a, const Cand& b) { return a.mean() > b.mean(); });
                    if (alt.size() > 4) alt.resize(4);
                    if (!evalAll(alt, 18 * mult)) break;
                    size_t bi = 0;
                    for (size_t j = 1; j < alt.size(); j++)
                        if (alt[j].mean() > alt[bi].mean() && better(alt[j], alt[0])) bi = j;
                    if (bi) cur = alt[bi], any = true, changed++;
                }
                if (!any) mult *= 2;
            }
        }
        last = mine[cur.plan];
        if (info) info->plans = (int)mine.size(), info->rollouts = rolls, info->changed = changed, info->value = cur.mean(), info->raiders = popcount(cur.raiders), info->guard = cur.guard > 0;
        return std::vector<Action>(cur.act, cur.act + m.n);
    }

    static std::vector<Action> legal(const Map& m, const State& s, int i) {
        std::vector<Action> r{{STAY, 0}};
        const int c = s.pos[0][i];
        for (int d = 1; d <= 8; d++) {
            int q = c + DI[d];
            if (m.st[q] == OUT) continue;
            if (m.st[q] != POND && s.wall[q] != 2 && !s.occ[q]) r.push_back({MOVE, d});
            if (d % 2) continue;
            if (m.st[q] != CASTLE && !s.wall[q] && !s.occ[q]) r.push_back({BUILD, d});
            if (s.wall[q]) r.push_back({DESTROY, d});
        }
        return r;
    }

private:
    static int popcount(uint32_t x) {
        int n = 0;
        for (; x; x &= x - 1) n++;
        return n;
    }

    // Các cách chọn thợ đi phá: không ai, 1 thợ, một nửa, tất cả (ưu tiên thợ gần tường/thợ địch nhất).
    static std::vector<uint32_t> raidSquads(const Map& m, const State& s, bool roles) {
        std::vector<uint32_t> r{0};
        if (!roles) return r;
        std::vector<std::pair<int, int>> near;
        for (int i = 0; i < m.n; i++) {
            int best = 999;
            for (int c : m.cells)
                if (s.wall[c] == 2 || s.occ[c] > MAXM)
                    best = std::min(best, std::max(std::abs(cellX(c) - cellX(s.pos[0][i])), std::abs(cellY(c) - cellY(s.pos[0][i]))));
            near.push_back({best, i});
        }
        std::sort(near.begin(), near.end());
        uint32_t mask = 0;
        for (int i = 0; i < m.n; i++) {
            mask |= 1u << near[i].second;
            if (i == 0 || i + 1 == m.n / 2 || i + 1 == m.n) r.push_back(mask);
        }
        return r;
    }

    struct Cand {
        Action act[MAXM] = {};
        int plan = 0;
        float attack = 0.35f, guard = 0;
        uint32_t raiders = 0;
        std::vector<float> v;  // kết quả theo từng hạt giống (chung hạt giống giữa các phương án)
        void clear() { v.clear(); }
        float mean() const {
            float t = 0;
            for (float x : v) t += x;
            return v.empty() ? -1e30f : t / (float)v.size();
        }
    };
    Clock::time_point deadline;
    std::atomic<int> rolls{0};

    bool timeUp() const { return Clock::now() >= deadline; }

    static bool better(const Cand& a, const Cand& b) {
        size_t n = std::min(a.v.size(), b.v.size());
        if (n < 2) return false;
        double s = 0, q = 0;
        for (size_t i = 0; i < n; i++) {
            double d = a.v[i] - b.v[i];
            s += d, q += d * d;
        }
        double mean = s / (double)n, var = std::max(0.0, q / (double)n - mean * mean);
        return mean > 0.7 * std::sqrt(var / (double)n) + 1e-6;
    }

    // Tăng số lần chơi thử của mỗi phương án lên `seeds`. false nếu hết giờ (kết quả dở dang bị bỏ).
    bool evaluate(const Map& m, const State& s, const EngineConfig& cfg, const std::vector<Plan>& mine,
                  const std::vector<Plan>& theirs, std::vector<Cand>& cs, int seeds) {
        struct Job { int c, k; };
        std::vector<Job> jobs;
        std::vector<size_t> old;
        for (Cand& c : cs) old.push_back(c.v.size());
        for (int k = 0; k < seeds; k++)
            for (int c = 0; c < (int)cs.size(); c++)
                if (k >= (int)old[c]) jobs.push_back({c, k});
        for (Cand& c : cs) c.v.resize(std::max(c.v.size(), (size_t)seeds));
        std::atomic<size_t> next{0};
        std::atomic<bool> cut{false};
        auto work = [&] {
            while (true) {
                size_t j = next++;
                if (j >= jobs.size()) return;
                if (timeUp()) { cut = true; return; }
                Cand& c = cs[jobs[j].c];
                int k = jobs[j].k;
                c.v[k] = rollout(m, s, cfg, mine[c.plan], theirs[k % theirs.size()], c, cfg.seed * 1000 + (uint64_t)k);
                rolls++;
            }
        };
        std::vector<std::thread> pool;
        for (int i = 1; i < cfg.threads; i++) pool.emplace_back(work);
        work();
        for (auto& th : pool) th.join();
        if (cut)
            for (size_t i = 0; i < cs.size(); i++) cs[i].v.resize(old[i]);
        return !cut;
    }

    // Giá trị việc dở của đội t: mỗi thợ nhận một vùng, giá trị giảm theo số lượt còn phải đi và xây.
    static float pending(const Map& m, const State& s, int t, const Plan& plan, float tau) {
        const int left = (m.turns - s.turn) / 2;
        const uint8_t own = (uint8_t)(t + 1);
        float v[16][MAXM];
        int n = 0;
        for (const Region& g : plan) {
            if (n == 16) break;
            int need = 0, dist[MAXM];
            float gain = 0;
            std::fill(dist, dist + m.n, 99);
            for (int c : g.ring) {
                if (s.wall[c] == own) continue;
                need += s.wall[c] ? 2 : 1;
                gain += (float)m.cw - (s.mine(t, c) ? (float)m.cellValue(c) : 0.0f);
                for (int i = 0; i < m.n; i++)
                    dist[i] = std::min(dist[i], std::max(std::abs(cellX(c) - cellX(s.pos[t][i])), std::abs(cellY(c) - cellY(s.pos[t][i]))));
            }
            if (!need) continue;
            for (int c : g.in)
                if (s.wall[c] != own) gain += encloseGain(m, s, t, c, 0.0f);
            if (gain <= 0) continue;
            for (int i = 0; i < m.n; i++) {
                const int turns = std::max(0, dist[i] - 1) + need;
                v[n][i] = turns > left ? 0.0f : gain * std::exp(-(float)turns / tau);
            }
            n++;
        }
        float sum = 0;
        bool busy[MAXM] = {}, used[16] = {};
        for (int k = 0; k < m.n; k++) {
            int bg = -1, bi = -1;
            float best = 0;
            for (int g = 0; g < n; g++)
                for (int i = 0; i < m.n && !used[g]; i++)
                    if (!busy[i] && v[g][i] > best) best = v[g][i], bg = g, bi = i;
            if (bg < 0) break;
            sum += best, used[bg] = busy[bi] = true;
        }
        return sum;
    }

    static float rollout(const Map& m, const State& s0, const EngineConfig& cfg, const Plan& mine, const Plan& theirs,
                         const Cand& c, uint64_t seed) {
        State s = s0;
        Rng rng(seed);
        PolicyParam p[2];
        p[0].attack = c.attack, p[1].attack = seed % 3 == 0 ? 0.9f : 0.35f;
        p[0].raiders = c.raiders;
        for (PolicyParam& q : p) q.fill = cfg.fill, q.reach = cfg.reach, q.prot = cfg.prot;
        p[0].guard = c.guard, p[1].guard = seed & 1 ? cfg.guard : 0;
        p[0].noise = 0.3f, p[1].noise = 0.6f;
        apply(m, s, 0, c.act);
        const int end = std::min(m.turns, s0.turn + cfg.horizon);
        float early = (float)(s.score[0] - s.score[1]);
        int cnt = 1;
        Action a[MAXM];
        while (s.turn < end) {
            int t = s.toMove();
            policy(m, s, t, t ? theirs : mine, p[t], rng, a, t ? &mine : &theirs);
            apply(m, s, t, a);
            early += (float)(s.score[0] - s.score[1]), cnt++;
        }
        float v = (float)(s.score[0] - s.score[1]);
        if (end < m.turns) v += cfg.partial * (pending(m, s, 0, mine, cfg.tau) - pending(m, s, 1, theirs, cfg.tau));
        v += cfg.early * early / (float)cnt;  // điểm không cộng dồn theo lượt nên mặc định bằng 0
        // Mục tiêu là hơn điểm đối thủ: điểm quanh mốc hòa đáng giá hơn điểm khi đã thắng/thua xa.
        if (cfg.winScale > 0) v = cfg.winScale * std::tanh((v + cfg.lead) / cfg.winScale) + 0.1f * v;
        return v;
    }
};

}  // namespace ww
