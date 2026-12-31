#include "boss_rival.h"

// Keep the upstream model's global names out of the local engine's linkage.
#define Board BossEngineBoard
#define GameInfo BossEngineGameInfo
#define Action BossEngineAction
#define DX BossEngineDX
#define DY BossEngineDY
#define Grid BossEngineGrid
#define my_masons bossEngineMasons
#define scores bossEngineScores
#include "../bot_war_cpp/engine.h"
#undef scores
#undef my_masons
#undef Grid
#undef DY
#undef DX
#undef Action
#undef GameInfo
#undef Board

#include <stdexcept>

struct BossRival::Session {
    ww::Map map;
    ww::Engine engine;
    int first = 0;
};

BossRival::BossRival(int width,int height,int masonCount,int turns,bool goesFirst,
                     int wallBonus,int territoryBonus,int castleBonus,
                     const std::vector<int>& structures) : session(std::make_unique<Session>()) {
    if (width<1 || width>25 || height<1 || height>25 || masonCount<1 ||
        masonCount>ww::MAXM || turns<2 || structures.size()!=static_cast<size_t>(width*height))
        throw std::invalid_argument("invalid Boss map");
    auto& map=session->map;
    map.init(width,height);
    map.n=masonCount;
    map.turns=turns;
    map.cw=wallBonus;
    map.ct=territoryBonus;
    map.cc=castleBonus;
    map.keepOpen=true;
    session->first=goesFirst ? 0 : 1;
    for (size_t i=0;i<structures.size();++i) {
        const int type=structures[i];
        if (type<ww::LAND || type>CASTLE) throw std::invalid_argument("invalid Boss terrain");
        map.st[map.cells[i]]=static_cast<uint8_t>(type);
    }
    // Preparation is outside per-turn timing and never shares a catalog with the next game.
    session->engine.catalog=std::make_shared<ww::Catalog>(map);
}

BossRival::~BossRival() = default;

std::vector<std::pair<int,int>> BossRival::choose(int completedTurn,int budgetMs,
    const std::vector<int>& walls,const std::vector<int>& territories,const std::vector<int>& masons) {
    const auto start=ww::Clock::now();
    const auto& map=session->map;
    const auto size=map.cells.size();
    if (walls.size()!=size || territories.size()!=size || masons.size()!=size)
        throw std::invalid_argument("invalid Boss state dimensions");

    ww::State state;
    state.turn=completedTurn;
    state.first=session->first;
    if (completedTurn<0 || completedTurn>=map.turns || state.toMove()!=0)
        throw std::invalid_argument("Boss called out of turn");
    for (size_t i=0;i<size;++i) {
        int p=map.cells[i], id=masons[i];
        if (walls[i]<0 || walls[i]>2 || territories[i]<0 || territories[i]>3 ||
            id < -map.n || id > map.n) throw std::invalid_argument("invalid Boss cell");
        state.wall[p]=static_cast<uint8_t>(walls[i]);
        if (id) {
            int side=id<0, mason=(side ? -id : id)-1;
            if (state.pos[side][mason]) throw std::invalid_argument("duplicate Boss mason id");
            state.pos[side][mason]=p;
            state.occ[p]=static_cast<uint8_t>(1+side*ww::MAXM+mason);
        }
    }
    for (int side=0;side<2;++side) for (int i=0;i<map.n;++i)
        if (!state.pos[side][i]) throw std::invalid_argument("missing Boss mason");
    ww::refresh(map,state);
    for (size_t i=0;i<size;++i) {
        int p=map.cells[i];
        if (state.wall[p]) continue;
        for (int side=0;side<2;++side) {
            int bit=1<<side;
            if ((territories[i]&bit) && state.lab[side][p]==1 && !state.closed(1-side,p))
                state.open[p]|=static_cast<uint8_t>(bit);
        }
    }
    ww::rescore(map,state);

    ww::EngineConfig cfg;
    int prepMs=static_cast<int>(std::chrono::duration_cast<std::chrono::milliseconds>(
        ww::Clock::now()-start).count());
    cfg.ms=std::max(1,budgetMs-prepMs);
    unsigned hardware=std::thread::hardware_concurrency();
    cfg.threads=hardware==1 ? 1 : (budgetMs<=10 || hardware<4 ? 2 : 4);
    cfg.horizon=budgetMs<=10 ? 6 : 12;
    cfg.seed=static_cast<uint64_t>(completedTurn)+1;
    auto proposal=session->engine.choose(map,state,cfg);

    std::vector<std::pair<int,int>> plan(map.n,{STAY,0});
    bool moveReserved[ww::CELLS]{};
    for (int i=0;i<map.n && i<static_cast<int>(proposal.size());++i) {
        const auto action=proposal[i];
        const auto legal=ww::Engine::legal(map,state,i);
        if (std::none_of(legal.begin(),legal.end(),[&](const auto& a) {
            return a.type==action.type && a.dir==action.dir;
        })) continue;
        if (action.type==MOVE) {
            int target=state.pos[0][i]+ww::DI[action.dir];
            if (moveReserved[target]) continue;
            moveReserved[target]=true;
        }
        plan[i]={action.type,action.dir};
    }
    return plan;
}
