// Cho hai cấu hình bot đấu nhau trên sân ngẫu nhiên (không cần mạng), mỗi sân 2 ván đổi bên.
// Dùng: arena.exe <A> <B> <số sân> [ms mỗi lượt] [hạt giống] [luồng]
// Bot: rival (đối thủ luyện tập, rival.h) | random | greedy (policy, không chơi thử) | full, kèm tùy chọn sau dấu phẩy, ví dụ "full,h=50,part=0.2":
//   plan=1 chỉ chọn kế hoạch, noroles=1 không phân vai phá, win=0.1 chấm theo khả năng thắng, h tầm nhìn, part giá trị vùng dở
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <string>

#include "engine.h"
#include "rival.h"
#ifdef OLD_ENGINE  // bản engine cũ (namespace v1) để so sánh: thêm -DOLD_ENGINE='"duong/dan/engine_v1.h"'
#include OLD_ENGINE
#endif
using namespace ww;

static State flip(const State& s) {
    State r = s;
    r.first = 1 - s.first;
    for (int c = 0; c < CELLS; c++) {
        if (s.wall[c]) r.wall[c] = (uint8_t)(3 - s.wall[c]);
        if (s.occ[c]) r.occ[c] = (uint8_t)(s.occ[c] <= MAXM ? s.occ[c] + MAXM : s.occ[c] - MAXM);
        r.open[c] = (uint8_t)((s.open[c] & 1) << 1 | s.open[c] >> 1);
    }
    for (int i = 0; i < MAXM; i++) std::swap(r.pos[0][i], r.pos[1][i]);
    std::swap(r.lab[0], r.lab[1]);
    std::swap(r.val[0], r.val[1]);
    std::swap(r.score[0], r.score[1]);
    return r;
}

static void gen(Map& m, State& s, uint64_t seed) {
    Rng r(seed + 77);
    for (int i = 0; i < 20; i++) r.next();
    m.init(11 + r.below(15), 11 + r.below(15));
    m.n = 2 + r.below(5);
    m.turns = 60 + 2 * r.below(71);
    if (r.below(2)) m.cw = 10, m.ct = 30, m.cc = 100;
    else m.cw = 1 + r.below(20), m.ct = 10 + r.below(50), m.cc = 30 + r.below(71);
    if (seed % 4 == 0) {  // 1/4 số sân là map thật A17
        static const char* A17[17] = {
            ".................", "..~....~.~....~..", ".~~.....~.....~~.", "...C~.C...C.~C...", "...~~~..C..~~~...", "....~C..~..C~....",
            "...C..~...~..C...", ".~.....C.C.....~.", "..~.C~..~..~C.~..", ".~.....C.C.....~.", "...C..~...~..C...", "....~C..~..C~....",
            "...~~~..C..~~~...", "...C~.C...C.~C...", ".~~.....~.....~~.", "..~....~.~....~..", "................."};
        m.init(17, 17);
        for (int c : m.cells) {
            char ch = A17[cellY(c)][cellX(c)];
            m.st[c] = (uint8_t)(ch == '~' ? 1 : ch == 'C' ? 2 : 0);
        }
        m.n = 4, m.turns = 100, m.cw = 10, m.ct = 30, m.cc = 100;
    }
    const int area = m.W * m.H;
    auto pick = [&] { return m.cells[r.below(area)]; };
    auto mirror = [&](int c, int k) {
        int x = cellX(c), y = cellY(c);
        return cellOf(k & 1 ? m.W - 1 - x : x, k & 2 ? m.H - 1 - y : y);
    };
    if (seed % 4) {
        const int ponds = area / 6 + r.below(area / 10), castles = area / 12 + r.below(area / 24);
        for (int i = 0; i < ponds + castles; i += 4) {
            int c = pick();
            for (int k = 0; k < 4; k++) m.st[mirror(c, k)] = i < ponds ? POND : CASTLE;
        }
    }
    for (int i = 0; i < m.n; i++) {
        int c, o;
        do c = pick(), o = mirror(c, 3); while (c == o || m.st[c] != LAND || s.occ[c] || s.occ[o]);
        s.pos[0][i] = c, s.occ[c] = (uint8_t)(1 + i);
        s.pos[1][i] = o, s.occ[o] = (uint8_t)(1 + MAXM + i);
    }
    refresh(m, s);
}

struct Player {
    std::string kind;
    int ms;
    Engine e;
    rv::Rival rival;
#ifdef OLD_ENGINE
    v1::Engine old;
#endif
    Plan plan;
    int age = 0;
    long rolls = 0, calls = 0;
    // Đọc tùy chọn dạng "full,h=50,win=0.1"
    float opt(const std::string& key, float def) const {
        size_t p = ("," + kind + ",").find("," + key + "=");
        return p == std::string::npos ? def : (float)atof(kind.c_str() + p + key.size() + 1);
    }
    std::vector<Action> act(const Map& real, const State& now, uint64_t seed) {
        Map m = real;
        State s = now;
        if (opt("old", 0) > 0) {  // tin nhầm luật "hở là mất"
            m.keepOpen = false;
            std::fill(s.open, s.open + CELLS, (uint8_t)0);
            refresh(m, s);
        }
        std::vector<Action> a(m.n);
        Rng r(seed);
        if (kind == "random") {
            for (int i = 0; i < m.n; i++) {
                auto l = Engine::legal(m, s, i);
                a[i] = l[r.below((int)l.size())];
            }
        } else if (kind == "greedy") {
            if (age++ % 5 == 0) {
                if (!e.catalog) e.catalog = std::make_shared<Catalog>(m);
                plan = Planner(m, s, 0, *e.catalog).make({1.0f, 0.15f, 14, 0.05f});
            }
            policy(m, s, 0, plan, PolicyParam(), r, a.data());
        } else if (kind == "rival") {
            a = rival.choose(m, s, ms, seed);
#ifdef OLD_ENGINE
        } else if (kind == "v1") {
            v1::EngineConfig c;
            c.ms = ms, c.seed = seed;
            v1::EngineInfo info;
            a = old.choose(m, s, c, &info);
            rolls += info.rollouts, calls++;
#endif
        } else {
            EngineConfig c;
            c.fill = opt("fill", c.fill), c.reach = opt("reach", c.reach), c.prot = opt("prot", c.prot), c.guard = opt("guard", c.guard), c.early = opt("early", c.early);
            c.ms = ms, c.seed = seed;
            c.improve = opt("plan", 0) == 0, c.roles = opt("noroles", 0) == 0;
            c.winScale = opt("win", 0) * (float)(m.W * m.H * m.ct);
            c.horizon = (int)opt("h", (float)c.horizon), c.partial = opt("part", c.partial);
            EngineInfo info;
            a = e.choose(m, s, c, &info);
            rolls += info.rollouts, calls++;
        }
        return a;
    }
};

int main(int argc, char** argv) {
    if (argc < 4) { printf("arena.exe A B so_san [ms] [seed] [luong]\n"); return 2; }
    std::string A = argv[1], B = argv[2];
    int maps = atoi(argv[3]), ms = argc > 4 ? atoi(argv[4]) : 50, seed0 = argc > 5 ? atoi(argv[5]) : 1;
    int threads = argc > 6 ? atoi(argv[6]) : 4;
    std::atomic<int> next{0};
    std::atomic<long> rolls{0}, calls{0};
    std::mutex mu;
    int win = 0, draw = 0, loss = 0;
    double sa = 0, sb = 0, share = 0;
    auto work = [&] {
        for (int k; (k = next++) < maps;) {
            int tot[2] = {0, 0};
            std::string line;
            Map m;
            for (int g = 0; g < 2; g++) {
                State s;
                gen(m, s, (uint64_t)(seed0 + k));
                s.first = g;
                Player p[2] = {{A, ms}, {B, ms}};
                while (s.turn < m.turns) {
                    int t = s.toMove();
                    uint64_t sd = (uint64_t)(seed0 + k) * 1000 + (uint64_t)s.turn;
                    auto a = p[t].act(m, t ? flip(s) : s, sd);
                    apply(m, s, t, a.data());
                }
                if (p[0].calls) rolls += p[0].rolls, calls += p[0].calls;
                tot[0] += s.score[0], tot[1] += s.score[1];
                line += " " + std::to_string(s.score[0]) + "-" + std::to_string(s.score[1]);
            }
            std::lock_guard<std::mutex> lk(mu);
            (tot[0] > tot[1] ? win : tot[0] < tot[1] ? loss : draw)++;
            sa += tot[0], sb += tot[1], share += (double)tot[0] / std::max(1, tot[0] + tot[1]);
            printf("san %d %dx%d tho %d luot %d he so %d/%d/%d:%s\n", seed0 + k, m.W, m.H, m.n, m.turns, m.cw, m.ct, m.cc, line.c_str());
        }
    };
    std::vector<std::thread> pool;
    for (int i = 0; i < threads; i++) pool.emplace_back(work);
    for (auto& t : pool) t.join();
    printf("%s vs %s: thang %d hoa %d thua %d | diem TB %.0f - %.0f | ti le diem %.3f | choi thu/luot %ld\n", A.c_str(), B.c_str(), win, draw, loss,
           sa / maps, sb / maps, share / maps, calls ? rolls / calls : 0);
}
