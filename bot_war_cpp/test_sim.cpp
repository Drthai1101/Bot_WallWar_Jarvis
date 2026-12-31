// Kiểm thử luật trong sim.h theo các hình của đề. Chạy: g++ -O2 -std=c++17 test_sim.cpp -o test_sim.exe && ./test_sim.exe
#include <cstdio>
#include <string>

#include "sim.h"
using namespace ww;

static int fails = 0;
#define CHECK(x) do { if (!(x)) { printf("SAI dòng %d: %s\n", __LINE__, #x); fails++; } } while (0)

typedef std::vector<std::string> Pic;
// # tường đội 0, R tường đội 1, C lâu đài, ~ ao
static void load(const Pic& p, Map& m, State& s) {
    m.init((int)p[0].size(), (int)p.size());
    m.turns = 100;
    for (int y = 0; y < m.H; y++)
        for (int x = 0; x < m.W; x++) {
            int c = cellOf(x, y);
            char ch = p[y][x];
            if (ch == '#') s.wall[c] = 1;
            if (ch == 'R') s.wall[c] = 2;
            if (ch == 'C') m.st[c] = CASTLE;
            if (ch == '~') m.st[c] = POND;
        }
}
static Pic terr(const Map& m, const State& s, int t) {
    Pic r(m.H, std::string(m.W, '.'));
    for (int c : m.cells) if (s.mine(t, c)) r[cellY(c)][cellX(c)] = 'x';
    return r;
}
static void put(State& s, int t, int i, int x, int y) { s.pos[t][i] = cellOf(x, y), s.occ[cellOf(x, y)] = (uint8_t)(1 + t * MAXM + i); }

int main() {
    // Hình 5: hai vùng bao lồng nhau
    Pic f5 = {"...........", "...######..", "..#.....#..", ".#.#RRR#.#.", ".#.R#.#R.#.", ".#.R.#..R#.",
              ".#.RC..R.#.", ".#..RRR..#.", "..#.....##.", "...#####...", "..........."};
    {
        Map m; State s;
        load(f5, m, s);
        m.cw = 1, m.ct = 10, m.cc = 100;
        refresh(m, s);
        Pic blue = {"...........", "...........", "...xxxxx...", "..x.xxx.x..", "..xx.x.xx..", "..xxx.xxx..",
                    "..xxxxxxx..", "..xxxxxxx..", "...xxxxx...", "...........", "..........."};
        Pic red = {"...........", "...........", "...........", "...........", "....xxx....", "....xxxx...",
                   "....xxx....", "...........", "...........", "...........", "..........."};
        CHECK(terr(m, s, 0) == blue);  // Hình 6
        CHECK(terr(m, s, 1) == red);   // Hình 7
        CHECK(s.score[1] == 12 * 1 + 10 * 10 + 100);
    }
    for (bool keep : {false, true}) {  // Hình 8-9: phá tường xanh ở (2, 8)
        Map m; State s;
        load(f5, m, s);
        m.st[cellOf(4, 6)] = LAND;
        m.keepOpen = keep, m.n = 1;
        put(s, 0, 0, 0, 0), put(s, 1, 0, 2, 9);
        s.turn = 1;
        refresh(m, s);
        Action a{DESTROY, 2};
        apply(m, s, 1, &a);
        Pic closed = {"...........", "...........", "...xxxxx...", "....xxx....", ".....x.....", "...........",
                      "...........", "...........", "...........", "...........", "..........."};
        Pic all = {"...........", "...........", "...xxxxx...", "..x.xxx.x..", "..x..x..x..", "..x........",
                   "..x.....x..", "..xx...xx..", "...xxxxx...", "...........", "..........."};
        CHECK(terr(m, s, 0) == (keep ? all : closed));
    }
    {  // vùng chạm mép sân không phải vùng bao; tường ở mép thì được
        Map m; State s;
        load({"...........", "#..........", ".#.........", "#...#......", "...#.#.....", "....#......", "...........",
              "...........", "...........", ".........#.", "........#.#"}, m, s);
        refresh(m, s);
        CHECK(!s.mine(0, cellOf(0, 2)));
        CHECK(s.mine(0, cellOf(4, 4)));
        CHECK(!s.mine(0, cellOf(9, 10)));
    }
    {  // thứ tự phá -> xây -> đi, va chạm, ao, lâu đài
        Map m; State s;
        load({"...........", ".R~C.......", "...........", "...........", "...........", "...........", "...........",
              "...........", "...........", "...........", "..........."}, m, s);
        m.n = 2;
        put(s, 0, 0, 1, 0), put(s, 0, 1, 0, 1), put(s, 1, 0, 9, 9), put(s, 1, 1, 8, 9);
        refresh(m, s);
        bool ok[2];
        State q = s;
        Action a1[2] = {{DESTROY, 6}, {BUILD, 4}};
        apply(m, q, 0, a1, ok);
        CHECK(ok[0] && ok[1] && q.wall[cellOf(1, 1)] == 1);
        q = s;
        Action a2[2] = {{DESTROY, 6}, {MOVE, 4}};
        apply(m, q, 0, a2, ok);
        CHECK(ok[0] && ok[1] && q.pos[0][1] == cellOf(1, 1));
        q = s;
        Action a3[2] = {{MOVE, 6}, {MOVE, 3}};  // vào tường địch; vào ô đang có thợ
        apply(m, q, 0, a3, ok);
        CHECK(!ok[0] && !ok[1]);
        q = s;
        Action a4[2] = {{MOVE, 8}, {MOVE, 2}};  // cùng vào (0, 0)
        apply(m, q, 0, a4, ok);
        CHECK(!ok[0] && !ok[1] && q.pos[0][0] == cellOf(1, 0));
        q = s;
        Action a5[2] = {{MOVE, 5}, {STAY, 0}};  // vào ao
        apply(m, q, 0, a5, ok);
        CHECK(!ok[0]);
        q = s;
        Action a6[2] = {{MOVE, 4}, {STAY, 0}};
        apply(m, q, 0, a6, ok);
        q.turn = 2;
        Action a7[2] = {{BUILD, 6}, {STAY, 0}};  // xây lên ao được
        apply(m, q, 0, a7, ok);
        CHECK(ok[0] && q.wall[cellOf(2, 1)] == 1);
        Action a8[2] = {{MOVE, 6}, {STAY, 0}};  // tường mình trên ao: vẫn không đi được
        apply(m, q, 0, a8, ok);
        CHECK(!ok[0]);
        Action a9[2] = {{MOVE, 4}, {STAY, 0}}, a10[2] = {{BUILD, 6}, {STAY, 0}};  // không xây lên lâu đài
        apply(m, q, 0, a9, ok);
        apply(m, q, 0, a10, ok);
        CHECK(!ok[0] && !q.wall[cellOf(3, 1)]);
    }
    printf(fails ? "%d kiểm thử SAI\n" : "Tất cả kiểm thử đạt\n", fails);
    return fails != 0;
}
