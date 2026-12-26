#include "strategy.h"

#include <cstdint>
#include <cstdlib>
#include <string>
#include <chrono>
#include <algorithm>

namespace {
constexpr int Side = 25;
constexpr int Stride = Side + 2;
constexpr int Cells = Stride * Stride;
constexpr int MaxMasons = 6;
constexpr int Step[] = {0, -Stride-1, -Stride, -Stride+1, 1,
                        Stride+1, Stride, Stride-1, -1};
using Byte = std::uint8_t;
using Index = std::uint16_t;

struct Engine {
    int width, height, count;
    int wallBonus, territoryBonus, castleBonus;
    Byte terrain[Cells]{}, wall[Cells]{}, occupied[Cells]{};
    Byte territory[Cells]{}, closed[Cells]{};
    Index pos[2][MaxMasons]{};
    int score[2]{}, castleLead = 0, core[2]{};

    Engine() = default;
    explicit Engine(const GameInfo& game, const Board& b)
        : width(b.width), height(b.height), count(b.mason),
          wallBonus(game.bonusWall), territoryBonus(game.bonusTerritory),
          castleBonus(game.bonusCastle) {
        // The outer ring blocks both teams and is never scored.
        for (auto& w : wall) w = 3;
        for (int y = 0; y < height; ++y) {
            for (int x = 0; x < width; ++x) {
                int p = (y + 1) * Stride + x + 1;
                terrain[p] = b.structures[y][x];
                wall[p] = b.walls.empty() ? 0 : b.walls[y][x];
                territory[p] = b.territories.empty() ? 0 : b.territories[y][x];
                int id = b.masons[y][x];
                if (id && id >= -count && id <= count) {
                    occupied[p] = 1;
                    pos[id < 0][(id < 0 ? -id : id) - 1] = p;
                }
            }
        }
        evaluate();
    }

    // Outside reachability uses the four-connected complement of diagonal walls.
    void flood(int bit, Byte* outside) const {
        Index queue[Side * Side];
        int head = 0, tail = 0;
        auto visit = [&](int p) {
            if (!((wall[p] | outside[p]) & bit)) {
                outside[p] |= bit;
                queue[tail++] = p;
            }
        };
        for (int x = 1; x <= width; ++x) {
            visit(Stride + x);
            visit(height * Stride + x);
        }
        for (int y = 2; y < height; ++y) {
            visit(y * Stride + 1);
            visit(y * Stride + width);
        }
        while (head < tail) {
            int p = queue[head++];
            visit(p - 1);
            visit(p + 1);
            visit(p - Stride);
            visit(p + Stride);
        }
    }

    void evaluate() {
        Byte outside[Cells]{};
        flood(1, outside);
        flood(2, outside);
        int a = 0, b = 0;
        castleLead = 0;
        core[0] = core[1] = 0;
        for (int y = 1; y <= height; ++y) {
            for (int p = y * Stride + 1; p <= y * Stride + width; ++p) {
                int w = wall[p];
                int c = 3 & ~(outside[p] | w);
                closed[p] = c;
                // Open claims survive unless displaced by opposing closed land.
                int keep1 = (c & 2) ? 0 : (territory[p] & 1);
                int keep2 = (c & 1) ? 0 : (territory[p] & 2);
                int t = w ? 0 : (c | keep1 | keep2);
                // An enclosed enemy wall scores only while the enclosure exists.
                t |= c;
                territory[p] = t;
                if (terrain[p] == CASTLE) {
                    castleLead += (t & 1) - (t >> 1);
                    core[0] += (t & 1);
                    core[1] += (t >> 1);
                }
                int value = territoryBonus + (terrain[p] == CASTLE ? castleBonus : 0);
                a += (w == 1 ? wallBonus : 0) + (t & 1 ? value : 0);
                b += (w == 2 ? wallBonus : 0) + (t & 2 ? value : 0);
            }
        }
        score[0] = a;
        score[1] = b;
    }

    // side 0 is us, side 1 is the opponent. Zero denotes no valid target.
    int target(int side, int i, Action action) const {
        int d = action.dir;
        if (!pos[side][i] || d < 1 || d > 8) return 0;
        int p = pos[side][i] + Step[d];
        if (wall[p] == 3) return 0;
        if (action.type == MOVE)
            return !occupied[p] && terrain[p] != POND && wall[p] != 2 - side ? p : 0;
        if (d & 1) return 0;
        if (action.type == DESTROY) return wall[p] ? p : 0;
        if (action.type == BUILD) {
            // Both land and ponds support walls. Only movement requires dry ground.
            if (wall[p] || occupied[p] || terrain[p] == CASTLE) return 0;
            return p;
        }
        return 0;
    }

    // One alternating turn. STAY and invalid actions leave the mason in place.
    void play(int side, const Action* actions) {
        bool changed = false;
        for (int phase : {DESTROY, BUILD}) {
            for (int i = 0; i < count; ++i) {
                if (actions[i].type != phase) continue;
                int p = target(side, i, actions[i]);
                if (!p) continue;
                wall[p] = phase == BUILD ? side + 1 : 0;
                // A removed wall cannot restore an old open claim.
                territory[p] = 0;
                changed = true;
            }
        }

        Index dest[MaxMasons]{};
        Byte requests[Cells]{};
        for (int i = 0; i < count; ++i) {
            if (actions[i].type != MOVE) continue;
            int p = target(side, i, actions[i]);
            if (p) {
                dest[i] = p;
                ++requests[p];
            }
        }
        for (int i = 0; i < count; ++i) {
            int p = dest[i];
            if (p && requests[p] == 1) {
                occupied[pos[side][i]] = 0;
                occupied[p] = 1;
                pos[side][i] = p;
            }
        }
        if (changed) evaluate();
    }
};

using Clock = std::chrono::steady_clock;
constexpr int Width = 44, Joint = 40, MaxChoices = 13;
struct Plan {
    Action a[MaxMasons]{};
};
struct Choice {
    Action action;
    int p, priority, guide;
};
struct Choices {
    Choice list[MaxChoices];
    int n = 0;
    void add(Choice c) {
        int j = n++;
        while (j && list[j-1].priority < c.priority) {
            list[j] = list[j-1];
            --j;
        }
        list[j] = c;
    }
};

enum class Mode { Auto, Sprint, Marathon, Breach };
Mode selected = Mode::Auto;

struct Phase {
    bool sprint, finish, early, forceRaid;
    bool first, opening, dagger;
    int turns, spread, pocket, bricks;
    Phase(const Engine& e, int left, int total, Mode mode, bool goesFirst)
        : first(goesFirst), opening((total-left)*4<total), dagger(!first && left<=4) {
        turns = (left + 1) / 2;
        finish = left * 5 <= total;
        sprint = mode == Mode::Sprint || left * 10 < total * 3 ||
                 (mode == Mode::Auto && total <= 60);
        early = !sprint && left * 3 > total * 2;
        forceRaid = mode == Mode::Breach;
        int area = e.width * e.height;
        int pool = e.wallBonus + e.territoryBonus + e.castleBonus;
        spread = sprint ? 1 : 2 + area/200 + 5*e.territoryBonus/pool + int(early);
        pocket = (sprint ? 5 : 2) + 4*e.castleBonus/pool;
        bricks = (sprint ? 6 : 1) + 4*e.wallBonus/pool;
        if (first && opening) pocket += 4;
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

struct Routes {
    static constexpr int Inf = Cells + 1;
    Index castle[Cells], raid[Cells], shore[Cells], outward[Cells];
    int attacker = 0;

    static bool pass(const Engine& e, int p, int enemy) {
        return !(e.wall[p] & enemy) && e.terrain[p] != POND;
    }

    // Multi-source distances to work positions, allowing transient blockers to move.
    static void expand(const Engine& e, Index* dist, int enemy) {
        Index queue[Side * Side];
        int n = 0;
        for (int p = 0; p < Cells; ++p)
            if (!dist[p]) queue[n++] = p;
        for (int i = 0; i < n; ++i) {
            int p = queue[i];
            for (int d = 1; d <= 8; ++d) {
                int q = p + Step[d];
                if (dist[q] == Inf && pass(e, q, enemy)) {
                    dist[q] = dist[p] + 1;
                    queue[n++] = q;
                }
            }
        }
    }

    void init(const Engine& e, int side, const Phase& phase) {
        bool late = phase.finish;
        int own = side + 1, enemy = 2 - side;
        std::fill_n(castle, Cells, Index(Inf));
        std::fill_n(raid, Cells, Index(Inf));
        std::fill_n(shore, Cells, Index(Inf));
        bool hasShore = false, inside = false;
        for (int i=0; i<e.count; ++i)
            inside |= (e.territory[e.pos[side][i]] & own) != 0 ||
                      e.wall[e.pos[side][i]] == own;
        std::fill_n(outward, Cells, Index(Inf));
        bool boundary = false;
        if (late) {
            for (int p = Stride + 1; p <= e.height * Stride + e.width; ++p)
                if (e.closed[p] & enemy) { boundary = true; break; }
        }
        for (int y = 1; y <= e.height; ++y) {
            for (int x = 1; x <= e.width; ++x) {
                int p = y * Stride + x;
                if (inside && !(e.territory[p]&own) && !e.wall[p] && pass(e,p,enemy))
                    outward[p] = 0;
                // Route to a dry work position beside a useful pond, never onto it.
                if (e.terrain[p] == POND && !e.wall[p] && !(e.territory[p] & own)) {
                    int links = 0;
                    bool nearCastle = false;
                    for (int d = 1; d <= 8; ++d) {
                        int q = p + Step[d];
                        links += e.wall[q] == own;
                        if (!(d & 1) && e.terrain[q] == CASTLE && !(e.territory[q] & own))
                            nearCastle = true;
                    }
                    if (links >= (phase.early ? 1 : 2) || nearCastle) {
                        for (int d = 2; d <= 8; d += 2) {
                            int q = p + Step[d];
                            if (!pass(e,q,enemy)) continue;
                            shore[q] = 0;
                            hasShore = true;
                        }
                    }
                }
                if (e.wall[p] == enemy) {
                    bool outer = !boundary;
                    for (int d = 2; d <= 8; d += 2)
                        outer |= (e.closed[p + Step[d]] & enemy) != 0;
                    if (outer)
                        for (int d = 2; d <= 8; d += 2) {
                            int q = p + Step[d];
                            if (pass(e, q, enemy)) raid[q] = 0;
                        }
                }
                if (e.terrain[p] != CASTLE || (e.territory[p] & own) ||
                    x == 1 || x == e.width || y == 1 || y == e.height) continue;
                for (int d = 2; d <= 8; d += 2) {
                    int q = p + Step[d];
                    if (e.wall[q] == own || e.terrain[q] == CASTLE) continue;
                    for (int k = 2; k <= 8; k += 2) {
                        int r = q + Step[k];
                        if (pass(e, r, enemy)) castle[r] = 0;
                    }
                }
            }
        }
        // Before the first enemy wall, approach an opposing mason.
        if (std::find(raid, raid + Cells, Index(0)) == raid + Cells) {
            for (int i = 0; i < e.count; ++i) {
                int p = e.pos[1-side][i];
                if (!p) continue;
                for (int d = 1; d <= 8; ++d) {
                    int q = p + Step[d];
                    if (pass(e,q,enemy)) raid[q] = 0;
                }
            }
        }
        if (inside) expand(e,outward,enemy);
        if (hasShore) expand(e, shore, enemy);
        expand(e, castle, enemy);
        expand(e, raid, enemy);
        int best = 100000;
        for (int i = 0; i < e.count; ++i) {
            int p = e.pos[side][i];
            if (!p) continue;
            int cost = 8 * raid[p] - std::min(6, int(castle[p]));
            if (cost < best) { best = cost; attacker = i; }
        }
    }
};

// Assign separate reachable work sites on the same perimeter for this search.
struct Opening {
    Index distance[2][Cells];
    bool disruptor[MaxMasons]{};

    void init(const Engine& e, bool first, const Index* previousEnemy) {
        const int cx=(e.width+1)/2, cy=(e.height+1)/2;
        int prediction[MaxMasons][2]{}, count=0, sumX=0, sumY=0;
        for (int i=0; i<e.count; ++i) {
            int p=e.pos[1][i];
            if (!p) continue;
            int x=p%Stride, y=p/Stride, old=previousEnemy[i];
            int dx=old ? std::clamp(x-old%Stride,-1,1) : 0;
            int dy=old ? std::clamp(y-old/Stride,-1,1) : 0;
            if (!dx && !dy) {
                dx=(cx>x)-(cx<x);
                dy=(cy>y)-(cy<y);
            }
            x=std::clamp(x+2*dx,1,e.width);
            y=std::clamp(y+2*dy,1,e.height);
            prediction[count][0]=x;
            prediction[count++][1]=y;
            sumX+=x-cx;
            sumY+=y-cy;
        }
        bool horizontal=std::abs(sumX)*e.height>=std::abs(sumY)*e.width;
        int direction=(horizontal?sumX:sumY)<0 ? -1 : 1;
        for (auto& field : distance) std::fill_n(field,Cells,Index(Routes::Inf));
        for (int y=1;y<=e.height;++y) {
            for (int x=1;x<=e.width;++x) {
                int p=y*Stride+x;
                if (!Routes::pass(e,p,2)) continue;
                int center=std::max(std::abs(x-cx),std::abs(y-cy));
                if (first) {
                    int ponds=0, exits=0;
                    for (int d=2;d<=8;d+=2) {
                        ponds+=e.terrain[p+Step[d]]==POND;
                        exits+=Routes::pass(e,p+Step[d],2);
                    }
                    if (center<=1 || (center<=3 && ponds && exits>=1 && exits<=3))
                        distance[0][p]=0;
                } else {
                    int wing=direction*(horizontal ? x-cx : y-cy);
                    if (wing<=-1 && center<=std::max(2,std::min(cx,cy)/2))
                        distance[0][p]=0;
                    for (int i=0;i<count;++i)
                        if (wing>=0 && std::max(std::abs(x-prediction[i][0]),
                                                 std::abs(y-prediction[i][1]))<=1)
                            distance[1][p]=0;
                }
            }
        }
        Routes::expand(e,distance[0],2);
        if (first) return;
        Routes::expand(e,distance[1],2);
        for (int k=0;k<(e.count>=4 ? 2 : 1);++k) {
            int best=-1, cost=Routes::Inf;
            for (int i=0;i<e.count;++i) {
                int p=e.pos[0][i];
                if (p && !disruptor[i] && distance[1][p]<cost) {
                    best=i;
                    cost=distance[1][p];
                }
            }
            if (best>=0) disruptor[best]=true;
        }
    }
};

struct Breach {
    int target[MaxMasons]{};
    Index distance[MaxMasons][Cells]{};
    int assigned = 0;

    void init(const Engine& e, const Phase& phase) {
        Byte seen[Cells]{};
        Index queue[Side*Side], perimeter[Side*Side];
        int size = 0, best = 0;
        for (int start=Stride+1; start<=e.height*Stride+e.width; ++start) {
            if (seen[start] || e.wall[start]!=2) continue;
            int loX=Stride, hiX=0, loY=Stride, hiY=0, edges=0, ends=0, end[2]{};
            int n=1;
            seen[start]=1;
            queue[0]=start;
            for (int j=0; j<n; ++j) {
                int p=queue[j], x=p%Stride, y=p/Stride;
                loX=std::min(loX,x); hiX=std::max(hiX,x);
                loY=std::min(loY,y); hiY=std::max(hiY,y);
                int links=0;
                for (int d=1; d<=8; ++d) {
                    int q=p+Step[d];
                    if (!(d&1) && (e.closed[q]&2)) ++edges;
                    if (e.wall[q]!=2) continue;
                    ++links;
                    if (!seen[q]) { seen[q]=1; queue[n++]=q; }
                }
                if (links<=1 && ends<3) {
                    if (ends<2) end[ends]=p;
                    ++ends;
                }
            }
            int dx=hiX-loX, dy=hiY-loY;
            // A nearly closed diagonal chain spans both axes with few loose ends.
            bool large = dx>=3 && dy>=3 && dx*dy>=20 &&
                         (edges>=6 || (n>=dx+dy-1 && ends<=2));
            int missing = ends==2 ? std::max(std::abs(end[0]%Stride-end[1]%Stride),
                                              std::abs(end[0]/Stride-end[1]/Stride))-1 : n;
            bool ready = edges>=6 || (ends==2 && 10*n>=7*(n+missing));
            if ((!large || (!phase.first && !ready)) && !phase.forceRaid) continue;
            int value=dx*dy + 3*edges + n;
            if (value>best) {
                best=value;
                size=n;
                std::copy_n(queue,n,perimeter);
            }
        }
        if (!size) return;
        Index reach[MaxMasons][Cells];
        for (int i=0; i<e.count; ++i) {
            std::fill_n(reach[i],Cells,Index(Routes::Inf));
            if (!e.pos[0][i]) continue;
            reach[i][e.pos[0][i]]=0;
            Routes::expand(e,reach[i],2);
        }
        int limit = phase.forceRaid ? 3 : (phase.early || phase.finish ? 2 : 3);
        while (assigned<limit) {
            int top=-100000, mason=-1, brick=0;
            for (int j=0; j<size; ++j) {
                int p=perimeter[j], separation=6, guards=0;
                for (int i=0; i<e.count; ++i) {
                    if (target[i]) separation=std::min(separation,
                        std::max(std::abs(p%Stride-target[i]%Stride),
                                 std::abs(p/Stride-target[i]/Stride)));
                    int delta=std::abs(p-int(e.pos[1][i]));
                    guards += delta==1 || delta==Stride;
                }
                if (!separation) continue;
                int quality=(phase.first ? 5 : 9)*connector(e,p,2)+5*separation-24*guards;
                for (int i=0; i<e.count; ++i) {
                    if (target[i]) continue;
                    int steps=Routes::Inf;
                    for (int d=2; d<=8; d+=2)
                        steps=std::min(steps,int(reach[i][p+Step[d]]));
                    if (steps>=phase.turns || steps==Routes::Inf) continue;
                    int v=quality-steps*(phase.sprint ? 30 : 12);
                    if (v>top) { top=v; mason=i; brick=p; }
                }
            }
            if (mason<0) break;
            target[mason]=brick;
            ++assigned;
            auto& dist=distance[mason];
            std::fill_n(dist,Cells,Index(Routes::Inf));
            for (int d=2; d<=8; d+=2) {
                int q=brick+Step[d];
                if (Routes::pass(e,q,2)) dist[q]=0;
            }
            Routes::expand(e,dist,2);
        }
    }
};

void generate(const Engine& e, int side, const Routes& r, const Phase& phase,
              Choices* out, const Breach* raid = nullptr, const Opening* opening = nullptr) {
    bool late = phase.finish;
    const int own = side+1, enemy = 2-side;
    const int W = e.wallBonus, T = e.territoryBonus, C = e.castleBonus;
    const int unit = W + T;
    for (int i = 0; i < e.count; ++i) {
        Choices& moves = out[i];
        moves.add({{STAY, 0}, 0, 0, 0});
        int from = e.pos[side][i];
        if (!from) continue;
        int goal = raid ? raid->target[i] : 0;
        bool assigned = goal && e.wall[goal]==enemy && raid->distance[i][from]<phase.turns;
        bool attack = assigned || ((!raid || !raid->assigned) && i == r.attacker &&
                                  r.raid[from] < phase.turns && !phase.early);
        bool contest=opening && opening->disruptor[i];
        bool lockCore=phase.first && phase.opening && !e.core[side];
        bool exitRing = r.outward[from]>0 && r.outward[from]<Routes::Inf;
        for (int d = 1; d <= 8; ++d) {
            int p = e.target(side, i, {MOVE, d});
            if (p) {
                int progress = int(r.castle[from]) - r.castle[p];
                int chase = int(r.raid[from]) - r.raid[p];
                if (assigned) {
                    int delta = int(raid->distance[i][from])-raid->distance[i][p];
                    chase = std::clamp(delta,-1,1);
                }
                int space = 0;
                for (int k = 2; k <= 8; k += 2) {
                    int q = p + Step[k];
                    if (!e.wall[q] && e.terrain[q] != CASTLE &&
                        !(e.territory[q] & own)) ++space;
                }
                int urgency = phase.forceRaid ? 40 : (phase.early ? 15 : 26);
                int g = space*unit + (attack ? chase*urgency*unit :
                        progress*(4*unit + phase.pocket*C));
                if (opening && !assigned) {
                    const Index* route=opening->distance[contest];
                    g += std::clamp(int(route[from])-route[p],-1,1) *
                         (contest ? 22 : (lockCore ? 12 : 9))*unit;
                }
                if (exitRing && !assigned)
                    g += (int(r.outward[from])-r.outward[p])*(late ? 8 : 24)*unit;
                if (!attack && r.shore[from] <= 5) {
                    int approach = int(r.shore[from]) - r.shore[p];
                    g += approach * (late ? 5 : phase.spread) * T;
                }
                moves.add({{MOVE,d},p,g - unit,g});
            }
            if (d & 1) continue;
            p = from + Step[d];
            if (e.wall[p] == enemy) {
                int inside = 0;
                for (int k = 2; k <= 8; k += 2)
                    inside += !!(e.closed[p + Step[k]] & enemy);
                int g = (attack ? 5*unit : 0) + (inside ? (late ? 14 : 4)*unit : 0);
                g += connector(e,p,enemy)*unit + (phase.sprint ? 5*W : 0);
                if (contest) g+=16*unit;
                if (phase.dagger) g+= (inside ? 24 : 8)*unit + 4*connector(e,p,enemy)*unit;
                if (assigned && p==goal) g += (phase.forceRaid ? 44 : 28)*unit;
                moves.add({{DESTROY,d},p,16*W+g,g});
                continue;
            }
            if (!e.target(side,i,{BUILD,d})) continue;
            int diag = 0, links = 0, gap = 0, castle = 0, core = 0, ponds = 0;
            for (int k = 1; k <= 8; ++k) {
                int q = p + Step[k];
                ponds += e.terrain[q]==POND && e.wall[q]!=enemy;
                if (e.wall[q] == own) {
                    ++links;
                    diag += k & 1;
                }
                if ((k & 1) || e.wall[q] || (e.closed[q] & own)) continue;
                int n = 0;
                bool possible = true;
                for (int j = 2; j <= 8; j += 2) {
                    int z = q + Step[j];
                    n += e.wall[z] == own;
                    if (e.wall[z] == 3 || e.terrain[z] == CASTLE) possible = false;
                }
                if (!possible) continue;
                if (e.terrain[q]==CASTLE && (e.territory[q]&own)) core += (n+1)*(T+C);
                if (n == 3) gap += T + (e.terrain[q] == CASTLE ? C : 0);
                if (e.terrain[q] == CASTLE && !(e.territory[q] & own))
                    castle += (C + T) * (n + 1);
            }
            int gain = W - ((e.territory[p] & own) ? T : 0)
                         + (((e.territory[p] & enemy) && !(e.closed[p] & enemy)) ? T : 0);
            int g = (phase.spread*diag + links)*T + phase.pocket*castle +
                    (late ? 12 : 4)*gap + phase.bricks*W + (late ? 5 : 1)*core;
            if (lockCore) {
                g += 4*castle + 10*gap;
                if (!castle && !gap && !core) g -= (links ? 8 : 15)*unit;
            }
            if (phase.dagger) g += 20*gap;
            if (links>=2) g += (late ? 9 : 3)*T;
            if (phase.early && diag && links<=2) g += (2+ponds)*T;
            if (phase.early && !links && ponds) g += ponds*T;
            if ((e.territory[p]&own) && !gap && !core) g -= 14*unit;
            if (exitRing && !gap && !core && !castle && (e.territory[p]&own)) g -= 12*unit;
            // A new isolated ring needs at least three more walls after this one.
            int need = std::max(0,3-links);
            if (!gap && !castle && !core && phase.sprint && need) {
                g -= need*T;
                if (need >= phase.turns) g -= need*T*2;
            }
            // A pond wall extends our boundary without sacrificing walkable space.
            if (e.terrain[p] == POND && !(e.territory[p] & own)) {
                g += T * (1 + diag + (links >= 2 ? 3 : 0) + (phase.early ? ponds+2 : 0));
                if (castle || gap) g += 2 * unit;
            }
            if (attack && r.raid[from] > 0) g -= 3*unit;
            moves.add({{BUILD,d},p,16*(gain+gap)+g,g});
        }
    }
}

struct Group {
    Byte pick[MaxMasons]{};
    int priority = 0, guide = 0;
    bool allows(const Choices* moves, int i, int p) const {
        if (!p) return true;
        for (int j = 0; j < i; ++j)
            if (moves[j].list[pick[j]].p == p) return false;
        return true;
    }
    Plan plan(const Choices* moves, int count) const {
        Plan result;
        for (int i = 0; i < count; ++i) result.a[i] = moves[i].list[pick[i]].action;
        return result;
    }
};

int combine(const Choices* moves, int count, int limit, Group* groups) {
    int n = 1;
    groups[0] = {};
    Group next[Joint];
    for (int i = 0; i < count; ++i) {
        int size = 0;
        for (int j = 0; j < n; ++j) {
            const Group& prev = groups[j];
            for (int k = 0; k < moves[i].n; ++k) {
                const Choice& c = moves[i].list[k];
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
            bool ok = true;
            for (int j = 0; j < count; ++j)
                if (j != i && c.p && moves[j].list[g.pick[j]].p == c.p) ok = false;
            if (ok) groups[n++] = g;
        }
    }
    return n;
}

struct Node {
    Engine state;
    Plan first;
    int rank = 0, history = 0;
    std::uint64_t key = 0;
};

std::uint64_t hashState(const Engine& e) {
    std::uint64_t h = 14695981039346656037ULL;
    for (int y = 1; y <= e.height; ++y)
        for (int p = y*Stride+1; p <= y*Stride+e.width; ++p)
            h = (h ^ (e.wall[p] | (e.territory[p] << 2))) * 1099511628211ULL;
    for (const auto& team : e.pos)
        for (int p : team) h = (h ^ p) * 1099511628211ULL;
    return h;
}

struct Beam {
    Node nodes[Width];
    int order[Width]{}, n = 0, limit = Width;
    const Node& operator[](int i) const { return nodes[order[i]]; }

    void insert(Node& child) {
        if (n == limit && child.rank <= (*this)[n-1].rank) return;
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

Plan search(const Engine& root, int remaining, int total, bool first, const Index* previousEnemy, Clock::time_point deadline) {
    const int area = root.width * root.height;
    const int depthLimit = area >= 484 ? 16 : (area >= 361 ? 11 : 8);
    Breach breach;
    Phase initial(root,remaining,total,selected,first);
    breach.init(root,initial);
    Opening opening;
    if (initial.opening) opening.init(root,first,previousEnemy);
    Beam storage[2];
    for (auto& b : storage) b.limit = area >= 484 ? Width : (area >= 361 ? 24 : 16);
    Beam* beam = &storage[0];
    Beam* next = &storage[1];
    Node start{root,{}};
    beam->insert(start);
    Plan answer;
    const int base = root.score[0] - root.score[1];

    for (int depth = 0; depth < depthLimit && remaining > 0; ++depth, remaining -= 2) {
        next->n = 0;
        Phase phase(root,remaining,total,selected,first);
        Phase opponent(root,remaining-1,total,Mode::Auto,!first);
        const bool late = phase.finish;
        for (int j = 0; j < beam->n; ++j) {
            if (Clock::now() >= deadline) return answer;
            const Node& parent = (*beam)[j];
            const Engine& e = parent.state;
            Routes routes;
            routes.init(e,0,phase);
            Choices moves[MaxMasons];
            generate(e,0,routes,phase,moves,&breach,phase.opening ? &opening : nullptr);
            Group groups[Joint + MaxMasons*MaxChoices + 1];
            int n = combine(moves,e.count,depth ? 18 : Joint,groups);
            n = diversify(moves,e.count,groups,n,depth ? 30 : Joint + MaxMasons*MaxChoices);
            Group stay{};
            for (int i = 0; i < e.count; ++i)
                for (int k = 0; k < moves[i].n; ++k)
                    if (moves[i].list[k].action.type == STAY) stay.pick[i] = Byte(k);
            groups[n++] = stay;
            if (!depth) answer = groups[0].plan(moves,e.count);
            for (int k = 0; k < n; ++k) {
                if (Clock::now() >= deadline) return answer;
                const Group& g = groups[k];
                Node child = parent;
                Plan plan = g.plan(moves,e.count);
                if (!depth) child.first = plan;
                child.state.play(0,plan.a);
                int before = child.state.score[0] - child.state.score[1] - base;
                if (remaining > 1) {
                    Routes replyRoutes;
                    replyRoutes.init(child.state,1,opponent);
                    Choices replies[MaxMasons];
                    generate(child.state,1,replyRoutes,opponent,replies);
                    Group repliesToTry[16];
                    int m = combine(replies,e.count,depth ? 1 : 6,repliesToTry);
                    if (!depth) m = diversify(replies,e.count,repliesToTry,m,16);
                    const Engine afterBuild = child.state;
                    int worst = 1000000000;
                    for (int z = 0; z < m; ++z) {
                        if (z && Clock::now() >= deadline) return answer;
                        Engine response = afterBuild;
                        response.play(1,repliesToTry[z].plan(replies,e.count).a);
                        int value = 32*(response.score[0] - response.score[1]);
                        if (remaining > 2) value -= repliesToTry[z].guide;
                        if (value < worst) {
                            worst = value;
                            child.state = response;
                        }
                    }
                }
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
                child.history = combo + parent.history + 3*diff + before + g.guide/3 +
                                (first && phase.opening ? 28 : (late ? 2 : 10))*control;
                child.rank = remaining <= 2 ? 128*diff :
                    (phase.dagger ? 64 : 16)*diff + child.history + g.guide/2;
                next->insert(child);
                if (!depth) answer = (*next)[0].first;
            }
        }
        if (!next->n) break;
        answer = (*next)[0].first;
        std::swap(beam,next);
    }
    return answer;
}

// GameInfo exposes the match length but no current turn.
int turnsLeft(const GameInfo& game, const Board& b, const Engine& e, Index* previousEnemy) {
    struct Counter {
        long long id;
        int width, height, count, calls;
        bool first;
        Index enemy[MaxMasons];
    };
    // Alternating callers in a mirror match advance independently.
    static thread_local Counter counters[2]{};
    Counter& c = counters[game.first ? 0 : 1];
    if (c.id != game.id || c.first != game.first || c.width != b.width ||
        c.height != b.height || c.count != b.mason)
        c = {game.id,b.width,b.height,b.mason,0,game.first,{}};
    std::copy_n(c.enemy,MaxMasons,previousEnemy);
    std::copy_n(e.pos[1],MaxMasons,c.enemy);
    int total = game.turns > 0 ? game.turns : 100;
    int left = total - (game.first ? 0 : 1) - 2*c.calls;
    if (left > 2) ++c.calls;
    return std::max(1,left);
}
} // namespace

// Called once before starting the bot worker thread.
bool setStrategyMode(const std::string& name) {
    if (name=="auto") selected=Mode::Auto;
    else if (name=="sprint") selected=Mode::Sprint;
    else if (name=="marathon") selected=Mode::Marathon;
    else if (name=="breach") selected=Mode::Breach;
    else return false;
    return true;
}

std::vector<Action> decide(const GameInfo& game, const Board& board) {
    const auto deadline = Clock::now() + std::chrono::milliseconds(234);
    if (board.mason < 1 || board.mason > MaxMasons) return {};
    std::vector<Action> result(board.mason, Action{STAY,0});
    if (board.width < 1 || board.width > Side ||
        board.height < 1 || board.height > Side) return result;

    Engine root(game,board);
    Index previousEnemy[MaxMasons];
    int remaining = turnsLeft(game,board,root,previousEnemy);
    Plan best = search(root,remaining,game.turns > 0 ? game.turns : 100,
                       game.first,previousEnemy,deadline);
    Byte reserved[Cells]{};
    for (int i = 0; i < root.count; ++i) {
        int p = root.target(0,i,best.a[i]);
        if (!p || reserved[p]) continue;
        reserved[p] = 1;
        result[i] = best.a[i];
    }
    return result;
}
