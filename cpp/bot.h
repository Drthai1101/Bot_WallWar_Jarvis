// Server polling, strategy observations and action submission.
#pragma once

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdio>
#include <exception>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "api.h"
#include "json.h"
#include "model.h"
#include "strategy.h"
#include "match_log.h"

inline matchlog::fs::path matchLogDir() {
    wchar_t executable[32768];
    DWORD len=GetModuleFileNameW(nullptr,executable,32768);
    if (!len || len>=32768) return "logs";
    auto dir=matchlog::fs::path(executable).parent_path();
    return (dir.filename()==L"cpp" ? dir.parent_path() : dir)/L"logs";
}

struct GameState {
    GameInfo info;
    Board board;
    int turn = 0;
    std::string status = "Chờ";
    int posted = -1;  // lượt (turn) gần nhất đã gửi hành động
    bool done = false;
    std::string log;
    OpponentProfile opponentProfile;
    StrategyPreset prepared = StrategyPreset::Auto;
    bool preparedReady = false;
    StrategySelection lastStrategy;
    int strategyTurn = 0;
};

// Chơi mọi ván của đội (hoặc chỉ ván --match), lần lượt hỏi trạng thái và gửi hành động.
class Bot {
public:
    std::mutex mu;  // bảo vệ games và msg (luồng giao diện đọc, luồng bot ghi)
    std::vector<std::unique_ptr<GameState>> games;
    std::string msg = "Đang kết nối...";

    Bot(Api* api,long long only,matchlog::Journal* log=nullptr,matchlog::fs::path file={})
        : api(api), only(only), journal(log), logFile(std::move(file)) {}

    void run() {
        auto lastList = std::chrono::steady_clock::now();
        while (true) {
            bool empty;
            {
                std::lock_guard<std::mutex> lk(mu);
                empty = games.empty();
            }
            if (empty || std::chrono::steady_clock::now() - lastList > std::chrono::seconds(15)) {
                lastList = std::chrono::steady_clock::now();
                Resp r = api->req(L"GET", "/matches");
                std::string m;
                if (r.code == 200) {
                    try {
                        Json data = JsonParser(r.body).parse();
                        std::lock_guard<std::mutex> lk(mu);
                        for (auto& g : data["matches"].a) {
                            GameInfo info = toGameInfo(g);
                            if (only >= 0 && info.id != only) continue;
                            bool have = false;
                            for (auto& e : games) have = have || e->info.id == info.id;
                            if (have) continue;
                            auto st = std::make_unique<GameState>();
                            st->info = info;
                            st->board = toBoard(g["board"]);
                            if (isReady(g) && st->board.width > 0) {
                                st->prepared = prepareAutoStrategy(info,st->board);
                                st->preparedReady = true;
                            }
                            games.push_back(std::move(st));
                        }
                        m = std::to_string(games.size()) + " ván";
                    } catch (std::exception& e) {
                        m = std::string("GET /matches lỗi: ") + e.what();
                    }
                } else {
                    m = "GET /matches lỗi " + std::to_string(r.code) + ": " + trimBody(r.body);
                }
                setMsg(m);
            }
            std::vector<GameState*> active;
            {
                std::lock_guard<std::mutex> lk(mu);
                for (auto& g : games)
                    if (!g->done) active.push_back(g.get());
            }
            if (active.empty()) std::this_thread::sleep_for(std::chrono::seconds(2));
            for (GameState* g : active) {
                try {
                    step(g);
                } catch (std::exception& e) {  // lỗi trong decide() không làm dừng bot
                    std::lock_guard<std::mutex> lk(mu);
                    g->log = std::string("Lỗi: ") + e.what();
                }
            }
        }
    }

private:
    Api* api;
    long long only;
    matchlog::Journal* journal;
    matchlog::fs::path logFile;
    struct Submission {
        TurnTelemetry telemetry;
        std::vector<Action> actions;
    };
    struct OnlineLog {
        std::unique_ptr<matchlog::Report> report;
        std::map<int,Submission> pending;
        int written=0;
        int observed=-1;
        bool finished=false;
    };
    std::map<long long,OnlineLog> matchLogs;
    matchlog::Groups groups;

    void recordOnline(const GameInfo& game,int turn,const Board& before,const Board& board,const Json& data) {
        if (!journal || turn<0 || turn>game.turns) return;
        auto& current=matchLogs[game.id];
        if (!current.report)
            current.report=std::make_unique<matchlog::Report>(game,board,game.opponent);
        auto& report=*current.report;
        if (turn==0 && current.observed<0) {
            report.initial(matchlog::score(game,board));
            current.observed=0;
            return;
        }
        if (turn<=current.written) return;
        auto file=logFile.empty() ? matchLogDir()/("match_"+std::to_string(game.id)+".jsonl") : logFile;
        std::vector<const Json*> actions(turn-current.written,nullptr);
        if (const Json* history=data.get("logs")) {
            for (const auto& item : history->a) {
                auto atTurn=item.get("turn"), list=item.get("actions");
                if (!atTurn || !list || list->type!=Json::Arr) continue;
                int number=atTurn->toInt();
                if (number>current.written && number<=turn) actions[number-current.written-1]=list;
            }
        }
        for (int number=current.written+1;number<=turn;++number) {
            matchlog::Turn record;
            record.number=number;
            record.ours=((number%2==1)==game.first);
            bool adjacent=number==turn && current.observed==turn-1;
            if (number==turn) record.points=matchlog::score(game,board);
            if (adjacent) record.lost=matchlog::Report::wallsLost(before,board);
            const auto pending=current.pending.find(number);
            if (record.ours && pending!=current.pending.end()) {
                record.telemetry=pending->second.telemetry;
                record.elapsed=record.telemetry->elapsedMs;
                record.budget=record.telemetry->budgetMs;
            }
            const Json* list=actions[number-current.written-1];
            if (list) {
                std::vector<Action> plan;
                bool valid=true;
                for (const auto& item : list->a) {
                    auto type=item.get("type"), dir=item.get("dir");
                    if (!type || !dir) {valid=false; break;}
                    plan.push_back({type->toInt(),dir->toInt()});
                }
                if (valid) {
                    record.source="server";
                    record.actions=report.actionStats(plan,record.ours,number,
                        adjacent ? &before : nullptr,adjacent ? &board : nullptr);
                }
            }
            if (!record.actions && pending!=current.pending.end()) {
                record.source="submitted";
                record.actions=report.actionStats(pending->second.actions,record.ours,number,nullptr,nullptr);
            }
            report.add(*journal,file,record);
            if (pending!=current.pending.end()) current.pending.erase(pending);
        }
        current.observed=current.written=turn;
        if (turn==game.turns && !current.finished) {
            current.finished=true;
            report.finish(*journal,file,matchlog::score(game,board),std::nullopt);
            groups.add(report);
            auto aggregate=logFile.empty() ? matchLogDir()/("online_"+journal->id+".jsonl") : logFile;
            groups.write(*journal,aggregate,"online_summary");
        }
    }

    void setMsg(const std::string& m) {
        std::lock_guard<std::mutex> lk(mu);
        if (m != msg) printf("%s\n", m.c_str());
        msg = m;
    }

    static bool isReady(const Json& data) {
        for (const char* key : {"status", "state"}) {
            const Json* value = data.get(key);
            if (value && value->type == Json::Str &&
                (value->s == "ready" || value->s == "Ready" || value->s == "READY")) return true;
        }
        return false;
    }

    static void observeActions(OpponentProfile& profile,StrategyContext& context,const GameInfo& info,
                               const Json& data,const Board& before,const Board& after,int from,int to) {
        std::array<Action,6> adjacent{};
        bool haveAdjacent = false;
        const Json* logs = data.get("logs");
        if (logs && after.mason > 0 && after.mason <= 6) for (const auto& logged : logs->a) {
            const Json* turn = logged.get("turn");
            const Json* actions = logged.get("actions");
            if (!turn || !actions || actions->type!=Json::Arr || actions->a.size()!=size_t(after.mason)) continue;
            const int number = turn->toInt();
            if (number <= 0 || number > to) continue;
            std::array<Action,6> plan{};
            bool valid = true;
            for (int i=0; i<after.mason; ++i) {
                const Json* type = actions->a[i].get("type");
                const Json* dir = actions->a[i].get("dir");
                if (!type || !dir || type->type!=Json::Num || dir->type!=Json::Num ||
                    !(type->n >= STAY && type->n <= DESTROY && dir->n >= 0 && dir->n <= 8) ||
                    type->n!=type->toInt() || dir->n!=dir->toInt()) {
                    valid = false;
                    break;
                }
                plan[i] = {type->toInt(),dir->toInt()};
            }
            if (!valid) continue;
            if ((number%2==1)==info.first) {
                if (number > context.confirmedOwnTurn) {
                    context.confirmedOwnTurn = number;
                    std::copy(plan.begin(),plan.end(),context.confirmedOwnActions);
                }
            } else {
                profile.observeActions(number,plan.data(),after.mason);
                if (number==to && to-from==1) {
                    adjacent = plan;
                    haveAdjacent = true;
                }
            }
        }
        profile.observe(info,before,after,from,to,haveAdjacent ? adjacent.data() : nullptr);
    }

    void step(GameState* g) {
        GameInfo info;
        int posted, previousTurn;
        Board previous;
        {
            std::lock_guard<std::mutex> lk(mu);
            info = g->info;
            posted = g->posted;
            previousTurn = g->turn;
            previous = g->board;
        }
        Resp r = api->req(L"GET", "/matches/" + std::to_string(info.id));
        if (r.code == 403 && r.body.find("TooEarly") != std::string::npos) {
            std::lock_guard<std::mutex> lk(mu);
            g->status = "Chưa bắt đầu";
            return;
        }
        if (r.code != 200) {
            std::lock_guard<std::mutex> lk(mu);
            g->status = "Lỗi " + std::to_string(r.code) + ": " + trimBody(r.body);
            return;
        }
        Json data = JsonParser(r.body).parse();
        const bool ready = isReady(data);
        const Json* boardData = data.get("board");
        if (!boardData) return;
        Board board = toBoard(*boardData);
        if (board.width < 1 || board.height < 1) return;
        const Json* turnData = data.get("turn");
        if (!turnData && !ready) return;
        int t = turnData ? turnData->toInt() : 0;
        int turns = info.turns;
        if (journal) {
            try { recordOnline(info,t,previous,board,data); }
            catch (const std::exception&) { std::fprintf(stderr,"Lỗi xử lý log chiến thuật.\n"); }
        }
        if (ready && t == 0) {
            std::lock_guard<std::mutex> lk(mu);
            if (!g->preparedReady) {
                g->prepared = prepareAutoStrategy(info,board);
                g->preparedReady = true;
            }
            g->board = std::move(board);
            g->turn = t;
            g->status = "Sẵn sàng";
            g->log = std::string("Preset: ") + strategyPresetName(g->prepared);
            return;
        }
        StrategyContext context;
        observeActions(g->opponentProfile,context,info,data,previous,board,previousTurn,t);
        context.home = &g->opponentProfile.home;
        context.completedTurn = t;
        context.prepared = g->prepared;
        context.opponent = g->opponentProfile.style(t);
        if (previous.width == board.width && previous.height == board.height) {
            for (int y=0; y<static_cast<int>(previous.masons.size()); ++y) {
                for (int x=0; x<static_cast<int>(previous.masons[y].size()); ++x) {
                    int id = previous.masons[y][x];
                    if (id < 0 && id >= -6) context.previousEnemy[-id-1] = y*board.width+x+1;
                }
            }
        }
        int cur = t + 1;                                 // lượt đang diễn ra
        bool mine = ((cur % 2 == 1) == info.first);      // đội đi trước chơi lượt lẻ
        int target = mine ? cur : cur + 1;               // lượt kế tiếp của mình
        {
            std::lock_guard<std::mutex> lk(mu);
            g->board = board;
            g->turn = t;
            if (t >= turns) {
                g->done = true;
                g->status = "Kết thúc";
                printf("Ván #%lld: kết thúc\n", info.id);
                return;
            }
            g->status = mine ? "Lượt của mình" : "Lượt đối thủ";
            if (target > turns || posted == t) return;
            g->posted = t;  // gửi 1 lần mỗi khi thấy lượt mới (gửi lại cho cùng lượt thì lần cuối có hiệu lực)
        }
        context.targetTurn = target;
        StrategySelection selection;
        TurnTelemetry telemetry;
        std::vector<Action> actions = decide(info, board, context, &selection,journal ? &telemetry : nullptr);
        std::string body = "{\"turn\":" + std::to_string(target) + ",\"actions\":[";
        for (size_t k = 0; k < actions.size(); k++) {
            if (k) body += ",";
            body += "{\"type\":" + std::to_string(actions[k].type) + ",\"dir\":" + std::to_string(actions[k].dir) + "}";
        }
        body += "]}";
        Resp res = api->req(L"POST", "/matches/" + std::to_string(info.id), &body);
        if (journal && res.code==200)
            matchLogs[info.id].pending[target]={telemetry,std::move(actions)};
        std::string log = "Gửi lượt " + std::to_string(target) + ": " +
                          (res.code == 200 ? std::string("OK") : std::to_string(res.code) + " " + trimBody(res.body));
        printf("Ván #%lld: %s\n", info.id, log.c_str());
        std::lock_guard<std::mutex> lk(mu);
        g->log = log;
        if (res.code==200) {
            g->lastStrategy=selection;
            g->strategyTurn=target;
        }
    }
};
