#include "strategy.h"

#include <cstdint>
#include <cstdlib>
#include <string>
#include <chrono>
#include <algorithm>
#include <array>
#include <atomic>
#include <limits>
#include <tuple>

namespace {
constexpr int Side = 25;
constexpr int Stride = Side + 2;
constexpr int Cells = Stride * Stride;
constexpr int MaxMasons = 6;
constexpr int DestroyWindow = 3, RepeatDestroyPenalty = 150;
constexpr int CriticalWallLoss = 100, CriticalThreatRadius = 2;
constexpr int MidlineDestroyPenalty = 220;
constexpr int ShallowIdleAgents = 3, ShallowIdlePenalty = 450;
constexpr int Step[] = {0, -Stride-1, -Stride, -Stride+1, 1,
                        Stride+1, Stride, Stride-1, -1};
using Byte = std::uint8_t;
using Index = std::uint16_t;
using Row = std::uint32_t;
using Rows = std::array<Row,Stride>;

Row columnBit(int p) { return Row(1) << (p%Stride-1); }
constexpr int Inf = Cells + 1;

template<class Visit>
void eachCell(int width, int height, Visit visit, int margin = 0) {
    for (int y = 1+margin; y <= height-margin; ++y)
        for (int p = y*Stride+1+margin; p <= y*Stride+width-margin; ++p) visit(p);
}

int distanceBetween(int a, int b) {
    return std::max(std::abs(a%Stride-b%Stride),std::abs(a/Stride-b/Stride));
}

template<class Test>
int countAdjacent(int p, Test test, int step = 2) {
    int n = 0;
    for (int d = step; d <= 8; d += step) n += test(p+Step[d]);
    return n;
}

template<class Test>
bool touches(int p, Test test, int step = 2) {
    for (int d = step; d <= 8; d += step)
        if (test(p+Step[d])) return true;
    return false;
}

// These queues visit each playable tile at most once.
struct CellQueue {
    Index cells[Side*Side];
    int size = 0;
    void push(int p) { cells[size++] = p; }
    template<class Visit>
    void drain(Visit visit) {
        for (int i = 0; i < size; ++i) visit(cells[i]);
    }
};

struct Layout {
    Byte terrain[Cells]{}, interior[Cells]{}, home[Cells]{};
    Byte castleInterior[Cells]{}, castleRim[Cells]{};
    Index ponds[Side*Side], castles[Side*Side];
    int pondCount = 0, castleCount = 0;

    explicit Layout(const Board& b) {
        eachCell(b.width,b.height,[&](int p) {
            terrain[p] = b.structures[p/Stride-1][p%Stride-1];
            if (terrain[p]==POND) ponds[pondCount++] = p;
            interior[p] = p%Stride!=1 && p%Stride!=b.width && p/Stride!=1 && p/Stride!=b.height;
            if (terrain[p]==CASTLE && interior[p]) castles[castleCount++] = p;
        });
        if (b.mason<2 || castleCount<2) return;
        eachCell(b.width,b.height,[&](int p) {
            if (terrain[p]==CASTLE || terrain[p]==POND) return;
            auto isCastle = [&](int q) { return terrain[q]==CASTLE; };
            castleInterior[p] = countAdjacent(p,isCastle)>=3;
            for (int d = 1; d<=4; ++d)
                castleInterior[p] |= isCastle(p+Step[d]) && isCastle(p+Step[d+4]);
        });
        eachCell(b.width,b.height,[&](int p) {
            if (terrain[p]==CASTLE || castleInterior[p]) return;
            int neighbors = countAdjacent(p,[&](int q) { return terrain[q]==CASTLE; },1);
            castleRim[p] = neighbors>=2 || (neighbors && touches(p,[&](int q) { return castleInterior[q]; },1));
        });
    }
};

struct Engine {
    int width, height, count;
    int wallBonus, territoryBonus, castleBonus;
    const Layout* layout; // Shared by all nodes of one search.
    const Byte* terrain;
    Byte wall[Cells], occupied[Cells], territory[Cells], closed[Cells];
    Index pos[2][MaxMasons];
    Rows wallRows[2];
    int score[2], castleLead, closedCastleLead, core[2], closedCount[2], closedMask;
    std::array<int,2> potential{};

    Engine() = default;
    Engine(const GameInfo& game, const Board& b, const Layout& layout)
        : width(b.width), height(b.height), count(b.mason),
          wallBonus(game.bonusWall), territoryBonus(game.bonusTerritory),
          castleBonus(game.bonusCastle), layout(&layout), terrain(layout.terrain),
          occupied{}, territory{}, closed{}, pos{}, wallRows{} {
        // The outer ring blocks both teams and is never scored.
        std::fill_n(wall,Cells,Byte(3));
        eachCell(width,height,[&](int p) {
            int x = p%Stride-1, y = p/Stride-1;
            wall[p] = b.walls.empty() ? 0 : b.walls[y][x];
            if (wall[p]==1 || wall[p]==2) wallRows[wall[p]-1][y+1] |= columnBit(p);
            territory[p] = b.territories.empty() ? 0 : b.territories[y][x];
            int id = b.masons[y][x];
            if (id && id >= -count && id <= count) {
                int side = id < 0;
                occupied[p] = side + 1;
                pos[side][std::abs(id)-1] = p;
            }
        });
        evaluate();
        eachCell(width,height,[&](int p) {
            const auto value = potentialAt(p);
            for (int side = 0; side < 2; ++side) potential[side] += value[side];
        },1);
    }

    // Propagate outside reach through four-connected open cells, a row at a time.
    Rows flood(int own, int extraWall = 0) const {
        Rows open{}, outside{};
        bool queued[Stride]{};
        int queue[Stride], queuedRows = 0;
        Row board = (Row(1)<<width)-1, edges = Row(1) | (Row(1)<<(width-1));
        for (int y = 1; y <= height; ++y) open[y] = board & ~wallRows[own-1][y];
        if (extraWall) open[extraWall/Stride] &= ~columnBit(extraWall);
        auto visit = [&](int y, Row reachable) {
            Row extra = reachable & open[y] & ~outside[y];
            if (!extra) return;
            outside[y] |= extra;
            if (!queued[y]) queue[queuedRows++] = y;
            queued[y] = true;
        };
        for (int y = 1; y <= height; ++y) visit(y,y==1 || y==height ? board : edges);
        while (queuedRows) {
            const int y = queue[--queuedRows];
            queued[y] = false;
            Row reach = outside[y], left = open[y], right = open[y];
            for (int shift = 1; shift < width; shift *= 2) {
                Row grown = reach | ((reach<<shift)&left) | ((reach>>shift)&right);
                if (grown==reach) break;
                reach = grown;
                left &= left<<shift;
                right &= right>>shift;
            }
            outside[y] = reach;
            visit(y-1,reach);
            visit(y+1,reach);
        }
        return outside;
    }

    void evaluate(int changed = 3, bool updatePotential = false) {
        Rows blue = changed&1 ? flood(1) : Rows{}, red = changed&2 ? flood(2) : Rows{};
        score[0] = score[1] = core[0] = core[1] = 0;
        castleLead = closedCastleLead = closedMask = closedCount[0] = closedCount[1] = 0;
        eachCell(width,height,[&](int p) {
            int w = wall[p];
            Row bit = columnBit(p);
            int outside = bool(blue[p/Stride]&bit) | (bool(red[p/Stride]&bit)<<1);
            int c = (closed[p] & ~changed) | (changed & ~(outside | w));
            closedMask |= c;
            closedCount[0] += c&1;
            closedCount[1] += c>>1;
            closed[p] = c;
            // Open claims survive unless displaced by opposing closed land.
            int t = c;
            if (!w) t |= (territory[p] & 3) & ~((c >> 1) | ((c & 1) << 1));
            if (updatePotential && !w && (!t != !territory[p])) {
                const auto value = neutralPotential(p);
                for (int side = 0; side < 2; ++side) potential[side] += t ? -value[side] : value[side];
            }
            territory[p] = t;
            int value = territoryBonus;
            if (terrain[p] == CASTLE) {
                castleLead += (t & 1) - (t >> 1);
                closedCastleLead += (c & 1) - (c >> 1);
                core[0] += t & 1;
                core[1] += t >> 1;
                value += castleBonus;
            }
            score[0] += (w == 1 ? wallBonus : 0) + (t & 1 ? value : 0);
            score[1] += (w == 2 ? wallBonus : 0) + (t & 2 ? value : 0);
        });
    }

    // Only neutral, wall-backed interior can contribute to enclosure potential.
    std::array<int,2> neutralPotential(int p) const {
        if (!layout->interior[p]) return {};
        int edges[2]{}, diagonals[2]{};
        for (int d = 1; d <= 8; ++d) {
            const int w = wall[p+Step[d]];
            if (w == 1 || w == 2) ++((d&1) ? diagonals[w-1] : edges[w-1]);
        }
        auto value = [&](int team) {
            const int gaps = 4-edges[team];
            const int support = diagonals[team];
            if (gaps == 1) return 5 + support;
            if (gaps == 2) return 2 + support;
            return gaps == 3 ? support/2 : 0;
        };
        const int weight = terrain[p]==CASTLE ? 3 : 1;
        return {weight*value(0),weight*value(1)};
    }

    std::array<int,2> potentialAt(int p) const {
        return wall[p] || territory[p] ? std::array<int,2>{} : neutralPotential(p);
    }
    std::array<int,2> localPotential(int p) const {
        auto value = potentialAt(p);
        for (int d = 1; d <= 8; ++d) {
            const auto neighbor = potentialAt(p+Step[d]);
            for (int side = 0; side < 2; ++side) value[side] += neighbor[side];
        }
        return value;
    }

    // side 0 is us, side 1 is the opponent. Zero denotes no valid target.
    int target(int side, int i, Action a) const {
        int d = a.dir;
        if (!pos[side][i] || d<1 || d>8) return 0;
        int p = pos[side][i]+Step[d], w = wall[p];
        if (w==3) return 0;
        int enemy = 2-side;
        if (a.type==MOVE) return !occupied[p] && terrain[p]!=POND && w!=enemy ? p : 0;
        if (d&1) return 0;
        if (a.type==DESTROY) return w ? p : 0;
        return a.type==BUILD && !w && occupied[p]!=enemy && terrain[p]!=CASTLE ? p : 0;
    }

    // Resolve masonry before collecting all moves against the original occupancy.
    void play(int side, const Action* actions) {
        int changed = 0;
        for (int phase : {DESTROY, BUILD}) {
            for (int i = 0; i < count; ++i) {
                if (actions[i].type != phase) continue;
                int p = target(side,i,actions[i]);
                if (!p) continue;
                int replacement = phase == BUILD ? side+1 : 0;
                changed |= wall[p] | replacement;
                const auto before = localPotential(p);
                const int y = p/Stride;
                Row bit = columnBit(p);
                if (wall[p]) wallRows[wall[p]-1][y] &= ~bit;
                if (replacement) wallRows[replacement-1][y] |= bit;
                wall[p] = replacement;
                territory[p] = 0;
                const auto after = localPotential(p);
                for (int team = 0; team < 2; ++team) potential[team] += after[team]-before[team];
            }
        }

        Index dest[MaxMasons]{};
        for (int i = 0; i < count; ++i)
            if (actions[i].type == MOVE) dest[i] = target(side,i,actions[i]);
        for (int i = 0; i < count; ++i) {
            int p = dest[i];
            if (!p || std::count(dest,dest+count,p) != 1) continue;
            occupied[pos[side][i]] = 0;
            occupied[p] = side+1;
            pos[side][i] = p;
        }
        if (changed) evaluate(changed,true);
    }
};

using Clock = std::chrono::steady_clock;
constexpr int Width = 40, Joint = 36, MaxChoices = 5, FinishChoices = 4;
struct Plan {
    Action a[MaxMasons]{};
};
struct Choice {
    Action action;
    int p, priority, guide;
    int repeatPenalty = 0;
};
struct Choices {
    Choice list[MaxChoices];
    int n = 0;
    Byte stay = 0;
    int limit = MaxChoices-1;
    void add(Choice c) {
        if (n == limit && list[n-1].priority >= c.priority) return;
        int j = n < limit ? n++ : n-1;
        while (j && list[j-1].priority < c.priority) {
            list[j] = list[j-1];
            --j;
        }
        list[j] = c;
    }
    void includeStay(int guide = 0) {
        ++limit;
        add({{STAY, 0}, 0, guide, guide});
        for (int i = 0; i < n; ++i)
            if (list[i].action.type == STAY) stay = Byte(i);
    }
};

enum class Mode { Auto, Sprint, Marathon, Breach };
constexpr const char* modeNames[]{"auto","sprint","marathon","breach"};
constexpr const char* presetNames[]{"auto","castle","pond","wide","brawl"};
Mode selected = Mode::Auto;
std::atomic<StrategyPreset> selectedPreset{StrategyPreset::Auto};

template<class T, std::size_t N>
bool parseChoice(const std::string& name, const char* const (&names)[N], T& choice) {
    auto found = std::find(names,names+N,name);
    if (found==names+N) return false;
    choice = static_cast<T>(found-names);
    return true;
}

bool validShape(const Board& b) {
    if (b.width < 1 || b.height < 1 || b.width > Side || b.height > Side ||
        b.mason < 1 || b.mason > MaxMasons) return false;
    auto good = [&](const Grid& g) {
        if (static_cast<int>(g.size()) != b.height) return false;
        for (const auto& row : g)
            if (static_cast<int>(row.size()) != b.width) return false;
        return true;
    };
    return good(b.structures) && good(b.masons) &&
        (b.walls.empty() || good(b.walls)) && (b.territories.empty() || good(b.territories));
}

int gridCell(const Grid& grid, int x, int y) {
    if (y < 0 || y >= static_cast<int>(grid.size()) || x < 0 ||
        x >= static_cast<int>(grid[y].size())) return 0;
    return grid[y][x];
}

int budgetMs(const GameInfo& game, int area) {
    if (game.turnSeconds <= 4) return 225;
    if (game.turnSeconds >= 10) return area <= 300 ? 900 : (area <= 484 ? 760 : 650);
    return 225 + (game.turnSeconds-4)*(area <= 300 ? 115 : 80);
}

bool inFinish(int remaining, int total) {
    return remaining <= std::clamp(total/10,10,15);
}

struct Phase {
    bool first, opening, firstFrame, early, sprint, finish, closing, lastTurn, dagger;
    bool forceRaid, wide, pondPreset, defend, counter, counterEarly;
    int turns, targetTurn, spread, pocket, bricks, pond, raid;
    Phase(const Engine& e, int left, int total, Mode mode, bool first,
          StrategyPreset preset = StrategyPreset::Auto, OpponentStyle rival = OpponentStyle::Unknown)
        : first(first), opening((total-left)*4<total), firstFrame(first && total-left<12),
          sprint(mode==Mode::Sprint || left*10<total*3),
          finish(inFinish(left,total)), closing(left*3<=total), lastTurn(left==1), dagger(!first && left<=4),
          forceRaid(mode==Mode::Breach || preset==StrategyPreset::Brawl),
          wide(preset==StrategyPreset::Wide || rival==OpponentStyle::Passive),
          pondPreset(preset==StrategyPreset::Pond),
          defend(rival==OpponentStyle::Raider), counter(!first && !finish),
          counterEarly(counter && total-left+1 < (e.width*e.height <= 225 ? 10 : 18)),
          turns((left+1)/2), targetTurn(total-left+1),
          pond(pondPreset ? 4 : (e.layout->pondCount >= 6 ? 2 : 0)),
          raid(rival==OpponentStyle::Expander ? 8 : (preset==StrategyPreset::Brawl ? 6 : 0)) {
        early = !sprint && left*3>total*2;
        int scale = std::max(1,e.wallBonus+e.territoryBonus+e.castleBonus);
        spread = sprint ? 1 : 2+e.width*e.height/200+5*e.territoryBonus/scale+early+4*(wide && !finish);
        const bool largeCastle = preset==StrategyPreset::Castle && e.width*e.height >= 400;
        spread += 3*(pondPreset && !early) + 2*(largeCastle && !opening);
        pocket = (sprint ? 5 : 2)+4*e.castleBonus/scale+4*(first && opening)+
                 3*(preset==StrategyPreset::Castle)+5*defend+2*(wide && e.width*e.height >= 400);
        pocket += 3*largeCastle;
        bricks = (sprint ? 6 : 1)+4*e.wallBonus/scale;
    }
    const char* name() const {
        return dagger ? "dagger" : finish ? "finish" :
               opening ? "opening" : sprint ? "sprint" : early ? "early" : "mid";
    }
};

int connector(const Engine& e, int p, int team) {
    int diag = 0, count = 0, opposite = 0;
    for (int d=1; d<=8; ++d) {
        if (e.wall[p+Step[d]] != team) continue;
        ++count;
        diag += d & 1;
        if (d<=4 && e.wall[p+Step[d+4]] == team) ++opposite;
    }
    if (count < 2) return 0;
    return (opposite ? 0 : 4) + (diag ? 3 : 0) + (diag >= 2 ? 2 : 0);
}

// Pond clusters are immutable for every position in this search.
struct PondClusters {
    Index label[Cells]{};
    Index count = 0;
    void init(const Engine& e) {
        for (int j = 0; j < e.layout->pondCount; ++j) {
            int p = e.layout->ponds[j];
            if (label[p]) continue;
            CellQueue queue;
            label[p] = ++count;
            queue.push(p);
            queue.drain([&](int cell) {
                for (int d = 1; d <= 8; ++d) {
                    int q = cell+Step[d];
                    if (label[q] || e.terrain[q]!=POND) continue;
                    label[q] = count;
                    queue.push(q);
                }
            });
        }
    }
};

bool pass(const Engine& e, int p, int enemy) {
    return !(e.wall[p] & enemy) && e.terrain[p] != POND;
}

// A field with no seeds reads as unreachable and never touches its arrays.
struct Distance {
    Index values[Cells];
    CellQueue queue;
    bool empty() const { return !queue.size; }
    int operator[](int p) const { return empty() ? Inf : values[p]; }
    void seed(int p) {
        if (empty()) std::fill_n(values,Cells,Index(Inf));
        if (values[p]!=Inf) return;
        values[p] = 0;
        queue.push(p);
    }
    void seedWork(const Engine& e, int p, int enemy) {
        for (int d = 2; d <= 8; d += 2)
            if (pass(e,p+Step[d],enemy)) seed(p+Step[d]);
    }
    void expand(const Engine& e, int enemy, int depth = Inf) {
        queue.drain([&](int p) {
            if (values[p]==depth) return;
            for (int d = 1; d <= 8; ++d) {
                int q = p+Step[d];
                if (values[q]!=Inf || !pass(e,q,enemy)) continue;
                values[q] = values[p]+1;
                queue.push(q);
            }
        });
    }
};

void assignNearest(const Engine& e, int side, const Distance& route, bool* assigned, int maxDistance = Inf) {
    for (int slot = 0; !route.empty() && slot < (e.count >= 4 ? 2 : 1); ++slot) {
        int nearest = -1, distance = maxDistance;
        for (int i = 0; i < e.count; ++i) {
            int p = e.pos[side][i];
            if (p && !assigned[i] && route[p] < distance) {
                nearest = i;
                distance = route[p];
            }
        }
        if (nearest < 0) break;
        assigned[nearest] = true;
    }
}

// Plan complete enclosures before distributing individual masonry jobs. All
// scratch storage is bounded; ponds are ordinary ring tiles, never free walls.
struct TerritoryGuide {
    struct Region {
        Index in[40]{}, ring[100]{};
        int n = 0, k = 0;
    };
    int wallValue[Cells]{};
    Action action[MaxMasons]{};
    int strength[MaxMasons]{};

    static bool close(const Engine& e, Region& r) {
        Byte mark[Cells]{};
        for (int i = 0; i < r.n; ++i) mark[r.in[i]] = 1;
        r.k = 0;
        for (int i = 0; i < r.n; ++i) {
            int p = r.in[i];
            if (!e.layout->interior[p]) return false;
            for (int d = 2; d <= 8; d += 2) {
                int q = p+Step[d];
                if (mark[q]) continue;
                if (e.terrain[q]==CASTLE) {
                    if (r.n==40) return false;
                    mark[q] = 1;
                    r.in[r.n++] = Index(q);
                } else {
                    if (r.k==100) return false;
                    mark[q] = 2;
                    r.ring[r.k++] = Index(q);
                }
            }
        }
        return true;
    }

    void init(const Engine& e, int turns, const Index* spawnTargets, Clock::time_point deadline) {
        if (turns<3) return;
        Region candidates[64];
        int count = 0;
        Index seeds[Side*Side];
        int seedCount = 0;
        eachCell(e.width,e.height,[&](int p) {
            if (e.wall[p] || (e.territory[p]&1)) return;
            if (e.terrain[p]==CASTLE || countAdjacent(p,[&](int q) { return e.wall[q]==1; },1)>=2)
                seeds[seedCount++] = Index(p);
        },1);
        std::stable_sort(seeds,seeds+seedCount,[&](int a,int b) {
            return (e.terrain[a]==CASTLE) > (e.terrain[b]==CASTLE);
        });
        int near[Cells];
        eachCell(e.width,e.height,[&](int p) {
            near[p] = Inf;
            for (int i = 0; i < e.count; ++i)
                if (e.pos[0][i]) near[p] = std::min(near[p],distanceBetween(p,e.pos[0][i]));
        });
        auto land = [&](int p) {
            if (e.wall[p]==1 || (e.territory[p]&1)) return 0;
            int v = e.territoryBonus+(e.terrain[p]==CASTLE ? e.castleBonus : 0);
            if ((e.territory[p]&2) && !(e.closed[p]&2)) v *= 2;
            return v;
        };
        auto need = [&](int p) { return e.wall[p]==1 ? 0 : e.wall[p]==2 ? 2 : 1; };
        auto ringGain = [&](int p) {
            if (e.wall[p]==1) return 0;
            int gain = e.wallBonus-((e.territory[p]&1) ? e.territoryBonus : 0);
            if (e.layout->castleInterior[p]) gain -= 3*e.territoryBonus;
            else if (e.layout->castleRim[p]) gain += e.territoryBonus;
            return gain;
        };
        for (int seedIndex = 0; seedIndex<seedCount && count<64; ++seedIndex) {
            if (Clock::now()>=deadline) break;
            int seed = seeds[seedIndex];
            if (near[seed]>6) continue;
            Region cur;
            cur.in[cur.n++] = Index(seed);
            if (!close(e,cur)) continue;
            Region best;
            float bestRatio = 0;
            for (int step = 0; step<14 && cur.n<=32; ++step) {
                int work = 0, gain = 0, approach = Inf, contest = 0;
                Byte mark[Cells]{};
                for (int j = 0; j < cur.n; ++j) gain += land(cur.in[j]), mark[cur.in[j]] = 1;
                for (int j = 0; j < cur.k; ++j) {
                    int p = cur.ring[j];
                    mark[p] = 2;
                    work += need(p);
                    gain += ringGain(p);
                    if (need(p)) {
                        approach = std::min(approach,std::max(0,near[p]-1));
                        contest += e.occupied[p]==2;
                    }
                }
                // Travel between sites is charged in addition to build/destroy.
                float cost = 1.6f*work+2.0f*approach+4.0f*contest+1;
                float ratio = gain/cost;
                if (work && approach+(work+1)/2<=turns && ratio>bestRatio) {
                    bestRatio = ratio;
                    best = cur;
                }
                int pick = 0;
                float expansion = -1e9f;
                for (int j = 0; j < cur.k; ++j) {
                    int p = cur.ring[j];
                    if (!e.layout->interior[p] || e.wall[p]==1 || e.occupied[p]==2) continue;
                    int w = work-need(p), g = gain-ringGain(p)+land(p);
                    for (int d = 2; d <= 8; d += 2) {
                        int q = p+Step[d];
                        if (mark[q]) continue;
                        w += need(q);
                        g += e.terrain[q]==CASTLE ? land(q) : ringGain(q);
                    }
                    float v = g/(1.6f*w+2.0f*approach+2);
                    if (v>expansion) expansion = v, pick = p;
                }
                if (!pick || cur.n==40) break;
                cur.in[cur.n++] = Index(pick);
                if (!close(e,cur)) break;
            }
            if (bestRatio>e.territoryBonus/3.0f) candidates[count++] = best;
        }

        // Reprice overlapping regions after each selection. Shared walls cost
        // zero, and interior already counted for another region earns no gain.
        Byte claimed[Cells]{}, plannedWall[Cells]{};
        bool used[64]{};
        for (int slot = 0; slot<std::min(3,e.count); ++slot) {
            int best = -1, bestWork = 0, bestGain = 0;
            float bestRatio = e.territoryBonus/3.0f;
            for (int j = 0; j<count; ++j) {
                if (used[j]) continue;
                const Region& r = candidates[j];
                int work = 0, gain = 0, approach = Inf;
                for (int k = 0; k<r.n; ++k) if (!claimed[r.in[k]]) gain += land(r.in[k]);
                for (int k = 0; k<r.k; ++k) {
                    int p = r.ring[k];
                    if (plannedWall[p] || !need(p)) continue;
                    work += need(p);
                    gain += ringGain(p)-(claimed[p] ? e.territoryBonus : 0);
                    approach = std::min(approach,std::max(0,near[p]-1));
                }
                if (!work || approach+(work+1)/2>turns) continue;
                float ratio = gain/(1.6f*work+2*approach+1);
                if (ratio>bestRatio) bestRatio = ratio, best = j, bestWork = work, bestGain = gain;
            }
            if (best<0) break;
            used[best] = true;
            const Region& r = candidates[best];
            for (int k = 0; k<r.n; ++k) claimed[r.in[k]] = 1;
            for (int k = 0; k<r.k; ++k) {
                int p = r.ring[k];
                plannedWall[p] = 1;
                if (need(p) && (!e.layout->castleInterior[p] || bestWork==1)) {
                    const int weight = e.count>=3 && r.n>=6 ? 18 : 12;
                    wallValue[p] += std::clamp(weight*bestGain/bestWork,0,
                                               (e.count>=3 ? 28 : 24)*(e.wallBonus+e.territoryBonus));
                }
            }
        }

        int value[Cells];
        std::copy_n(wallValue,Cells,value);
        for (int i = 0; i<e.count; ++i) {
            int src = e.pos[0][i];
            if (!src || spawnTargets[i]) continue;
            Index distance[Cells];
            Byte first[Cells]{};
            std::fill_n(distance,Cells,Index(Inf));
            CellQueue queue;
            queue.push(src);
            distance[src] = 0;
            float best = 0;
            int site = 0;
            queue.drain([&](int p) {
                int d = distance[p];
                int jobs[4]{}, n = 0;
                for (int k = 2; k<=8; k+=2) {
                    int q = p+Step[k];
                    if (value[q]>0 && !e.occupied[q]) {
                        int j = n++, v = value[q]/(e.wall[q]==2 ? 2 : 1);
                        while (j && jobs[j-1]<v) jobs[j] = jobs[j-1], --j;
                        jobs[j] = v;
                    }
                }
                int total = 0;
                for (int j = 0; j<n && d+j<turns; ++j) {
                    total += jobs[j];
                    float score = total/(d+j+0.5f);
                    if (score>best) best = score, site = p;
                }
                if (d>=std::min(turns-1,8)) return;
                for (int k = 1; k<=8; ++k) {
                    int q = p+Step[k];
                    if (!pass(e,q,2) || distance[q]!=Inf || (!d && e.occupied[q])) continue;
                    distance[q] = Index(d+1);
                    first[q] = d ? first[p] : Byte(k);
                    queue.push(q);
                }
            });
            if (!site) continue;
            if (site!=src) action[i] = {MOVE,first[site]};
            else {
                int highest = 0;
                for (int k = 2; k<=8; k+=2) {
                    int q = src+Step[k];
                    if (!e.occupied[q] && value[q]>highest) {
                        highest = value[q];
                        action[i] = {e.wall[q]==2 ? DESTROY : BUILD,k};
                    }
                }
            }
            strength[i] = std::min(20*(e.wallBonus+e.territoryBonus),int(best));
            for (int k = 2; k<=8; k+=2) value[site+Step[k]] /= 6;
        }
    }
};

struct Routes {
    Distance castle, homeCastle, guard, raid, shore, outward, frontier, shell;
    Distance spawnRoute[MaxMasons];
    Index spawnTarget[MaxMasons]{};

    Distance scoringRoute;
    int scorer = -1;
    Byte scoringWall[Cells]{};

    Index perimeterCenter = 0;
    int perimeterRadius = 0;
    Distance perimeterWork;

    void planPerimeter(const Engine& e, int turns) {
        // Divert a worker only for a perimeter worth at least one new tile per action.
        int best = std::max(0,e.territoryBonus-1);
        // A diamond has a diagonally connected boundary and a four-connected interior.
        int prefix[Stride][Stride]{};
        eachCell(e.width,e.height,[&](int p) {
            int x = p%Stride, y = p/Stride;
            int gain = (!e.wall[p] && !(e.territory[p]&1))
                ? e.territoryBonus + (e.terrain[p]==CASTLE ? e.castleBonus : 0) : 0;
            prefix[y][x] = prefix[y][x-1] + gain;
        });
        const int maxRadius = std::min(5,std::min(e.width,e.height)/4);
        for (int radius = 2; radius<=maxRadius; ++radius) {
            eachCell(e.width,e.height,[&](int center) {
                int value = 0, missing = 0, nearest = Inf, approach = 0;
                for (int dy = -radius; dy <= radius; ++dy) {
                    int span = radius-std::abs(dy), y = center/Stride+dy, x = center%Stride;
                    if (span) value += prefix[y][x+span-1]-prefix[y][x-span];
                    for (int k = 0; k < (span ? 2 : 1); ++k) {
                        int p = y*Stride+x+(k ? span : -span);
                        if (e.wall[p]==1) continue;
                        if (e.wall[p] || e.terrain[p]==CASTLE || e.occupied[p]==2 || (e.closed[p]&1)) return;
                        if (++missing>3*radius+1 || missing>turns) return;
                        int distance = Inf;
                        for (int i = 0; i < e.count; ++i)
                            if (e.pos[0][i]) distance = std::min(distance,distanceBetween(e.pos[0][i],p));
                        nearest = std::min(nearest,distance);
                        approach = std::max(approach,distance);
                    }
                }
                if (!missing || nearest>3 || approach>turns) return;
                int enemyDistance = Inf;
                for (int foe : e.pos[1])
                    if (foe) enemyDistance = std::min(enemyDistance,distanceBetween(foe,center));
                const int contest = std::max(0,radius+2-enemyDistance);
                int efficiency = value/(missing+std::max(0,approach-1)+3*contest);
                if (efficiency>best) {
                    best = efficiency;
                    perimeterCenter = center;
                    perimeterRadius = radius;
                }
            },radius);
        }
        if (!perimeterCenter) return;
        for (int dy = -perimeterRadius; dy <= perimeterRadius; ++dy) {
            int span = perimeterRadius-std::abs(dy);
            for (int dx = -span; dx <= span; dx += std::max(1,2*span)) {
                int p = perimeterCenter+dy*Stride+dx;
                if (!e.wall[p]) perimeterWork.seedWork(e,p,2);
            }
        }
        perimeterWork.expand(e,2);
    }

    void assignScorer(const Engine& e, int turns) {
        eachCell(e.width,e.height,[&](int center) {
            if (e.wall[center] || (e.territory[center]&1)) return;
            int gaps[2], missing = 0;
            for (int d = 2; d <= 8; d += 2) {
                int q = center+Step[d];
                if (e.wall[q]==1) continue;
                if (missing==2 || e.wall[q] || e.terrain[q]==CASTLE || e.occupied[q]==2) return;
                gaps[missing++] = q;
            }
            if (!missing || missing>turns) return;
            for (int foe : e.pos[1])
                if (foe && distanceBetween(foe,center)<=missing+2) return;
            for (int j = 0; j < missing; ++j) {
                scoringWall[gaps[j]] = 1;
                scoringRoute.seedWork(e,gaps[j],2);
            }
        },1);
        scoringRoute.expand(e,2);
        int best = turns;
        for (int i = 0; i < e.count; ++i) {
            int distance = scoringRoute[e.pos[0][i]];
            if (!spawnTarget[i] && e.pos[0][i] && distance<best && distance<Inf) {
                scorer = i;
                best = distance;
            }
        }
    }

    void seedSpawnRoute(const Engine& e, int target, Distance& route) {
        for (int d = 2; d <= 8; d += 2) {
            const int p = target+Step[d];
            if (e.wall[p]!=3 && e.wall[p]!=1 && e.terrain[p]!=CASTLE) route.seedWork(e,p,2);
        }
    }

    void routeSpawnCastles(const Engine& e, const Index* targets) {
        for (int i = 0; i < e.count; ++i) {
            const int target = targets[i];
            if (!target || (e.territory[target]&1)) continue;
            spawnTarget[i] = Index(target);
            seedSpawnRoute(e,target,spawnRoute[i]);
            spawnRoute[i].expand(e,2);
            if (spawnRoute[i][e.pos[0][i]]==Inf) spawnTarget[i] = 0;
        }
    }
    Index component[Cells], pondAnchor[Cells];
    Byte end[Cells];
    const PondClusters* ponds;
    bool preserveCore[MaxMasons]{};
    int attacker = 0;

    Routes(const Engine& e, int side, const Phase& phase, const PondClusters* clusters, bool full)
        : ponds(full ? clusters : nullptr) { init(e,side,phase,full); }

    void labelWalls(const Engine& e, int own) {
        eachCell(e.width,e.height,[&](int start) {
            if (e.wall[start]!=own || component[start]) return;
            CellQueue queue;
            component[start] = start;
            queue.push(start);
            queue.drain([&](int p) {
                int links = 0;
                for (int d = 1; d <= 8; ++d) {
                    int q = p+Step[d];
                    if (e.wall[q]==own) {
                        ++links;
                        if (!component[q]) {
                            component[q] = start;
                            queue.push(q);
                        }
                    }
                    int pool = ponds->label[q];
                    if (pool && e.wall[q]!=3-own) {
                        Index& anchor = pondAnchor[pool];
                        // Inf records more than one distinct component.
                        anchor = !anchor || anchor==start ? start : Inf;
                    }
                }
                end[p] = links==1;
            });
        });
    }

    // 2 = build joins distinct wall components. 1 = a pond can extend
    // this wall toward another component, but unbuilt pond tiles do not seal land.
    int bridgeAt(const Engine& e, int p, int enemy) const {
        if (!ponds) return 0;
        int first=0;
        for (int d=1; d<=8; ++d) {
            int label=component[p+Step[d]];
            if (!label) continue;
            if (first && first!=label) return 2;
            first=label;
        }
        if (!first) return 0;
        auto hasDifferentAnchor = [&](int q) {
            int anchor = pondAnchor[ponds->label[q]];
            return anchor && anchor!=first;
        };
        return hasDifferentAnchor(p) || touches(p,[&](int q) {
            return !component[q] && e.wall[q]!=enemy && hasDifferentAnchor(q);
        },1);
    }

    void init(const Engine& e, int side, const Phase& phase, bool full) {
        int own = side+1, enemy = 2-side;
        if (ponds) {
            std::fill_n(component,Cells,Index(0));
            std::fill_n(pondAnchor,ponds->count+1,Index(0));
            labelWalls(e,own);
        }
        const bool seekFrontier = ponds && (e.core[side] || phase.wide || phase.pond || phase.defend);
        const bool lookForBoundary = phase.finish && (e.closedMask & enemy);
        for (int y = 1; y <= e.height; ++y) {
            if (!seekFrontier && !e.wallRows[enemy-1][y]) continue;
            for (int p = y*Stride+1; p <= y*Stride+e.width; ++p) {
                if (e.wall[p]==enemy && (!lookForBoundary || touches(p,[&](int q) { return e.closed[q]&enemy; })))
                    raid.seedWork(e,p,enemy);
                if (seekFrontier && !e.wall[p] && !(e.territory[p]&own) && e.terrain[p]!=POND &&
                    (touches(p,[&](int q) { return e.wall[q]==own && end[q]; },1) ||
                     touches(p,[&](int q) { return e.territory[q]&own; }))) frontier.seed(p);
            }
        }
        const int center = ((e.height+1)/2)*Stride+(e.width+1)/2;
        for (int j = 0; full && j < e.layout->pondCount; ++j) {
            int p = e.layout->ponds[j];
            if (e.wall[p]) continue;
            const int radius = distanceBetween(p,center);
            if (side==0 && e.core[1]>e.core[0] && !(e.territory[p]&own) &&
                radius>=2 && radius<=4 && touches(p,[&](int q) {
                    return e.terrain[q]==POND || e.wall[q]==own;
                },1)) shell.seedWork(e,p,enemy);
            const bool castleShore = touches(p,[&](int q) {
                return e.terrain[q]==CASTLE && !(e.territory[q]&own);
            });
            // Seed legal build positions at distance zero, including shores on claimed land.
            if (castleShore || (!(e.territory[p]&own) &&
                countAdjacent(p,[&](int q) { return e.wall[q]==own; },1) >= (phase.early || phase.pond ? 1 : 2)))
                shore.seedWork(e,p,enemy);
        }
        for (int j = 0; j < e.layout->castleCount; ++j) {
            int p = e.layout->castles[j];
            bool unsealed = !(e.closed[p]&own), unclaimed = !(e.territory[p]&own);
            for (int d = 2; d <= 8; d += 2) {
                int q = p+Step[d];
                if (e.terrain[q]==CASTLE) continue;
                bool canBuild = e.wall[q]!=own;
                if (canBuild && unclaimed) castle.seedWork(e,q,enemy);
                if (full && phase.counter && canBuild && unclaimed && e.layout->home[p]==own)
                    homeCastle.seedWork(e,q,enemy);
                if (full && phase.defend && (unsealed ? canBuild :
                    !canBuild && touches(q,[&](int z) { return e.occupied[z]==enemy; }))) guard.seedWork(e,q,enemy);
            }
        }
        if (raid.empty()) {
            for (int i = 0; i < e.count; ++i) {
                int p = e.pos[1-side][i];
                if (!p) continue;
                for (int d = 1; d <= 8; ++d)
                    if (pass(e,p+Step[d],enemy)) raid.seed(p+Step[d]);
            }
        }
        if (full && frontier.empty()) {
            bool inside = false;
            for (int i = 0; i < e.count; ++i) {
                int p = e.pos[side][i];
                inside |= (e.territory[p]&own) || e.wall[p]==own;
            }
            if (inside) eachCell(e.width,e.height,[&](int p) {
                if (!(e.territory[p]&own) && !e.wall[p] && e.terrain[p]!=POND) outward.seed(p);
            });
        }
        castle.expand(e,enemy);
        raid.expand(e,enemy);
        if (full) {
            for (Distance* field : {&homeCastle,&frontier,&outward}) field->expand(e,enemy);
            shell.expand(e,enemy);
            shore.expand(e,enemy,6);
            guard.expand(e,enemy,3);
        }
        chooseWorkers(e,side);
    }

    void chooseWorkers(const Engine& e, int side) {
        assignNearest(e,side,guard,preserveCore,3);
        int best = 100000;
        for (int i = 0; i < e.count; ++i) {
            int p = e.pos[side][i];
            if (!p) continue;
            int cost = 8*raid[p] - std::min(6,castle[p]);
            if (cost < best) {
                best = cost;
                attacker = i;
            }
        }
    }
};

// Assign separate reachable work sites on the same perimeter for this search.
struct Opening {
    Distance distance[2];
    bool disruptor[MaxMasons]{};

    void init(const Engine& e, bool first, const Index* previousEnemy) {
        const int cx = (e.width+1)/2, cy = (e.height+1)/2, center = cy*Stride+cx;
        Index prediction[MaxMasons];
        int count = 0, sumX = 0, sumY = 0;
        for (int i = 0; i < e.count; ++i) {
            int p = e.pos[1][i], old = previousEnemy[i];
            if (!p) continue;
            int x = p%Stride, y = p/Stride;
            int dx = old ? std::clamp(x-old%Stride,-1,1) : 0;
            int dy = old ? std::clamp(y-old/Stride,-1,1) : 0;
            if (!dx && !dy) {
                dx = (cx>x)-(cx<x);
                dy = (cy>y)-(cy<y);
            }
            x = std::clamp(x+2*dx,1,e.width);
            y = std::clamp(y+2*dy,1,e.height);
            prediction[count++] = y*Stride+x;
            sumX += x-cx;
            sumY += y-cy;
        }
        bool horizontal = std::abs(sumX)*e.height >= std::abs(sumY)*e.width;
        int direction = (horizontal ? sumX : sumY) < 0 ? -1 : 1;
        eachCell(e.width,e.height,[&](int p) {
            if (!pass(e,p,2)) return;
            int radius = distanceBetween(p,center);
            if (first) {
                int exits = countAdjacent(p,[&](int q) { return pass(e,q,2); });
                if (radius<=1 || (radius<=3 && exits>=1 && exits<=3 &&
                    countAdjacent(p,[&](int q) { return e.terrain[q]==POND; }))) distance[0].seed(p);
                return;
            }
            int wing = direction*(horizontal ? p%Stride-cx : p/Stride-cy);
            if (wing<=-1 && radius<=std::max(2,std::min(cx,cy)/2)) distance[0].seed(p);
            if (wing>=0 && std::any_of(prediction,prediction+count,[&](int q) {
                return distanceBetween(p,q)<=1;
            })) distance[1].seed(p);
        });
        distance[0].expand(e,2);
        if (!first) {
            distance[1].expand(e,2);
            assignNearest(e,0,distance[1],disruptor);
        }
    }
};

struct CenterPlan {
    int center = 0, worker = -1;
    int wing[MaxMasons]{};
    Byte castle[Cells]{};
    Distance work, wings[2], wingWork[2];
    int wingCastle[2]{};

    bool approaching(int from) const {
        return work[from]>1 && work[from]<Inf;
    }

    bool advances(const Engine& e, int from, const Choice& choice) const {
        if (choice.action.type==MOVE) return work[choice.p]<work[from];
        return choice.action.type==BUILD && !e.layout->castleInterior[choice.p] &&
            touches(choice.p,[&](int q) { return castle[q] && !(e.closed[q]&1); });
    }

    void init(const Engine& e, const Index* spawn) {
        if (e.width*e.height>225 || e.count<3 || e.count>4) return;
        const int cx = (e.width+1)/2, cy = (e.height+1)/2;
        center = cy*Stride+cx;
        if (e.terrain[center]!=CASTLE ||
            countAdjacent(center,[&](int p) { return e.terrain[p]==CASTLE; })<3 ||
            !(e.terrain[center+Step[1]]==POND || e.terrain[center+Step[3]]==POND ||
              e.terrain[center+Step[5]]==POND || e.terrain[center+Step[7]]==POND)) {
            center = 0;
            return;
        }
        int sx = 0, sy = 0;
        CellQueue cluster;
        castle[center] = 1;
        cluster.push(center);
        cluster.drain([&](int p) {
            for (int d = 2; d<=8; d+=2) {
                int q = p+Step[d];
                if (castle[q] || e.terrain[q]!=CASTLE || distanceBetween(q,center)>3) continue;
                castle[q] = 1;
                cluster.push(q);
            }
        });
        int best = Inf;
        for (int i = 0; i<e.count; ++i) {
            int p = spawn[i] ? spawn[i] : e.pos[0][i];
            if (!p) continue;
            sx += p%Stride-cx;
            sy += p/Stride-cy;
            int distance = Inf;
            for (int j = 0; j<cluster.size; ++j)
                distance = std::min(distance,distanceBetween(p,cluster.cells[j]));
            if (distance<best) best = distance, worker = i;
        }
        if (worker<0 || distanceBetween(spawn[worker] ? spawn[worker] : e.pos[0][worker],center)>5) {
            center = 0;
            return;
        }
        const bool horizontalWings = std::abs(sy)>=std::abs(sx);
        auto offset = [&](int p) { return horizontalWings ? p%Stride-cx : p/Stride-cy; };
        int leftWorker = -1, leftOffset = Inf;
        for (int i = 0; i<e.count; ++i) {
            if (i==worker) continue;
            wing[i] = 1;
            int lateral = offset(spawn[i] ? spawn[i] : e.pos[0][i]);
            if (lateral<leftOffset) {
                leftOffset = lateral;
                leftWorker = i;
            }
        }
        wing[leftWorker] = -1;
        int approach[2]{Inf,Inf};
        for (int j = 0; j<e.layout->castleCount; ++j) {
            int p = e.layout->castles[j];
            if (castle[p] || std::abs(offset(p))<2 || (e.territory[p]&1)) continue;
            int direction = offset(p)>0;
            for (int i = 0; i<e.count; ++i) {
                if (i==worker || (wing[i]>0)!=direction || !e.pos[0][i]) continue;
                int cost = 2*distanceBetween(p,e.pos[0][i]) + (e.layout->home[p]==2 ? 2 : 0);
                if (cost<approach[direction]) {
                    approach[direction] = cost;
                    wingCastle[direction] = p;
                }
            }
        }
        for (int i = 0; i<2; ++i) {
            if (!wingCastle[i]) continue;
            for (int d = 2; d<=8; d+=2) {
                int p = wingCastle[i]+Step[d];
                if (!e.wall[p] && e.terrain[p]!=CASTLE && !e.layout->castleInterior[p])
                    wingWork[i].seedWork(e,p,2);
            }
            wingWork[i].expand(e,2);
        }
        eachCell(e.width,e.height,[&](int p) {
            if (castle[p] && !(e.closed[p]&1)) {
                for (int d = 2; d<=8; d+=2) {
                    int q = p+Step[d];
                    if (!e.wall[q] && e.terrain[q]!=CASTLE && !e.layout->castleInterior[q])
                        work.seedWork(e,q,2);
                }
            }
            if (!pass(e,p,2)) return;
            int lateral = offset(p);
            if (distanceBetween(p,center)<=4 && std::abs(lateral)>=2)
                wings[lateral>0].seed(p);
        },1);
        work.expand(e,2);
        wings[0].expand(e,2);
        wings[1].expand(e,2);
    }
};

struct DestroyHistory {
    int lastDestroyTurn[MaxMasons][Cells]{};
    Byte repeatCount[MaxMasons][Cells]{};

    bool recent(int agent, int cell, int turn) const {
        const int previous = lastDestroyTurn[agent][cell];
        return previous && turn > previous && turn-previous <= DestroyWindow;
    }

    int penalty(int agent,int cell,int turn) const {
        return recent(agent,cell,turn) ? RepeatDestroyPenalty*repeatCount[agent][cell] : 0;
    }

    void record(int agent, int cell, int turn) {
        auto& count = repeatCount[agent][cell];
        count = recent(agent,cell,turn) ? Byte(std::min(255,int(count)+1)) : Byte(1);
        lastDestroyTurn[agent][cell] = turn;
    }
};

struct ChokepointMonitor {
    int gap = 0;
    Distance approach;

    void init(const Engine& e, Clock::time_point deadline) {
        if (std::none_of(e.wallRows[1].begin(),e.wallRows[1].end(),[](Row row) { return row!=0; })) return;
        const Rows outside = e.flood(2);
        int best = 0;
        for (int y = 1; y <= e.height; ++y) {
            if (Clock::now() >= deadline) break;
            for (int p = y*Stride+1; p <= y*Stride+e.width; ++p) {
                if (e.wall[p] || e.terrain[p]==CASTLE || !(outside[y]&columnBit(p)) ||
                    countAdjacent(p,[&](int q) { return e.wall[q]==2; },1)<2) continue;
                if (Clock::now() >= deadline) break;
                const Rows sealed = e.flood(2,p);
                int area = -1, castles = 0;
                for (int row = 1; row <= e.height; ++row) {
                    Row closed = outside[row] & ~sealed[row];
                    for (int q = row*Stride+1; closed; ++q) {
                        if (closed&1) {
                            ++area;
                            castles += e.terrain[q]==CASTLE;
                        }
                        closed >>= 1;
                    }
                }
                const int value = area*e.territoryBonus+castles*e.castleBonus;
                if ((area>=3 || castles) && value>best) {
                    best = value;
                    gap = p;
                }
            }
        }
        if (gap && e.terrain[gap]!=POND) {
            approach.seed(gap);
            approach.expand(e,2,2);
        }
    }

    bool active(const Engine& e, int p) const {
        return gap && p==gap && !e.wall[p];
    }
};

struct Breach {
    int target[MaxMasons]{};
    Distance distance[MaxMasons];
    int assigned = 0;
    Byte patience[Cells]{}, keystone[Cells]{}, closingJoint[Cells]{};

    void init(const Engine& e, const Phase& phase, const DestroyHistory& history, int gap, const Index* spawn) {
        Byte seen[Cells]{};
        CellQueue perimeter;
        int best = 0;
        for (int start=Stride+1; start<=e.height*Stride+e.width; ++start) {
            if (seen[start] || e.wall[start]!=2) continue;
            int loX=Stride, hiX=0, loY=Stride, hiY=0, edges=0, ends=0, end[2]{};
            CellQueue queue;
            seen[start] = 1;
            queue.push(start);
            queue.drain([&](int p) {
                int x = p%Stride, y = p/Stride;
                loX=std::min(loX,x); hiX=std::max(hiX,x);
                loY=std::min(loY,y); hiY=std::max(hiY,y);
                int links=0;
                for (int d=1; d<=8; ++d) {
                    int q=p+Step[d];
                    if (!(d&1) && (e.closed[q]&2)) ++edges;
                    if (e.wall[q]!=2) continue;
                    ++links;
                    if (!seen[q]) {
                        seen[q] = 1;
                        queue.push(q);
                    }
                }
                if (links<=1 && ends<3) {
                    if (ends<2) end[ends]=p;
                    ++ends;
                }
            });
            int n = queue.size, dx = hiX-loX, dy = hiY-loY;
            // A nearly closed diagonal chain spans both axes with few loose ends.
            bool large = dx>=3 && dy>=3 && dx*dy>=20 &&
                         (edges>=6 || (n>=dx+dy-1 && ends<=2));
            const bool touchesGap = gap && std::any_of(queue.cells,queue.cells+n,[&](int p) {
                return distanceBetween(p,gap)==1;
            });
            const int missing = touchesGap ? 1 : (ends==2 ? distanceBetween(end[0],end[1])-1 : n);
            const int completion = 100*n/(n+missing);
            const bool closingArc = !phase.closing && !edges && n>=6 && dx>=3 && dy>=3 &&
                (large || touchesGap) && missing<=2;
            bool closedCastle = false;
            int key = 0, keyQuality = -1;
            for (int j = 0; j < n; ++j) {
                const int p = queue.cells[j];
                patience[p] = missing>=3 && !edges;
                closedCastle |= touches(p,[&](int q) { return e.terrain[q]==CASTLE && (e.closed[q]&2); });
                const int quality = connector(e,p,2);
                if (closingArc && quality>=7) closingJoint[p] = 1;
                if (quality>keyQuality) { key = p; keyQuality = quality; }
            }
            const bool ready = edges>=4 || closedCastle || (n>=4 && missing<=2);
            if (ready) keystone[key] = 1;
            if (!ready && !phase.sprint && !phase.forceRaid) continue;
            if (!closingArc && (!large || (!phase.first && !ready)) && !phase.forceRaid &&
                !(phase.raid && ready && n>=6)) continue;
            // Bounding-box interior estimates unfinished rings; confirmed adjacency adds value.
            int value = (std::max(0,dx-1)*std::max(0,dy-1) + edges)*e.territoryBonus;
            for (int j = 0; j < e.layout->castleCount; ++j) {
                const int p = e.layout->castles[j];
                if (p%Stride>loX && p%Stride<hiX && p/Stride>loY && p/Stride<hiY)
                    value += e.castleBonus;
            }
            value = (value+n*e.wallBonus)*completion/100;
            if (value>best) {
                best=value;
                perimeter.size = n;
                std::copy_n(queue.cells,n,perimeter.cells);
            }
        }
        if (!perimeter.size) return;
        Distance reach[MaxMasons];
        for (int i = 0; i < e.count; ++i) {
            if (e.pos[0][i]) reach[i].seed(e.pos[0][i]);
            reach[i].expand(e,2);
        }
        int limit = !phase.forceRaid && !phase.raid && (phase.early || phase.finish) ? 2 : 3;
        while (assigned<limit) {
            int top=-100000, mason=-1, brick=0;
            for (int j = 0; j < perimeter.size; ++j) {
                int p = perimeter.cells[j], separation = 6, guards = 0;
                for (int i=0; i<e.count; ++i) {
                    if (target[i]) separation = std::min(separation,distanceBetween(p,target[i]));
                    int delta=std::abs(p-int(e.pos[1][i]));
                    guards += delta==1 || delta==Stride;
                }
                if (!separation) continue;
                int quality=(phase.first ? 5 : 9)*connector(e,p,2)+5*separation-24*guards;
                if (closingJoint[p]) quality += 28;
                for (int i=0; i<e.count; ++i) {
                    if (target[i] || spawn[i]) continue;
                    int steps=Inf;
                    for (int d=2; d<=8; d+=2)
                        steps=std::min(steps,int(reach[i][p+Step[d]]));
                    if (steps>=std::min(phase.turns,Inf)) continue;
                    int v=quality-steps*(phase.sprint ? 30 : 12)-history.penalty(i,p,phase.targetTurn);
                    if (v>top) { top=v; mason=i; brick=p; }
                }
            }
            if (mason<0) break;
            target[mason]=brick;
            ++assigned;
            distance[mason].seedWork(e,brick,2);
            distance[mason].expand(e,2);
        }
    }
};

int manhattan(int a,int b) {
    return std::abs(a%Stride-b%Stride)+std::abs(a/Stride-b/Stride);
}

struct WallDefense {
    int criticalWall[Cells]{}, buffer[Cells]{};

    void init(const Engine& e, Clock::time_point deadline) {
        std::array<bool,Cells> checked{};
        for (int p : e.pos[1]) {
            if (Clock::now() >= deadline) return;
            if (!p) continue;
            for (int dy = -CriticalThreatRadius; dy <= CriticalThreatRadius; ++dy) {
                const int span = CriticalThreatRadius-std::abs(dy);
                for (int dx = -span; dx <= span; ++dx) {
                    const int x = p%Stride+dx, y = p/Stride+dy;
                    if (x < 1 || x > e.width || y < 1 || y > e.height) continue;
                    const int wall = y*Stride+x;
                    if (e.wall[wall]!=1) continue;
                    if (!checked[wall]) {
                        if (Clock::now() >= deadline) return;
                        checked[wall] = true;
                        if (countAdjacent(wall,[&](int q) { return e.wall[q]==1; },1) < 2) continue;
                        Engine after = e;
                        after.wall[wall] = 0;
                        after.wallRows[0][y] &= ~columnBit(wall);
                        after.territory[wall] = 0;
                        after.evaluate(1);
                        const int loss = e.score[0]-after.score[0];
                        if (loss >= CriticalWallLoss) criticalWall[wall] = 8*loss;
                    }
                    if (!criticalWall[wall]) continue;
                    for (int d = 2; d <= 8; d += 2) {
                        const int q = wall+Step[d];
                        if (!e.wall[q] && !(e.closed[q]&1) && manhattan(q,p)<manhattan(wall,p))
                            buffer[q] = std::max(buffer[q],criticalWall[wall]);
                    }
                }
            }
        }
    }
};

bool opensLargeRing(const Engine& e, int p, int enemy) {
    Index area[4];
    int size = 0;
    bool opensOutside = false;
    for (int d = 2; d <= 8; d += 2) {
        int q = p + Step[d];
        if (e.closed[q] & enemy) area[size++] = q;
        else if (e.wall[q] != enemy) opensOutside = true;
    }
    if (!size || !opensOutside) return false;

    // Four closed tiles or a nearby castle are enough to treat this as a breach.
    for (int i = 0; i < size && size < 4; ++i) {
        if (e.terrain[area[i]] == CASTLE) return true;
        for (int d = 2; d <= 8 && size < 4; d += 2) {
            int q = area[i] + Step[d];
            if ((e.closed[q] & enemy) && std::find(area,area+size,q) == area+size)
                area[size++] = q;
        }
    }
    return size == 4;
}

struct BuildWorker {
    bool lockCore, preserveCore, expandFront, nearOpeningSite, exitRing, attack, outerShell, contested;
    int spawnCastle;
};

bool scoreBuildMove(const Engine& e, int side, const Routes& r, const Phase& phase,
                    const BuildWorker& worker, int from, int p, int d, const Byte* recentLosses,
                    const WallDefense* defense, const ChokepointMonitor* choke, Choices& moves,
                    int guideBonus, int productivity) {
    const int own = side+1, enemy = 2-side;
    const int W = e.wallBonus, T = e.territoryBonus, C = e.castleBonus;
    const int unit = W+T;
    const bool late = phase.finish;
    const bool insideCluster = side==0 && e.layout->castleInterior[p];
    const bool protectCluster = insideCluster && !phase.closing && !worker.contested &&
        !touches(p,[&](int q) { return e.occupied[q]==enemy; },1);
    if (side==0 && (e.closed[p]&own)) return false;
    int diag = 0, links = 0, gap = 0, castle = 0, core = 0, ponds = 0, homeCastle = 0;
    int pairedSeal = 0, smallGap = 0, smallPairedSeal = 0;
    bool enemyAdjacent = false, pocketInterior = false, startsPocket = false;
    bool castleGap = false;
    int safeSeal = 0;
    for (int k = 1; k <= 8; ++k) {
        int q = p + Step[k];
        ponds += e.terrain[q]==POND && e.wall[q]!=enemy;
        if (e.wall[q] == own) {
            ++links;
            diag += k & 1;
        }
        if (k & 1) continue;
        enemyAdjacent |= e.occupied[q] == enemy;
        if (e.wall[q]==3 || e.wall[q]==own || (e.closed[q]&own)) continue;
        int n = 0, adjPonds = 0, otherGap = 0;
        bool possible = true;
        for (int j = 2; j <= 8; j += 2) {
            int z = q+Step[j];
            n += e.wall[z]==own;
            adjPonds += !e.wall[z] && e.terrain[z]==POND;
            possible &= e.wall[z]!=3 && e.terrain[z]!=CASTLE;
            if (z!=p && !e.wall[z] && e.occupied[z]!=enemy) otherGap = z;
        }
        bool isCastle = e.terrain[q]==CASTLE;
        // Value progress along a shared castle perimeter even beside another castle.
        if (e.terrain[p]==POND && isCastle && !(e.territory[q]&own) && n+adjPonds>=3) {
            castle += 2*(T+C);
            if (n>=2) gap += (T+C)/2;
        }
        pocketInterior |= !e.wall[q] && !(e.territory[q]&own) && n>=1;
        if (!possible) continue;
        if (isCastle) (e.territory[q]&own ? core : castle) += (n+1)*(T+C);
        if (isCastle && e.layout->home[q]==own && !(e.territory[q]&own)) homeCastle += (n+1)*(T+C);
        int pocketValue = T+(isCastle ? C : 0);
        if (n==3) {
            gap += pocketValue;
            castleGap |= isCastle;
        }
        const bool paired = n==2 && otherGap && (phase.closing || !worker.spawnCastle) &&
            touches(otherGap,[&](int work) { return work!=from && e.occupied[work]==own; });
        if (paired) pairedSeal = std::max(pairedSeal,pocketValue);
        if (side==0 && e.count>=2 && e.terrain[q]!=CASTLE && e.terrain[q]!=POND &&
            e.terrain[p]!=POND && !touches(q,[&](int z) { return e.terrain[z]==POND; },1)) {
            startsPocket |= n==1 || n==2;
            if (n==3) smallGap += pocketValue;
            if (paired) smallPairedSeal = std::max(smallPairedSeal,pocketValue);
        }
        if (side==0 && !worker.spawnCastle && (n==3 || paired) &&
            std::none_of(e.pos[1],e.pos[1]+e.count,[&](int foe) {
                return foe && (distanceBetween(q,foe)<3 || (paired && distanceBetween(otherGap,foe)<3));
            })) safeSeal = std::max(safeSeal,pocketValue);
    }
    const int orthogonalLinks = links-diag;
    bool thick = false;
    if (side==0 && orthogonalLinks && (!castleGap || protectCluster)) {
        int corners = 0;
        for (int k = 2; k<=8; k+=2) {
            const int q = p+Step[k];
            if (e.wall[q]!=own) continue;
            const int next = k==8 ? 2 : k+2;
            if (e.wall[p+Step[next]]==own) {
                ++corners;
                thick |= e.wall[p+Step[k]+Step[next]]==own;
            }
            thick |= countAdjacent(q,[&](int z) { return e.wall[z]==own; })>=3;
        }
        thick |= corners>=2;
    }
    int bridge=r.bridgeAt(e,p,enemy);
    bool selfClaim=(e.territory[p]&own)!=0;
    bool underAlly=e.occupied[p]==own;
    const int buffer = defense ? defense->buffer[p] : 0;
    const bool spawnWall = worker.spawnCastle && !protectCluster && manhattan(p,worker.spawnCastle)==1;
    const bool poison = choke && choke->active(e,p) && (e.terrain[p]==POND || enemyAdjacent);
    int gain = W - (selfClaim ? T : 0)
                 + (((e.territory[p] & enemy) && !(e.closed[p] & enemy)) ? T : 0);
    int captured = 0;
    bool enclosesCastle = false;
    // Check the real enclosure before pruning moves, including irregular boundaries.
    if (side==0 && (r.ponds || insideCluster || thick) && links>=2) {
        const Rows outside = e.flood(own,p);
        if (touches(p,[&](int q) {
            return !e.wall[q] && !(e.closed[q]&own) && !(outside[q/Stride]&columnBit(q));
        })) {
            eachCell(e.width,e.height,[&](int q) {
                if (q==p || e.wall[q] || (outside[q/Stride]&columnBit(q))) return;
                if (!(e.closed[q]&own)) enclosesCastle |= e.terrain[q]==CASTLE;
                if (!(e.territory[q]&own) && (r.ponds || !(e.closed[q]&own)))
                    captured += T+(e.terrain[q]==CASTLE ? C : 0);
            });
        }
    }
    const bool splitsCluster = protectCluster && !gap;
    if (splitsCluster) castle = core = homeCastle = 0;
    const bool smallPocket = side==0 && (phase.opening || phase.early) && links<=1 &&
        startsPocket && !smallGap && !gap && !captured && !castle && !core &&
        !e.layout->castleRim[p] && !ponds && bridge!=2;
    if (smallPocket) {
        if (pairedSeal<=smallPairedSeal) pairedSeal = 0;
        safeSeal = 0;
    }
    const int captureGuide = splitsCluster && enclosesCastle ? std::min(captured,2*T) : captured;
    int g = (phase.spread*diag + links)*T + phase.pocket*castle +
            (late ? 12 : 4)*gap + phase.bricks*W + (late ? 5 : 1)*core + buffer + 12*captureGuide;
    if (smallPocket) g -= 12*unit;
    if (thick && (protectCluster || (captured<3*T && !enclosesCastle))) g -= 26*unit;
    if (splitsCluster && enclosesCastle) g -= 25*unit;
    if (side==0 && e.count>=3 && diag && !orthogonalLinks && !selfClaim && !smallPocket &&
        countAdjacent(p,[&](int q) {
            return !e.wall[q] && !e.territory[q] && e.terrain[q]!=POND;
        })>=3) g += 10*unit;
    if (side==0 && e.layout->castleRim[p] && !smallPocket &&
        (links || ponds || e.terrain[p]==POND ||
         touches(p,[&](int q) { return q!=from && e.occupied[q]==own; },1)))
        g += 18*unit;
    if (side==0 && e.count>=3) {
        const bool teammateNearby = std::any_of(e.pos[0],e.pos[0]+e.count,[&](int ally) {
            return ally && ally!=from && distanceBetween(p,ally)<=5;
        });
        if (bridge==2) g += 8*T;
        if (captureGuide>=4*T) g += 6*captureGuide;
        if (teammateNearby && diag && touches(p,[&](int q) {
            return e.wall[q]==own && touches(q,[&](int z) { return z!=p && e.wall[z]==own; },1);
        },1)) g += 4*T;
        if (teammateNearby && bridge==2 && !smallPocket) g += 4*T;
    }
    if (phase.counter) {
        g += 3*homeCastle;
        if (e.layout->home[p]==own && links) g += (2+diag)*unit;
    }
    if (side==0 && selfClaim && !captured && !gap && !pairedSeal && !buffer && bridge!=2 && !core && !spawnWall && !poison)
        return false;
    const bool closeRegion = gap || bridge==2 || captured || pairedSeal;
    if (side==0 && !closeRegion && !guideBonus && r.perimeterCenter &&
        (!worker.spawnCastle || manhattan(worker.spawnCastle,r.perimeterCenter)<r.perimeterRadius) && !worker.attack) {
        int radius = manhattan(p,r.perimeterCenter);
        if (radius==r.perimeterRadius) g += 40*unit;
        if (radius<r.perimeterRadius && !spawnWall && !buffer) g -= 26*unit;
    }
    if (spawnWall) g += 30*unit;
    if (side==0 && !links && !castle && !gap && !buffer && !poison && !spawnWall)
        g -= 9*unit;
    if (side==0 && r.scorer>=0 && from==e.pos[0][r.scorer] && r.scoringWall[p])
        g += 32*unit;
    if (side==0 && !worker.spawnCastle) {
        if (bridge==2 || (links>=2 && pocketInterior)) g += 6*T+4*unit;
        if (safeSeal && (worker.contested || (recentLosses && recentLosses[p]))) g += 4*safeSeal;
        if (worker.outerShell && (bridge || (e.terrain[p]==POND && links))) g += 6*T;
        if (poison) g += 14*unit;
    }
    if (worker.lockCore) {
        g += 4*castle + 10*gap;
        if (!castle && !gap && !core) g -= (links ? 2 : 4)*unit;
    }
    if (bridge==2) g += (8+2*std::min(phase.spread,8))*T;
    else if (bridge==1 && (!worker.preserveCore || e.core[side])) g += (3+std::min(phase.spread,6))*T;
    if (worker.expandFront && !closeRegion && !guideBonus && links && !selfClaim && r.frontier[from]<=2)
        g += (phase.wide ? 5 : 2)*T;
    // A teammate can hold this junction while the wall closes the gap.
    if (underAlly && (gap || bridge==2)) g += 2*unit;
    if (worker.nearOpeningSite && !selfClaim && (castle || diag))
        g += (castle ? 10 : 4)*unit + 2*diag*T;
    if (phase.closing) {
        g += (late ? 10 : 5)*gap;
        if (bridge==2) g += (late ? 8 : 4)*T;
    }
    if (links>=2) g += (late ? 9 : 3)*T;
    if (phase.early && diag && links<=2) g += (2+ponds)*T;
    if (phase.early && !links && ponds) g += ponds*T;
    // The exact score already charges W-T (-20 at tournament weights).
    // Also deprioritize consuming scored land unless it seals a valuable gap.
    bool scoringSeal = gap || core || pairedSeal;
    if (selfClaim) g -= scoringSeal ? 4*T : 14*unit;
    if (worker.exitRing && selfClaim && !scoringSeal && !castle) g -= 12*unit;
    // A new isolated ring needs at least three more walls after this one.
    int need = std::max(0,3-links);
    if (!gap && !castle && !core && phase.sprint)
        g -= need*T*(need>=phase.turns ? 3 : 1);
    // A pond wall extends our boundary without sacrificing walkable space.
    if (e.terrain[p] == POND && !(e.territory[p] & own)) {
        g += T * (1 + diag + (links >= 2 ? 3 : 0) + (phase.early ? ponds+2 : 0));
        int dryAccess = countAdjacent(p,[&](int q) { return pass(e,q,own); });
        if (links>=2 || castle || gap)
            g += (phase.pond + 2*std::max(0,3-dryAccess))*T;
        if (castle || gap) g += 2 * unit;
    }
    if (worker.attack && r.raid[from] > 0) g -= 3*unit;
    int sealPriority = 18*gap + (phase.lastTurn ? 14 : (phase.finish ? 9 : 5))*pairedSeal;
    const bool unsafe = recentLosses && recentLosses[p] && enemyAdjacent && !buffer &&
        !(phase.lastTurn && (gap >= T+C || gap >= 4*T));
    if (unsafe) {
        g = std::min(4*unit,g) - 28*unit;
        sealPriority = 0;
    }
    if (!gap && !castle && !core && !touches(from,[&](int q) {
            return q!=p && !e.wall[q] && pass(e,q,own);
        },1)) g -= 25*unit;
    if (phase.lastTurn && gap > 0) g += 6*gap;
    g += splitsCluster ? std::min(0,guideBonus)-65*unit : guideBonus+productivity;
    moves.add({{BUILD,d},p,16*gain+sealPriority+g,g});
    return closeRegion && !unsafe;
}

void generateLegalMoves(const Engine& e, int side, const Routes& r, const Phase& phase,
                        Choices* out, const Breach* raid = nullptr, const Opening* opening = nullptr,
                        const Byte* recentLosses = nullptr, const DestroyHistory* history = nullptr,
                        const WallDefense* defense = nullptr, const ChokepointMonitor* choke = nullptr,
                        const Index (*posHistory)[4] = nullptr, const Byte* lastMoveDir = nullptr,
                        const Byte* idleStreak = nullptr, const TerritoryGuide* territoryGuide = nullptr,
                        const CenterPlan* centerPlan = nullptr) {
    bool late = phase.finish;
    const int own = side+1, enemy = 2-side;
    const int W = e.wallBonus, T = e.territoryBonus, C = e.castleBonus;
    const int unit = W + T;
    const bool buildOpening = opening && phase.first && phase.opening;
    for (int i = 0; i < e.count; ++i) {
        Choices& moves = out[i];
        moves.limit = (late ? FinishChoices : MaxChoices)-1;
        int from = e.pos[side][i];
        if (!from) {
            moves.includeStay();
            continue;
        }
        const bool centerWorker = centerPlan && centerPlan->center && (phase.opening || phase.early) && i==centerPlan->worker &&
            !centerPlan->work.empty();
        const bool movingToCenter = centerWorker && centerPlan->approaching(from);
        const bool contestCenter = centerWorker && (phase.opening || movingToCenter);
        const bool wingWorker = centerPlan && centerPlan->center && i!=centerPlan->worker && (phase.opening || phase.early);
        const int flank = wingWorker && centerPlan->wing[i]>0;
        const bool seekWingCastle = wingWorker && phase.targetTurn>4 && !centerPlan->wingWork[flank].empty();
        const int spawnCastle = centerWorker || wingWorker ? 0 : r.spawnTarget[i];
        auto guideChoice = [&](Action a) {
            return territoryGuide && a.type==territoryGuide->action[i].type &&
                a.dir==territoryGuide->action[i].dir ? territoryGuide->strength[i] : 0;
        };
        const bool drySpell = idleStreak && idleStreak[i]>=3;
        const int productivity = drySpell && !phase.lastTurn
            ? 3*std::min(4,int(idleStreak[i])-2)*unit : 0;
        int goal = raid && !spawnCastle ? raid->target[i] : 0;
        const int castleDistance = r.castle[from];
        const bool flexible = phase.wide || phase.pond;
        bool assigned = !contestCenter && goal && e.wall[goal]==enemy && raid->distance[i][from]<phase.turns;
        bool attack = assigned || (!contestCenter && !spawnCastle && (!raid || !raid->assigned) &&
                                  i == r.attacker && r.raid[from] < phase.turns && !phase.early);
        const bool outerShell = !spawnCastle && !attack && !r.shell.empty();
        bool contest=!contestCenter && opening && opening->disruptor[i];
        bool preserveCore = r.preserveCore[i];
        bool lockCore=(buildOpening || preserveCore) && !e.core[side];
        bool exitRing = r.outward[from]>0 && r.outward[from]<Inf;
        bool expandFront = !spawnCastle && !attack && !contest && !preserveCore && r.frontier[from]<Inf &&
            (phase.defend || ((e.core[side] || flexible) && castleDistance>(flexible ? 2 : 4)));
        bool nearOpeningSite = buildOpening && phase.firstFrame &&
            (castleDistance<=2 || opening->distance[0][from]<=2);
        const bool contested = !spawnCastle && side==0 && touches(from,[&](int q) {
            return e.occupied[q]==enemy || (recentLosses && recentLosses[q]);
        },1);
        const BuildWorker worker{lockCore,preserveCore,expandFront,nearOpeningSite,exitRing,attack,
                                 outerShell,contested,spawnCastle};
        int castleWeight = 4*unit+phase.pocket*C;
        if (expandFront && castleDistance>2) castleWeight /= 3;
        else if (nearOpeningSite) castleWeight /= 2;
        int urgency = (phase.forceRaid ? 40 : (phase.early ? 15 : 26))+phase.raid;
        bool canSeal = false;
        for (int d = 2; !movingToCenter && d <= 8; d += 2) {
            const int p = e.target(side,i,{BUILD,d});
            if (!p) continue;
            const int productiveBuild = productivity && !(e.territory[p]&own) && touches(from,[&](int q) {
                return q!=p && !e.wall[q] && !e.occupied[q] && pass(e,q,own);
            },1) ? productivity : 0;
            int roleBonus = 0;
            if (centerWorker && centerPlan->advances(e,from,{{BUILD,d},p,0,0})) {
                bool lost = recentLosses && recentLosses[p];
                bool threatened = std::any_of(e.pos[1],e.pos[1]+e.count,[&](int foe) {
                    return foe && distanceBetween(p,foe)<=2;
                });
                roleBonus = lost && threatened ? -28*unit : 20*unit;
                if (e.terrain[p]==POND && !lost && !threatened) roleBonus += 8*unit;
                if (phase.targetTurn<=2) roleBonus += 32*unit;
            } else if (wingWorker && distanceBetween(p,centerPlan->center)<=5) {
                bool connected = touches(p,[&](int q) { return e.wall[q]==own; },1);
                bool pond = e.terrain[p]==POND || touches(p,[&](int q) { return e.terrain[q]==POND; },1);
                roleBonus = connected ? (pond ? 24 : 14)*unit : -8*unit;
                if (connected && touches(p,[&](int q) {
                    return e.wall[q]==own && distanceBetween(q,centerPlan->center)<distanceBetween(p,centerPlan->center);
                },1)) roleBonus += 8*unit;
            }
            if (seekWingCastle && manhattan(p,centerPlan->wingCastle[flank])==1 &&
                !e.layout->castleInterior[p]) roleBonus += 12*unit;
            canSeal |= scoreBuildMove(e,side,r,phase,worker,from,p,d,recentLosses,defense,
                                      spawnCastle ? nullptr : choke,moves,guideChoice({BUILD,d})+roleBonus,productiveBuild);
        }
        const bool followRegion = territoryGuide && territoryGuide->strength[i]>0;
        for (int d = 1; d <= 8; ++d) {
            int p = phase.lastTurn ? 0 : e.target(side, i, {MOVE, d});
            if (p) {
                if (movingToCenter) {
                    if (centerPlan->work[p]<centerPlan->work[from]) moves.add({{MOVE,d},p,56*unit,56*unit});
                    continue;
                }
                const int regionBonus = guideChoice({MOVE,d});
                const bool secondaryRoute = !canSeal && (!followRegion || regionBonus>0);
                auto toward = [&](const Distance& field) { return field[from]-field[p]; };
                int progress = preserveCore ? std::clamp(toward(r.guard),-1,1) :
                    (castleDistance==Inf ? 0 : std::clamp(toward(r.castle),-1,1));
                int chase = assigned ? std::clamp(toward(raid->distance[i]),-1,1) : toward(r.raid);
                int space = countAdjacent(p,[&](int q) {
                    return !e.wall[q] && e.terrain[q]!=CASTLE && !(e.territory[q]&own);
                });
                int g = space*unit+(attack ? chase*urgency*unit : progress*castleWeight);
                if (centerWorker && centerPlan->work[p]<Inf)
                    g += (phase.targetTurn<=2 ? 56 : 24)*unit*
                        std::clamp(int(centerPlan->work[from])-int(centerPlan->work[p]),-1,1);
                if (wingWorker) {
                    const Distance& wingRoute = seekWingCastle ? centerPlan->wingWork[flank] : centerPlan->wings[flank];
                    if (wingRoute[from]<Inf && wingRoute[p]<Inf)
                        g += 20*unit*std::clamp(int(wingRoute[from])-int(wingRoute[p]),-1,1);
                }
                if (spawnCastle) {
                    const int advance = r.spawnRoute[i].empty()
                        ? distanceBetween(from,spawnCastle)-distanceBetween(p,spawnCastle)
                        : toward(r.spawnRoute[i]);
                    g = space*unit+16*unit*std::clamp(advance,-1,1);
                } else {
                    if (opening && !assigned)
                        g += std::clamp(toward(opening->distance[contest]),-1,1) *
                             (contest ? 22 : (nearOpeningSite ? 5 : (lockCore ? 12 : 9)))*unit;
                    if (secondaryRoute && expandFront) g += std::clamp(toward(r.frontier),-1,1)*(9+phase.spread)*unit;
                    if (phase.counter && !r.homeCastle.empty())
                        g += std::clamp(toward(r.homeCastle),-1,1)*10*unit;
                    if (defense) g += defense->criticalWall[p];
                    if (exitRing && !assigned) g += toward(r.outward)*(late ? 8 : 24)*unit;
                    if (!attack && r.shore[from]<=5)
                        g += toward(r.shore)*((late ? 5 : phase.spread)+phase.pond)*T;
                    if (secondaryRoute && outerShell) g += 8*unit*std::clamp(toward(r.shell),-1,1);
                    if (choke && choke->active(e,choke->gap)) {
                        if (p==choke->gap) g += 18*unit;
                        else if (choke->approach[p]==1 && choke->approach[from]==2) g += 9*unit;
                    }
                }
                if (secondaryRoute && !spawnCastle && !attack && r.perimeterWork[from]<=3)
                    g += 24*unit*std::clamp(toward(r.perimeterWork),-1,1);
                if (i==r.scorer) g += 36*unit*std::clamp(toward(r.scoringRoute),-1,1);
                if (posHistory) {
                    if (p==posHistory[i][1]) g -= 14*unit;
                    else if (p==posHistory[i][2]) g -= 8*unit;
                    if (d==lastMoveDir[i] && g>0) g += 2*unit;
                }
                g += regionBonus;
                moves.add({{MOVE,d},p,g-unit,g});
            }
            if (movingToCenter || (d&1)) continue;
            p = from+Step[d];
            if (e.wall[p] == enemy) {
                bool inside = touches(p,[&](int q) { return e.closed[q]&enemy; });
                int connection = connector(e,p,enemy);
                int g = (attack ? 5*unit : 0) + (inside ? 4*unit : 0);
                g += connection*unit + (phase.sprint ? 5*W : 0);
                if (spawnCastle && manhattan(p,spawnCastle)!=1) g -= 16*unit;
                if (raid && !spawnCastle) {
                    if (raid->patience[p] && !phase.sprint) g -= 8*unit;
                    if (raid->keystone[p]) g += 22*unit+8*connection;
                    if (!phase.closing && raid->closingJoint[p]) g += 12*unit;
                }
                if (contest) g+=16*unit;
                if (assigned && p==goal) g += ((phase.forceRaid ? 44 : 28)+phase.raid)*unit;
                if (phase.closing) {
                    if (inside && opensLargeRing(e,p,enemy)) g += (late ? 12 : 6)*unit;
                    else {
                        if (!raid || !raid->keystone[p]) g -= (late ? 7 : 2)*unit;
                        if (!inside && !connection) g -= 4*unit;
                    }
                }
                if (phase.counterEarly && (e.layout->home[p]==0 || touches(p,[&](int q) {
                        return e.wall[q]!=3 && e.layout->home[p]!=e.layout->home[q];
                    }))) g -= MidlineDestroyPenalty;
                const int repeat = history ? history->penalty(i,p,phase.targetTurn) : 0;
                if (!repeat && !phase.counterEarly) g += productivity;
                g += guideChoice({DESTROY,d});
                moves.add({{DESTROY,d},p,16*W+g-repeat,g,repeat});
            }
        }
        const bool holdGap = !spawnCastle && !phase.lastTurn && choke && choke->active(e,from) &&
            std::any_of(e.pos[1],e.pos[1]+e.count,[&](int foe) {
                return foe && distanceBetween(from,foe)<=2;
            });
        moves.includeStay(holdGap ? 8*unit : (drySpell && !phase.lastTurn ? -10*unit : 0));
    }
}

struct Group {
    Byte pick[MaxMasons]{};
    int priority = 0, guide = 0, repeatPenalty = 0;
    bool allows(const Choices* moves, int end, int p, int skip = -1) const {
        if (!p) return true;
        for (int j = 0; j < end; ++j)
            if (j!=skip && moves[j].list[pick[j]].p==p) return false;
        return true;
    }
    Plan plan(const Choices* moves, int count) const {
        Plan result;
        for (int i = 0; i < count; ++i) result.a[i] = moves[i].list[pick[i]].action;
        return result;
    }
};

int combine(const Choices* moves, int count, int limit, Group* groups, bool buildsOnly = false) {
    int n = 1;
    groups[0] = {};
    Group next[Joint];
    for (int i = 0; i < count; ++i) {
        int size = 0;
        for (int j = 0; j < n; ++j) {
            const Group& prev = groups[j];
            for (int k = 0; k < moves[i].n; ++k) {
                const Choice& c = moves[i].list[k];
                if (buildsOnly && c.action.type != BUILD && c.action.type != STAY) continue;
                int v = prev.priority + c.priority;
                if (size == limit && v <= next[size-1].priority) break;
                if (!prev.allows(moves,i,c.p)) continue;
                int at = size < limit ? size++ : limit-1;
                while (at && next[at-1].priority < v) {
                    next[at] = next[at-1];
                    --at;
                }
                next[at] = prev;
                next[at].pick[i] = Byte(k);
                next[at].priority = v;
                next[at].guide += c.guide;
                next[at].repeatPenalty += c.repeatPenalty;
            }
        }
        n = size;
        std::copy_n(next,n,groups);
    }
    return n;
}

// Include individual deviations even when many equal-valued builds fill the beam.
int diversify(const Choices* moves, int count, Group* groups, int n, int capacity) {
    for (int k = 0; k < MaxChoices && n < capacity; ++k) {
        for (int i = 0; i < count && n < capacity; ++i) {
            if (k >= moves[i].n || groups[0].pick[i] == k) continue;
            Group g = groups[0];
            const Choice& c = moves[i].list[k];
            const Choice& old = moves[i].list[g.pick[i]];
            g.pick[i] = Byte(k);
            g.guide += c.guide - old.guide;
            g.priority += c.priority - old.priority;
            g.repeatPenalty += c.repeatPenalty - old.repeatPenalty;
            if (g.allows(moves,count,c.p,i)) groups[n++] = g;
        }
    }
    return n;
}

// Diversification can repeat a complete plan the combination beam already kept.
int uniqueGroups(Group* groups,int size,int count) {
    std::uint32_t keys[Joint + MaxMasons*MaxChoices + 1];
    int n=0;
    for (int i=0;i<size;++i) {
        std::uint32_t key=0;
        for (int j=0;j<count;++j) key=(key<<4)|groups[i].pick[j];
        if (std::find(keys,keys+n,key)!=keys+n) continue;
        keys[n]=key;
        if (n!=i) groups[n]=groups[i];
        ++n;
    }
    return n;
}

Plan greedyReply(const Choices* moves, int count) {
    Group group;
    for (int i = 0; i < count; ++i)
        while (!group.allows(moves,i,moves[i].list[group.pick[i]].p)) ++group.pick[i];
    return group.plan(moves,count);
}

struct Node {
    Engine state;
    Plan first;
    int rank = 0, history = 0;
    std::uint64_t key = 0;
};

std::uint64_t hashState(const Engine& e) {
    std::uint64_t h = 14695981039346656037ULL;
    eachCell(e.width,e.height,[&](int p) {
        h = (h ^ (e.wall[p] | (e.territory[p] << 2))) * 1099511628211ULL;
    });
    for (const auto& team : e.pos)
        for (int p : team) h = (h ^ p) * 1099511628211ULL;
    return h;
}

struct Beam {
    Node nodes[Width];
    int order[Width]{}, n = 0, limit = Width;
    const Node& operator[](int i) const { return nodes[order[i]]; }
    bool rejects(int rank) const { return n==limit && rank<=(*this)[n-1].rank; }

    void insert(Node& child) {
        if (rejects(child.rank)) return;
        child.key = hashState(child.state);
        int slot = n;
        for (int i = 0; i < n; ++i) {
            if ((*this)[i].key != child.key) continue;
            if ((*this)[i].rank >= child.rank) return;
            slot = order[i];
            for (int j = i+1; j < n; ++j) order[j-1] = order[j];
            --n;
            break;
        }
        if (n == limit) slot = order[--n];
        int j = n;
        while (j && (*this)[j-1].rank < child.rank) {
            order[j] = order[j-1];
            --j;
        }
        order[j] = slot;
        nodes[slot] = child;
        ++n;
    }
};

bool reply(Engine& state, const Phase& phase, const PondClusters& ponds, bool fullReply,
           int remaining, bool closing, Clock::time_point deadline) {
    if (Clock::now() >= deadline) return false;
    bool finalReply = fullReply && remaining==2;
    Routes routes(state,1,phase,finalReply ? &ponds : nullptr,fullReply);
    Choices choices[MaxMasons];
    const int count = state.count;
    if (Clock::now() >= deadline) return false;
    generateLegalMoves(state,1,routes,phase,choices);
    if (!fullReply) {
        state.play(1,greedyReply(choices,count).a);
        return true;
    }

    Group groups[64];
    int n = combine(choices,count,finalReply ? 24 : 6,groups);
    if (finalReply) n += combine(choices,count,16,groups+n,true);
    n = uniqueGroups(groups,diversify(choices,count,groups,n,finalReply ? 64 : 16),count);
    const Engine before = state;
    int worst = 1000000000;
    for (int i = 0; i < n; ++i) {
        if (i && Clock::now()>=deadline) return false;
        Engine response = before;
        response.play(1,groups[i].plan(choices,count).a);
        int value = 32*(response.score[0]-response.score[1]);
        if (remaining > 2) {
            value -= groups[i].guide;
            if (closing) value += 6*(before.castleBonus+before.territoryBonus)*response.closedCastleLead;
        }
        if (value < worst) {
            worst = value;
            state = response;
        }
    }
    return true;
}

Plan search(const Engine& root, int remaining, int total, bool first, const Index* previousEnemy,
            const Byte* recentLosses, const DestroyHistory& history, const Index* spawnTargets,
            const Index* spawnPositions,
            const Index (*posHistory)[4], const Byte* lastMoveDir, const Byte* idleStreak,
            int budget, Clock::time_point deadline,
            StrategyPreset preset, OpponentStyle rival, TurnTelemetry* telemetry) {
    const int area = root.width * root.height;
    CenterPlan centerPlan;
    centerPlan.init(root,spawnPositions);
    const auto prepStart = Clock::now();
    const auto prepDeadline = std::min(deadline,prepStart+std::chrono::microseconds(180*budget));
    TerritoryGuide territoryGuide;
    territoryGuide.init(root,(remaining+1)/2,spawnTargets,
        std::min(prepDeadline,prepStart+std::chrono::microseconds(900)));
    ChokepointMonitor choke;
    choke.init(root,std::min(prepDeadline,Clock::now()+std::chrono::microseconds(750)));
    WallDefense defense;
    defense.init(root,std::min(prepDeadline,Clock::now()+std::chrono::milliseconds(2)));
    const int depthLimit = area >= 484 ? 16 : (area >= 361 ? 12 : (area <= 225 ? 11 : 9));
    PondClusters ponds;
    ponds.init(root);
    Breach breach;
    Phase phase(root,remaining,total,selected,first,preset,rival);
    if (telemetry) telemetry->phaseName = phase.name();
    breach.init(root,phase,history,choke.gap,spawnTargets);
    Opening opening;
    if (phase.opening) opening.init(root,first,previousEnemy);
    Beam storage[2];
    for (auto& b : storage) b.limit = area >= 484 || area <= 225 ? 24 : (area >= 361 ? 18 : 12);
    Beam* beam = &storage[0];
    Beam* next = &storage[1];
    Node start{root,{}};
    beam->insert(start);
    Plan answer;
    Index rootCenter = 0;
    int rootRadius = 0;
    int shallowBest = std::numeric_limits<int>::min();
    const int base = root.score[0] - root.score[1];

    for (int depth = 0; depth < depthLimit && remaining > 0; ++depth, remaining -= 2) {
        next->n = 0;
        if (depth) phase = Phase(root,remaining,total,selected,first,preset,rival);
        Phase opponent(root,std::max(1,remaining-1),total,Mode::Auto,!first);
        const bool late = phase.finish;
        for (int j = 0; j < beam->n; ++j) {
            if (Clock::now() >= deadline) return answer;
            const Node& parent = (*beam)[j];
            const Engine& e = parent.state;
            Routes routes(e,0,phase,&ponds,depth==0);
            if (!depth) {
                routes.routeSpawnCastles(e,spawnTargets);
                routes.assignScorer(e,phase.turns);
                routes.planPerimeter(e,phase.turns);
                rootCenter = routes.perimeterCenter;
                rootRadius = routes.perimeterRadius;
            }
            else for (int i = 0; i < e.count; ++i) {
                const int target = spawnTargets[i];
                if (target && !(e.territory[target]&1)) routes.spawnTarget[i] = Index(target);
            }
            routes.perimeterCenter = rootCenter;
            routes.perimeterRadius = rootRadius;
            Choices moves[MaxMasons];
            if (Clock::now() >= deadline) return answer;
            generateLegalMoves(e,0,routes,phase,moves,&breach,phase.opening ? &opening : nullptr,
                               depth==0 ? recentLosses : nullptr,&history,depth==0 ? &defense : nullptr,&choke,
                               depth==0 ? posHistory : nullptr,depth==0 ? lastMoveDir : nullptr,
                               depth==0 ? idleStreak : nullptr,depth==0 ? &territoryGuide : nullptr,&centerPlan);
            Group groups[Joint + MaxMasons*MaxChoices + 1];
            int n = combine(moves,e.count,depth ? 14 : Joint,groups);
            n = diversify(moves,e.count,groups,n,depth ? 22 : Joint + MaxMasons*MaxChoices);
            Group stay{};
            for (int i = 0; i < e.count; ++i) {
                stay.pick[i] = moves[i].stay;
                stay.priority += moves[i].list[stay.pick[i]].priority;
                stay.guide += moves[i].list[stay.pick[i]].guide;
            }
            groups[n++] = stay;
            n=uniqueGroups(groups,n,e.count);
            if (!depth && centerPlan.center &&
                (phase.targetTurn<=2 || ((phase.opening || phase.early) &&
                 centerPlan.approaching(e.pos[0][centerPlan.worker])))) {
                const int worker = centerPlan.worker;
                auto takesCenter = [&](const Group& group) {
                    return centerPlan.advances(e,e.pos[0][worker],moves[worker].list[group.pick[worker]]);
                };
                if (std::any_of(groups,groups+n,takesCenter))
                    n = int(std::remove_if(groups,groups+n,[&](const Group& group) {
                        return !takesCenter(group);
                    })-groups);
            }
            auto shallowRank = [&](const Plan& plan,int value) {
                const int idle = std::count_if(plan.a,plan.a+e.count,[](Action action) {
                    return action.type==STAY || action.type==DESTROY;
                });
                return value-ShallowIdlePenalty*std::max(0,idle-ShallowIdleAgents+1);
            };
            if (!depth) {
                int fallback = std::numeric_limits<int>::min();
                for (int k = 0; k < n; ++k) {
                    const Plan plan = groups[k].plan(moves,e.count);
                    const int rank = shallowRank(plan,groups[k].priority);
                    if (rank > fallback) {
                        answer = plan;
                        fallback = rank;
                    }
                }
            }
            for (int k = 0; k < n; ++k) {
                if (Clock::now() >= deadline) return answer;
                const Group& g = groups[k];
                Node child = parent;
                Plan plan = g.plan(moves,e.count);
                if (!depth) child.first = plan;
                child.state.play(0,plan.a);
                int before = child.state.score[0] - child.state.score[1] - base;
                const bool fullReply = area<=225 ? depth<=1 && k<6 : !depth && k<3;
                if (remaining > 1 && !reply(child.state,opponent,ponds,fullReply,remaining,phase.closing,deadline))
                    return answer;
                int diff = child.state.score[0] - child.state.score[1] - base;
                int control = (child.state.castleLead - root.castleLead) *
                              (e.castleBonus + e.territoryBonus);
                // Reward simultaneous holes that survived the opponent's response.
                int holes=0;
                for (int i=0; i<e.count; ++i) {
                    int q=breach.target[i];
                    if (q && e.wall[q]==2 && child.state.wall[q]!=2) ++holes;
                }
                int combo = holes>=2 ? holes*10*(e.wallBonus+e.territoryBonus) : 0;
                // An open claim can retain its score after a breach and still be vulnerable.
                int secured = phase.closing ? (e.castleBonus+e.territoryBonus) *
                    (child.state.closedCastleLead-root.closedCastleLead) : 0;
                child.history = combo + parent.history + 3*diff + before + g.guide/3 + 6*secured +
                                ((first && phase.opening ? 28 : (late ? 6 : 10)) +
                                 (phase.defend ? 12 : 0))*control - g.repeatPenalty;
                child.rank = remaining <= 2 ? 128*diff - g.repeatPenalty :
                    (phase.dagger ? 64 : 16)*diff + child.history + g.guide/2 + 10*secured;
                if (remaining>2) {
                    const int ownPotential = child.state.potential[0]-root.potential[0];
                    const int denial = root.potential[1]-child.state.potential[1];
                    const int enclosed = child.state.closedCount[0]-root.closedCount[0];
                    const bool blocked = choke.gap && choke.active(child.state,choke.gap) &&
                        child.state.occupied[choke.gap]==1;
                    child.rank += std::clamp(ownPotential+2*denial,-24,24)*e.territoryBonus/6 +
                                  12*enclosed*e.territoryBonus +
                                  (blocked ? 8*(e.wallBonus+e.territoryBonus) : 0);
                }
                if (!depth) {
                    const int shallow = shallowRank(plan,child.rank);
                    if (shallow > shallowBest) {
                        shallowBest = shallow;
                        answer = plan;
                    }
                    if (telemetry) telemetry->depthReached=1;
                }
                next->insert(child);
                if (depth && next->n) answer = (*next)[0].first;
            }
        }
        if (!next->n) break;
        // Preserve improvements discovered in the current layer if the clock expires mid-layer.
        if (depth) answer = (*next)[0].first;
        if (telemetry) telemetry->depthReached=depth+1;
        std::swap(beam,next);
    }
    return answer;
}

// GameInfo exposes the match length but no current turn.
// One worker owns the memory for each board view, including mirror matches.
struct MatchMemory {
    using Key = std::tuple<long long,bool,int,int>;
    Key key{};
    StrategyPreset preset = StrategyPreset::Auto;
    int count = 0, length = 0, calls = 0, turn = 0;
    Index enemy[MaxMasons]{}, spawnPos[MaxMasons]{}, spawnCastleTarget[MaxMasons]{};
    Index posHistory[MaxMasons][4]{}, activeSpawnTarget[MaxMasons]{};
    Byte lastMoveDir[MaxMasons]{}, idleStreak[MaxMasons]{}, targetStallTurns[MaxMasons]{};
    int bestCastleDistance[MaxMasons]{}, bestCastleWalls[MaxMasons]{};
    Byte castleCooldown[Cells]{}, pendingIdleStreak[MaxMasons]{};
    Action pendingAction[MaxMasons]{};

    void updateSpawnCastles(const Engine& e, bool firstOwnTurn) {
        if (!spawnPos[0] && firstOwnTurn) {
            std::copy_n(e.pos[0],MaxMasons,spawnPos);
            int costs[MaxMasons][Side*Side];
            for (int i = 0; i < e.count; ++i) {
                Distance reach;
                if (spawnPos[i]) reach.seed(spawnPos[i]);
                reach.expand(e,2);
                for (int j = 0; j < e.layout->castleCount; ++j) {
                    const int p = e.layout->castles[j];
                    int best = Inf;
                    if (!(e.territory[p]&1) && !castleCooldown[p]) {
                        for (int d = 2; d <= 8; d += 2) {
                            const int q = p+Step[d];
                            if (e.wall[q]==3 || e.wall[q]==1 || e.terrain[q]==CASTLE) continue;
                            for (int k = 2; k <= 8; k += 2) best = std::min(best,reach[q+Step[k]]);
                        }
                    }
                    // Work squares can tie even when one castle is closer to spawn.
                    costs[i][j] = (best<Inf && (e.layout->home[p]==1 || best<=4))
                        ? best*Stride + distanceBetween(spawnPos[i],p) : Inf*Stride;
                }
            }
            bool taken[Side*Side]{};
            for (int matched = 0; matched < e.count; ++matched) {
                int best = Inf*Stride, worker = -1, castle = -1;
                for (int i = 0; i < e.count; ++i) {
                    if (spawnCastleTarget[i]) continue;
                    for (int j = 0; j < e.layout->castleCount; ++j) {
                        if (!taken[j] && costs[i][j]<best) {
                            best = costs[i][j]; worker = i; castle = j;
                        }
                    }
                }
                if (worker<0) break;
                spawnCastleTarget[worker] = e.layout->castles[castle];
                taken[castle] = true;
            }
        }
        for (int i = 0; i < e.count; ++i) {
            Index& target = spawnCastleTarget[i];
            if (target && (e.territory[target]&1)) target = 0;
            if (target!=activeSpawnTarget[i]) {
                activeSpawnTarget[i] = target;
                bestCastleDistance[i] = target ? distanceBetween(target,e.pos[0][i]) : Inf;
                bestCastleWalls[i] = target ? countAdjacent(target,[&](int q) { return e.wall[q]==1; }) : 0;
                targetStallTurns[i] = 0;
            }
        }
    }
    bool haveWalls = false;
    Byte expectedOwn[Cells]{}, recentLosses[Cells]{};
    HomeSides home;
    DestroyHistory destroy;
    int pendingTurn = 0;
    Index pendingDestroy[MaxMasons]{};
    Byte pendingDir[MaxMasons]{};

    static MatchMemory& get(const GameInfo& game, const Engine& e) {
        static thread_local struct {
            std::array<MatchMemory,32> entries{};
            unsigned next = 0;
        } cache;
        Key key(game.id,game.first,e.width,e.height);
        for (auto& entry : cache.entries)
            if (entry.key==key) return entry;
        auto& entry = cache.entries[cache.next++ % cache.entries.size()];
        entry = MatchMemory{key};
        return entry;
    }

    int observe(const GameInfo& game, const Board& board, const Engine& e,
                const StrategyContext& context, Index* previousEnemy) {
        if (count!=e.count || length!=game.turns) {
            count = e.count;
            length = game.turns;
            calls = turn = 0;
            haveWalls = false;
            std::fill_n(enemy,MaxMasons,Index(0));
            std::fill_n(spawnPos,MaxMasons,Index(0));
            std::fill_n(spawnCastleTarget,MaxMasons,Index(0));
            for (auto& positions : posHistory) std::fill_n(positions,4,Index(0));
            std::fill_n(activeSpawnTarget,MaxMasons,Index(0));
            std::fill_n(lastMoveDir,MaxMasons,Byte(0));
            std::fill_n(idleStreak,MaxMasons,Byte(0));
            std::fill_n(targetStallTurns,MaxMasons,Byte(0));
            std::fill_n(castleCooldown,Cells,Byte(0));
            std::fill_n(recentLosses,Cells,Byte(0));
            home.reset(board);
            destroy = {};
            pendingTurn = 0;
        }
        int total = length > 0 ? length : 100, target = context.targetTurn;
        if (target >= 1) {
            for (int i = 0; i < MaxMasons; ++i) {
                int old = context.previousEnemy[i];
                if (old > 0 && old <= e.width*e.height)
                    previousEnemy[i] = ((old-1)/e.width+1)*Stride + (old-1)%e.width+1;
            }
        } else {
            int left = total - !game.first - 2*calls;
            target = total-std::max(1,left)+1;
            if (left > 2) ++calls;
            std::copy_n(enemy,MaxMasons,previousEnemy);
            std::copy_n(e.pos[1],MaxMasons,enemy);
        }
        if (target!=turn) {
            const bool adjacentTurn = target-turn==2 && turn>0;
            const int elapsedOwnTurns = turn>0 ? std::max(1,(target-turn)/2) : 1;
            for (int j = 0; j < e.layout->castleCount; ++j) {
                Byte& cooldown = castleCooldown[e.layout->castles[j]];
                cooldown = Byte(std::max(0,int(cooldown)-elapsedOwnTurns));
            }
            for (int i = 0; i < count; ++i) {
                auto& positions = posHistory[i];
                lastMoveDir[i] = 0;
                if (adjacentTurn && positions[0] && e.pos[0][i] && positions[0]!=e.pos[0][i]) {
                    const int delta = int(e.pos[0][i])-positions[0];
                    const auto direction = std::find(Step+1,Step+9,delta);
                    if (direction!=Step+9) lastMoveDir[i] = Byte(direction-Step);
                }
                if (adjacentTurn) std::copy_backward(positions,positions+3,positions+4);
                else std::fill_n(positions,4,Index(0));
                positions[0] = e.pos[0][i];

                if (adjacentTurn && pendingTurn==turn) {
                    const Action action = pendingAction[i];
                    const int p = positions[1]+Step[action.dir];
                    const bool hasConfirmation = context.confirmedOwnTurn==turn;
                    const Action confirmed = context.confirmedOwnActions[i];
                    if (hasConfirmation && (confirmed.type==BUILD || confirmed.type==DESTROY)) {
                        if (positions[1]) expectedOwn[positions[1]+Step[confirmed.dir]] = confirmed.type==BUILD;
                        idleStreak[i] = 0;
                    } else if (!hasConfirmation && !board.walls.empty() &&
                               ((action.type==BUILD && e.wall[p]==1) ||
                                (action.type==DESTROY && e.wall[p]!=2))) {
                        idleStreak[i] = pendingIdleStreak[i];
                    } else {
                        idleStreak[i] = Byte(std::min(255,int(idleStreak[i])+1));
                    }
                } else if (!adjacentTurn) {
                    idleStreak[i] = 0;
                }

                Index& castle = spawnCastleTarget[i];
                if (castle && castle==activeSpawnTarget[i] && !(e.territory[castle]&1)) {
                    const int distance = distanceBetween(castle,e.pos[0][i]);
                    const int walls = countAdjacent(castle,[&](int q) { return e.wall[q]==1; });
                    // An adjacent castle needs a larger enclosure handled by the general search.
                    const bool singleRing = !touches(castle,[&](int q) {
                        return e.terrain[q]==CASTLE || e.wall[q]==2 || e.occupied[q]==2;
                    });
                    if (singleRing && (distance<bestCastleDistance[i] || walls>bestCastleWalls[i])) {
                        bestCastleDistance[i] = std::min(distance,bestCastleDistance[i]);
                        bestCastleWalls[i] = std::max(walls,bestCastleWalls[i]);
                        targetStallTurns[i] = 0;
                    } else if (int(targetStallTurns[i])+elapsedOwnTurns>=5) {
                        castleCooldown[castle] = 8;
                        castle = activeSpawnTarget[i] = 0;
                        targetStallTurns[i] = 0;
                    } else {
                        targetStallTurns[i] = Byte(targetStallTurns[i]+elapsedOwnTurns);
                    }
                }
            }
        }
        if (pendingTurn && target > pendingTurn) {
            for (int i = 0; i < count; ++i) {
                const int p = pendingDestroy[i];
                if (!p) continue;
                const Action confirmed = context.confirmedOwnActions[i];
                if (context.confirmedOwnTurn == pendingTurn ?
                    confirmed.type==DESTROY && confirmed.dir==pendingDir[i] :
                    context.completedTurn==pendingTurn && !board.walls.empty() && e.wall[p]!=2)
                    destroy.record(i,p,pendingTurn);
            }
            pendingTurn = 0;
        }
        bool available = !board.walls.empty(), refresh = target!=turn || !available;
        bool consecutive = haveWalls && available && target-turn==2;
        eachCell(e.width,e.height,[&](int p) {
            if (refresh) {
                if (!consecutive || e.wall[p]==1) recentLosses[p] = 0;
                else if (expectedOwn[p]) recentLosses[p] = 2;
                else if (recentLosses[p]) --recentLosses[p];
            }
            expectedOwn[p] = e.wall[p]==1;
        });
        haveWalls = available;
        turn = target;
        return std::max(1,total-target+1);
    }
    void remember(int agent, int p, Action action) {
        pendingAction[agent] = action;
        pendingIdleStreak[agent] = action.type==BUILD || action.type==DESTROY
            ? 0 : Byte(std::min(255,int(idleStreak[agent])+1));
        if (action.type==DESTROY) {
            pendingDestroy[agent] = Index(p);
            pendingDir[agent] = Byte(action.dir);
        }
    }
};
} // namespace

// Called once before starting the bot worker thread.
bool setStrategyMode(const std::string& name) { return parseChoice(name,modeNames,selected); }

bool setStrategyPreset(const std::string& name) {
    StrategyPreset preset;
    if (!parseChoice(name,presetNames,preset)) return false;
    selectedPreset.store(preset,std::memory_order_relaxed);
    return true;
}

StrategyPreset getStrategyPreset() { return selectedPreset.load(std::memory_order_relaxed); }

const char* strategyPresetName(StrategyPreset preset) {
    auto index = static_cast<unsigned>(preset);
    return presetNames[index < std::size(presetNames) ? index : 0];
}

void HomeSides::reset(const Board& board) {
    *this = {};
    width = board.width;
    height = board.height;
    int sumX[2]{}, sumY[2]{};
    for (int row=0; row<height; ++row) for (int col=0; col<width; ++col) {
        const int id = board.masons[row][col];
        if (!id) continue;
        const int side = id<0;
        if (count[side] == MaxMasons) continue;
        x[side][count[side]] = col;
        y[side][count[side]++] = row;
        sumX[side] += col;
        sumY[side] += row;
    }
    axisX = sumX[0]*count[1]-sumX[1]*count[0];
    axisY = sumY[0]*count[1]-sumY[1]*count[0];
}

int HomeSides::at(int col,int row) const {
    if (!count[0] || !count[1]) return 0;
    if (axisX || axisY) {
        const int projection = axisX*(2*col-width+1)+axisY*(2*row-height+1);
        return projection > 0 ? 1 : projection < 0 ? 2 : 0;
    }
    // Symmetric spawns have no centroid axis. Their nearest spawn regions meet at the frontier.
    int distance[2]{Inf,Inf};
    for (int side : {0,1})
        for (int i=0; i<count[side]; ++i)
            distance[side] = std::min(distance[side],std::abs(col-x[side][i])+std::abs(row-y[side][i]));
    return distance[0] < distance[1] ? 1 : distance[0] > distance[1] ? 2 : 0;
}

void OpponentProfile::observeActions(int turn,const Action* plan,int count) {
    if (!plan || count <= 0 || std::find(observedTurns.begin(),observedTurns.end(),turn)!=observedTurns.end())
        return;
    observedTurns.push_back(turn);
    actions += count;
    for (int i=0; i<count; ++i) {
        stays += plan[i].type==STAY;
        destroys += plan[i].type==DESTROY;
        builds += plan[i].type==BUILD;
    }
}

void OpponentProfile::observe(const GameInfo& game,const Board& before,const Board& after,
                              int beforeTurn,int afterTurn,const Action* plan) {
    if (beforeTurn < 0 || afterTurn <= beforeTurn || !validShape(before) || !validShape(after) ||
        before.width != after.width || before.height != after.height || before.mason != after.mason) return;
    if (!home.width) home.reset(before);
    const bool exactEnemyTurn = afterTurn-beforeTurn==1 && ((afterTurn%2==1)!=game.first);
    if (exactEnemyTurn) observeActions(afterTurn,plan,after.mason);
    int old[MaxMasons]{}, current[MaxMasons]{};
    eachCell(after.width,after.height,[&](int p) {
        const int x = p%Stride-1, y = p/Stride-1;
        const int a = before.masons[y][x], b = after.masons[y][x];
        if (a < 0 && a >= -after.mason) old[-a-1] = p;
        if (b < 0 && b >= -after.mason) current[-b-1] = p;
    });
    for (int i=0; i<after.mason; ++i) {
        const int from = old[i], to = current[i];
        if (!from || !to) continue;
        const int fromHome = home.at(from%Stride-1,from/Stride-1);
        if (fromHome!=1 && home.at(to%Stride-1,to/Stride-1)==1) crossed[i] = true;
        if (!exactEnemyTurn || !plan || !crossed[i] || fromHome!=1 || plan[i].type!=DESTROY) continue;
        const int dir = plan[i].dir;
        if (dir < 2 || dir > 8 || dir%2) continue;
        const int x = from%Stride-1+DX[dir], y = from/Stride-1+DY[dir];
        if (gridCell(before.walls,x,y)==1 && !after.walls.empty() && gridCell(after.walls,x,y)!=1)
            raidConfirmed = true;
    }
}

OpponentStyle OpponentProfile::style(int completedTurn) const {
    if (completedTurn < 4 || !actions) return OpponentStyle::Unknown;
    if (100*destroys < 5*actions && 100*stays > 30*actions) return OpponentStyle::Passive;
    if (raidConfirmed) return OpponentStyle::Raider;
    if (4*builds >= actions) return OpponentStyle::Expander;
    return OpponentStyle::Unknown;
}

namespace {
StrategyPreset choosePreset(const GameInfo& game, const Engine& e) {
    const int area = e.width*e.height;
    int ponds = 0, links = 0, pockets = 0, clusters = 0, pondPockets = 0;
    int distance = Side;
    ponds = e.layout->pondCount;
    std::array<bool,Cells> onChain{};
    for (int j = 0; j < ponds; ++j) {
        int p = e.layout->ponds[j];
        for (int d : {Step[3],Step[5]}) {
            if (e.terrain[p+d]!=POND) continue;
            ++links;
            if (e.terrain[p-d]==POND) onChain[p-d] = onChain[p] = onChain[p+d] = true;
        }
    }
    for (int j = 0; j < e.layout->castleCount; ++j) {
        int p = e.layout->castles[j];
        if (!touches(p,[&](int q) { return e.terrain[q]==CASTLE || e.wall[q]==2; })) {
            ++pockets;
            pondPockets += countAdjacent(p,[&](int q) { return e.terrain[q]==POND; });
        }
        for (int d = 1; d <= 8; d += 2) clusters += e.terrain[p+Step[d]]==CASTLE;
    }
    for (int ours : e.pos[0]) for (int theirs : e.pos[1])
        if (ours && theirs) distance = std::min(distance,distanceBetween(ours,theirs));
    int scale = std::max(1, e.wallBonus + e.territoryBonus + e.castleBonus);
    // C-series layouts concentrate their ponds in sustained diagonal runs.
    const int chainTiles = std::count(onChain.begin(),onChain.end(),true);
    const bool pondChains = links >= 6 && ponds*10 >= area && 2*chainTiles > ponds;
    const int wideScore = pondChains
        ? 24 + area/16 + (game.turns>=150 ? 28 : (game.turns>60 ? 18 : 0)) + 75*e.territoryBonus/scale
        : 24 + area/20 + (game.turns>60 ? 20 : 0) + 70*e.territoryBonus/scale;
    int values[] = {40, 20 + std::min(20,4*pockets+2*clusters)*5*e.castleBonus/scale,
                    18 + (110*ponds + 85*links)/area + 10*pondPockets,
                    wideScore,
                    15 + 7*std::max(0,6-distance) + 65*e.wallBonus/scale};
    if (pondChains) values[2] += 18;
    // Adjacent castles cannot form single-tile pockets on a pond-chain map.
    if (!pockets && (!clusters || pondChains)) values[1] = 0;
    int best = 1;
    for (int profile=2; profile<5; ++profile)
        if (values[profile] > values[best]) best = profile;
    return static_cast<StrategyPreset>(best);
}

} // namespace

StrategyPreset prepareAutoStrategy(const GameInfo& game, const Board& board) {
    if (!validShape(board)) return StrategyPreset::Auto;
    const Layout layout(board);
    return choosePreset(game,Engine(game,board,layout));
}

StrategyPreset prepareStrategy(const GameInfo& game, const Board& board) {
    auto requested=getStrategyPreset();
    return requested==StrategyPreset::Auto ? prepareAutoStrategy(game,board) : requested;
}

int decisionBudgetMs(const GameInfo& game, int area) { return budgetMs(game,area); }

int searchBudgetMs(const GameInfo& game,int area,int targetTurn,int cap) {
    const int total = game.turns > 0 ? game.turns : 100;
    const int remaining = std::max(1,total-std::max(1,targetTurn)+1);
    const int size = std::clamp(area,121,625)-121;
    const int shortBudget = 160+12*size/504;
    const int longBudget = 400+250*size/504;
    const int extraSeconds = std::clamp(game.turnSeconds,4,10)-4;
    const int fullBudget = shortBudget+(longBudget-shortBudget)*extraSeconds/6;
    const int phaseBudget = inFinish(remaining,total) ? fullBudget*85/100 : fullBudget;
    return std::min({phaseBudget,budgetMs(game,area),cap > 0 ? cap : phaseBudget});
}

std::vector<Action> decide(const GameInfo& game, const Board& board,
                           const StrategyContext& context, StrategySelection* selection, TurnTelemetry* telemetry) {
    const auto started = Clock::now();
    const StrategyPreset requested=getStrategyPreset();
    if (telemetry) *telemetry={};
    if (board.mason < 1 || board.mason > MaxMasons) return {};
    std::vector<Action> result(board.mason, Action{STAY,0});
    if (!validShape(board)) return result;
    const int area = board.width * board.height;
    Layout layout(board);
    Engine root(game,board,layout);
    Index previousEnemy[MaxMasons]{};
    int total = game.turns > 0 ? game.turns : 100;
    MatchMemory& memory = MatchMemory::get(game,root);
    int remaining = memory.observe(game,board,root,context,previousEnemy);
    const int target = total-remaining+1;
    const int budget = searchBudgetMs(game,area,target,context.timeLimitMs);
    // Leave time for the current search step and final action validation.
    const auto deadline = started + std::chrono::milliseconds(budget) -
        std::chrono::microseconds(budget>=40 ? 3000 : 250);
    const HomeSides& home = context.home && context.home->width ? *context.home : memory.home;
    eachCell(root.width,root.height,[&](int p) {
        layout.home[p] = Byte(home.at(p%Stride-1,p/Stride-1));
    });
    memory.updateSpawnCastles(root,target==(game.first ? 1 : 2));
    StrategyPreset preset = requested;
    if (preset==StrategyPreset::Auto) preset = context.prepared;
    if (preset==StrategyPreset::Auto) {
        if (game.id<=0) preset = choosePreset(game,root);
        else {
            if (memory.preset==StrategyPreset::Auto) memory.preset = choosePreset(game,root);
            preset = memory.preset;
        }
    }
    if (selection) *selection={requested,preset};
    auto rival = context.completedTurn >= 4 ? context.opponent : OpponentStyle::Unknown;
    if (telemetry) {
        telemetry->presetUsed=preset;
        telemetry->opponentStyle=rival;
        telemetry->budgetMs=budget;
    }
    Plan best = search(root,remaining,total,game.first,previousEnemy,memory.recentLosses,memory.destroy,
                       memory.spawnCastleTarget,memory.spawnPos,memory.posHistory,memory.lastMoveDir,memory.idleStreak,
                       budget,deadline,preset,rival,telemetry);
    Index reserved[MaxMasons]{};
    memory.pendingTurn = target;
    std::fill_n(memory.pendingDestroy,MaxMasons,Index(0));
    for (int i = 0; i < root.count; ++i) {
        int p = root.target(0,i,best.a[i]);
        if (p && std::find(reserved,reserved+i,p)==reserved+i) {
            reserved[i] = p;
            result[i] = best.a[i];
        }
        memory.remember(i,reserved[i],result[i]);
    }
    if (telemetry) telemetry->elapsedMs=
        std::chrono::duration<double,std::milli>(Clock::now()-started).count();
    return result;
}
