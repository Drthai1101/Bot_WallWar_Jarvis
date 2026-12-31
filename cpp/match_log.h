#pragma once

#include "strategy.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <deque>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <locale>
#include <map>
#include <mutex>
#include <optional>
#include <sstream>
#include <thread>

namespace matchlog {
namespace fs = std::filesystem;

inline std::string sessionId() {
    return std::to_string(std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::system_clock::now().time_since_epoch()).count());
}

inline std::string quote(const std::string& text) {
    std::string result="\"";
    constexpr char hex[]="0123456789abcdef";
    for (unsigned char c : text) {
        if (c=='"' || c=='\\') { result+='\\'; result+=static_cast<char>(c); }
        else if (c<32) { result+="\\u00"; result+=hex[c>>4]; result+=hex[c&15]; }
        else result+=static_cast<char>(c);
    }
    return result+'"';
}

inline const char* styleName(OpponentStyle style) {
    switch (style) {
        case OpponentStyle::Passive: return "passive";
        case OpponentStyle::Expander: return "expander";
        case OpponentStyle::Raider: return "raider";
        default: return "unknown";
    }
}

// Serialization is outside decide(). Only the writer thread opens or flushes files.
class Journal {
public:
    Journal() : id(sessionId()), worker([this] { write(); }) {}
    ~Journal() { close(); }
    const std::string id;

    void push(const fs::path& file,std::string line) {
        {
            std::lock_guard<std::mutex> lock(mu);
            if (closed) return;
            queue.emplace_back(file,std::move(line));
        }
        available.notify_one();
    }

    void close() {
        {
            std::lock_guard<std::mutex> lock(mu);
            closed=true;
        }
        available.notify_one();
        if (worker.joinable()) worker.join();
    }

private:
    std::mutex mu;
    std::condition_variable available;
    std::deque<std::pair<fs::path,std::string>> queue;
    bool closed=false;
    std::thread worker;

    void write() {
        std::map<fs::path,std::ofstream> streams;
        while (true) {
            decltype(queue) batch;
            {
                std::unique_lock<std::mutex> lock(mu);
                available.wait(lock,[&] {return closed || !queue.empty();});
                if (queue.empty()) break;
                batch.swap(queue);
            }
            for (const auto& entry : batch) {
                auto found=streams.find(entry.first);
                if (found==streams.end()) {
                    std::error_code error;
                    if (entry.first.has_parent_path())
                        fs::create_directories(entry.first.parent_path(),error);
                    auto& stream=streams[entry.first];
                    stream.open(entry.first,std::ios::binary|std::ios::app);
                    if (!stream) std::fprintf(stderr,"Không mở được tệp log chiến thuật.\n");
                    found=streams.find(entry.first);
                }
                if (found->second) found->second << entry.second << '\n' << std::flush;
            }
        }
    }
};

struct Points {
    int wall=0, territory=0, castle=0;
    int total() const { return wall+territory+castle; }
};
using Score = std::array<Points,2>;

inline int at(const Grid& grid,int x,int y) {
    return y>=0 && y<static_cast<int>(grid.size()) &&
        x>=0 && x<static_cast<int>(grid[y].size()) ? grid[y][x] : 0;
}

inline Score score(const GameInfo& game,const Board& board) {
    Score result{};
    for (int y=0;y<board.height;++y) for (int x=0;x<board.width;++x) {
        int wall=at(board.walls,x,y), land=at(board.territories,x,y);
        if (wall==1 || wall==2) result[wall-1].wall+=game.bonusWall;
        for (int side=0;side<2;++side) if (land&(side+1)) {
            result[side].territory+=game.bonusTerritory;
            if (at(board.structures,x,y)==CASTLE) result[side].castle+=game.bonusCastle;
        }
    }
    return result;
}
inline int lead(const Score& s) { return s[0].total()-s[1].total(); }
inline void emit(std::ostream& out,const Points& p) {
    out << "{\"wall\":" << p.wall << ",\"territory\":" << p.territory
        << ",\"castle\":" << p.castle << ",\"total\":" << p.total() << '}';
}
inline void emit(std::ostream& out,const Score& s) {
    out << "{\"blue\":"; emit(out,s[0]);
    out << ",\"red\":"; emit(out,s[1]); out << '}';
}
template<class T>
inline void value(std::ostream& out,const std::optional<T>& item) {
    if (item) out << *item; else out << "null";
}

struct ActionStats {
    std::array<int,4> count{};
    std::optional<int> pond, overwrite, repeat;
};

struct Turn {
    int number=0;
    bool ours=false;
    std::optional<Score> points;
    std::optional<ActionStats> actions;
    std::optional<TurnTelemetry> telemetry;
    std::optional<double> elapsed;
    std::optional<int> budget, lost;
    const char* source="unknown";
};

struct Totals {
    int turns=0, depthSamples=0, depthSum=0, shallow=0, over=0, materialOver=0, quick=0;
    int stays=0, actions=0, builds=0, knownBuilds=0, pond=0, overwrite=0, repeats=0, lost=0;
    int matches=0, wins=0, draws=0, losses=0;
    long long margin=0;
    double elapsed=0, peak=0;
    int timed=0;
    void record(const Turn& turn) {
        ++turns;
        if (turn.elapsed) {
            ++timed; elapsed+=*turn.elapsed; peak=std::max(peak,*turn.elapsed);
            over+=turn.budget && *turn.elapsed>*turn.budget;
            materialOver+=turn.budget && *turn.elapsed>*turn.budget+1.0;
            quick+=turn.budget && *turn.budget<=10;
        }
        if (turn.telemetry) {
            int depth=turn.telemetry->depthReached;
            ++depthSamples; depthSum+=depth; shallow+=depth<2;
        }
        if (turn.actions) {
            const auto& a=*turn.actions;
            for (int count : a.count) actions+=count;
            stays+=a.count[STAY]; builds+=a.count[BUILD];
            if (a.pond) knownBuilds+=a.count[BUILD];
            pond+=a.pond.value_or(0);
            overwrite+=a.overwrite.value_or(0);
            repeats+=a.repeat.value_or(0);
        }
        lost+=turn.lost.value_or(0);
    }
    void mergeTurns(const Totals& other) {
        turns+=other.turns;
        depthSamples+=other.depthSamples; depthSum+=other.depthSum; shallow+=other.shallow;
        over+=other.over; materialOver+=other.materialOver; quick+=other.quick; stays+=other.stays; actions+=other.actions;
        builds+=other.builds; knownBuilds+=other.knownBuilds; pond+=other.pond;
        overwrite+=other.overwrite; repeats+=other.repeats; lost+=other.lost;
        elapsed+=other.elapsed; timed+=other.timed; peak=std::max(peak,other.peak);
    }
    void result(int diff) {
        ++matches; margin+=diff;
        wins+=diff>0; draws+=diff==0; losses+=diff<0;
    }
    double avgMs() const { return timed ? elapsed/timed : 0; }
    double avgDepth() const { return depthSamples ? double(depthSum)/depthSamples : 0; }
    void json(std::ostream& out) const {
        out << "{\"turns\":" << turns << ",\"actions\":" << actions << ",\"stay\":" << stays
            << ",\"build\":" << builds << ",\"known_build_attempts\":" << knownBuilds
            << ",\"pond_builds\":" << pond << ",\"self_overwrites\":" << overwrite
            << ",\"repeat_spot\":" << repeats << ",\"walls_lost\":" << lost
            << ",\"timed_turns\":" << timed << ",\"avg_ms\":" << avgMs()
            << ",\"max_ms\":" << peak << ",\"depth_samples\":" << depthSamples
            << ",\"avg_depth\":" << avgDepth() << ",\"shallow_turns\":" << shallow
            << ",\"over_budget\":" << over << ",\"over_budget_gt_1ms\":" << materialOver
            << ",\"quick_turns\":" << quick << ",\"matches\":" << matches
            << ",\"win\":" << wins << ",\"draw\":" << draws << ",\"loss\":" << losses
            << ",\"score_margin\":" << margin << '}';
    }
};

inline std::ostringstream jsonStream() {
    std::ostringstream out;
    out.imbue(std::locale::classic());
    out << std::fixed << std::setprecision(3);
    return out;
}

class Report {
public:
    Report(const GameInfo& game,const Board& board,std::string opponentName)
        : opponent(std::move(opponentName)), info(game), width(board.width), height(board.height),
          previousSpots(width*height) {
        for (const auto& row : board.structures)
            ponds+=static_cast<int>(std::count(row.begin(),row.end(),POND));
    }

    void initial(const Score& initialScore) { checkpoints[0]={0,lead(initialScore)}; }

    ActionStats actionStats(const std::vector<Action>& plan,bool ours,int turn,
                           const Board* before,const Board* after) {
        ActionStats stats;
        for (auto a : plan) if (a.type>=STAY && a.type<=DESTROY) ++stats.count[a.type];
        if (!before || !after) return stats;
        stats.pond=stats.overwrite=stats.repeat=0;
        int owner=ours ? 1 : 2, sign=ours ? 1 : -1;
        std::vector<std::pair<int,int>> origins(plan.size(),{-1,-1});
        for (int y=0;y<before->height;++y) for (int x=0;x<before->width;++x) {
            int id=at(before->masons,x,y)*sign;
            if (id>0 && id<=static_cast<int>(origins.size())) origins[id-1]={x,y};
        }
        for (std::size_t i=0;i<plan.size();++i) {
            auto a=plan[i];
            auto [x,y]=origins[i];
            if (x<0 || (a.type!=BUILD && a.type!=DESTROY) || a.dir<1 || a.dir>8) continue;
            x+=DX[a.dir]; y+=DY[a.dir];
            if (x<0 || y<0 || x>=width || y>=height) continue;
            int oldWall=at(before->walls,x,y), newWall=at(after->walls,x,y);
            bool changed=a.type==BUILD ? oldWall!=owner && newWall==owner : oldWall && oldWall!=newWall;
            if (!changed) continue;
            auto& prev=previousSpots[y*width+x];
            if (prev.turn==turn) continue; // Two workers can name the same wall.
            if (a.type==BUILD) {
                *stats.pond += at(before->structures,x,y)==POND;
                *stats.overwrite += (at(before->territories,x,y)&owner)!=0;
            }
            if (prev.turn && turn-prev.turn<=8 && prev.action!=a.type) ++*stats.repeat;
            prev={turn,a.type};
        }
        return stats;
    }

    void add(Journal& writer,const fs::path& file,const Turn& turn) {
        ++records;
        if (turn.ours) own.record(turn);
        else rival.record(turn);
        if (!turn.ours && turn.lost) own.lost+=*turn.lost;
        if (turn.ours && turn.telemetry) {
            auto preset=turn.telemetry->presetUsed;
            perPreset[preset].record(turn);
        }
        if (turn.points) {
            ++observations;
            int diff=lead(*turn.points);
            for (int stage=1;stage<=2;++stage) {
                int target=static_cast<int>((static_cast<long long>(stage)*info.turns+2)/3);
                if (turn.number>=target && checkpoints[stage].turn<0)
                    checkpoints[stage]={turn.number,diff};
            }
            checkpoints[3]={turn.number,diff};
        }

        auto out=jsonStream();
        prefix(out,"turn",writer.id);
        out << ",\"turn\":" << turn.number << ",\"actor\":\"" << (turn.ours ? "blue" : "red")
            << "\",\"first\":" << (info.first ? "true" : "false")
            << ",\"actions_source\":" << quote(turn.source)
            << ",\"snapshot\":" << (turn.points ? "true" : "false");
        out << ",\"preset\":";
        if (turn.telemetry) out << quote(strategyPresetName(turn.telemetry->presetUsed)); else out << "null";
        out << ",\"opponent_style\":";
        if (turn.telemetry) out << quote(styleName(turn.telemetry->opponentStyle)); else out << "null";
        out << ",\"phase\":";
        if (turn.telemetry) out << quote(turn.telemetry->phaseName); else out << "null";
        out << ",\"depth\":";
        if (turn.telemetry) out << turn.telemetry->depthReached; else out << "null";
        out << ",\"elapsed_ms\":"; value(out,turn.elapsed);
        out << ",\"budget_ms\":"; value(out,turn.budget);
        out << ",\"scores\":";
        if (turn.points) emit(out,*turn.points); else out << "null";
        out << ",\"actions\":";
        if (turn.actions) {
            const auto& a=*turn.actions;
            out << "{\"move\":" << a.count[MOVE] << ",\"build\":" << a.count[BUILD]
                << ",\"destroy\":" << a.count[DESTROY] << ",\"stay\":" << a.count[STAY] << '}';
        } else out << "null";
        out << ",\"pond_builds\":"; value(out,turn.actions ? turn.actions->pond : std::nullopt);
        out << ",\"self_overwrites\":"; value(out,turn.actions ? turn.actions->overwrite : std::nullopt);
        out << ",\"repeat_spot\":"; value(out,turn.actions ? turn.actions->repeat : std::nullopt);
        out << ",\"walls_lost_last_turn\":"; value(out,turn.lost);
        out << '}';
        writer.push(file,out.str());
    }

    void finish(Journal& writer,const fs::path& file,const Score& final, std::optional<int> invalid) {
        const Points delta{final[0].wall-final[1].wall,final[0].territory-final[1].territory,
                           final[0].castle-final[1].castle};
        const int diff=delta.total();
        own.result(diff);
        std::vector<std::string> strong,weak;
        auto compare=[&](const char* label,int difference) {
            if (difference>0) strong.push_back(std::string(label)+" +"+std::to_string(difference));
            else if (difference<0) weak.push_back(std::string(label)+" "+std::to_string(difference));
        };
        compare("Lâu đài",delta.castle); compare("Lãnh thổ",delta.territory); compare("Tường",delta.wall);
        if (own.overwrite>=3 && own.overwrite*10>=own.knownBuilds)
            weak.push_back("Xây đè đất mình nhiều: "+std::to_string(own.overwrite));
        if (ponds*5>=width*height && own.knownBuilds>=8 && own.pond*10<own.knownBuilds)
            weak.push_back("Ít xây trên ao so với mật độ ao");
        if (own.actions>=10 && own.stays*5>=own.actions)
            weak.push_back("Tỷ lệ đứng yên cao");
        if (own.repeats>=3)
            weak.push_back("Lặp xây-phá cùng ô: "+std::to_string(own.repeats));
        if (own.depthSamples>=5 && own.shallow*2>=own.depthSamples)
            weak.push_back(own.quick==own.timed ? "Beam dưới 2 lớp ở ít nhất nửa số lượt đo nhanh" :
                                                 "Beam hoàn tất dưới 2 lớp ở ít nhất nửa số lượt đo");
        if (own.over) weak.push_back("Vượt deadline "+std::to_string(own.over)+
            " lượt ("+std::to_string(own.materialOver)+" lượt vượt hơn 1 ms)");
        if (own.lost>=5) weak.push_back("Mất "+std::to_string(own.lost)+" tường qua các lượt quan sát");

        auto out=jsonStream();
        prefix(out,"match_summary",writer.id);
        out << ",\"outcome\":" << quote(diff>0 ? "win" : diff<0 ? "loss" : "draw")
            << ",\"records\":" << records << ",\"observed_scores\":" << observations
            << ",\"invalid_actions\":"; value(out,invalid);
        out << ",\"score\":"; emit(out,final);
        out << ",\"delta\":"; emit(out,delta);
        out << ",\"blue_metrics\":"; own.json(out);
        out << ",\"red_metrics\":"; rival.json(out);
        out << ",\"phases\":[";
        std::string phaseText;
        const char* keys[]={"opening","middle","end"};
        const char* names[]={"Đầu","Giữa","Cuối"};
        for (int i=0;i<3;++i) {
            auto from=checkpoints[i],to=checkpoints[i+1];
            bool measured=from.turn>=0 && to.turn>from.turn;
            if (i) {out<<','; phaseText+=" | ";}
            phaseText+=names[i];
            out << "{\"phase\":" << quote(keys[i]) << ",\"from_turn\":";
            if (from.turn>=0) out<<from.turn; else out<<"null";
            out << ",\"to_turn\":";
            if (to.turn>=0) out<<to.turn; else out<<"null";
            out << ",\"lead_delta\":";
            if (measured) {
                int swing=to.diff-from.diff;
                out<<swing;
                phaseText+=" "+std::to_string(from.diff)+"→"+std::to_string(to.diff);
                if (swing>0) strong.push_back(std::string(names[i])+" trận cải thiện "+std::to_string(swing)+" điểm");
                if (from.diff>0 && to.diff<0) weak.push_back(std::string(names[i])+" trận mất thế dẫn");
            } else {
                out<<"null";
                phaseText+=" thiếu ảnh bàn";
            }
            out << '}';
        }
        out << "],\"strengths\":";
        messages(out,strong);
        out << ",\"weaknesses\":";
        messages(out,weak);
        out << ",\"by_preset\":{";
        bool comma=false;
        for (const auto& [preset,totals] : perPreset) {
            if (comma) out<<',';
            comma=true;
            out<<quote(strategyPresetName(preset))<<':';
            totals.json(out);
        }
        out << "}}";
        writer.push(file,out.str());

        auto join=[](const std::vector<std::string>& notes) {
            std::string result;
            for (const auto& note : notes) { if (!result.empty()) result+=" | "; result+=note; }
            return result.empty() ? std::string("Chưa có tín hiệu nổi bật") : result;
        };
        auto good=join(strong), bad=join(weak);
        std::printf("Post-Mortem #%lld vs %s | %d-%d | ΔCastle %+d, ΔTerritory %+d, ΔWall %+d\n"
                    "  %s\n  Mạnh: %s\n  Yếu: %s\n",
            info.id,opponent.c_str(),final[0].total(),final[1].total(),delta.castle,delta.territory,
            delta.wall,phaseText.c_str(),good.c_str(),bad.c_str());
    }

    static int wallsLost(const Board& before,const Board& after) {
        int lost=0;
        for (int y=0;y<before.height;++y) for (int x=0;x<before.width;++x)
            lost+=at(before.walls,x,y)==1 && at(after.walls,x,y)!=1;
        return lost;
    }

    std::string opponent;
    Totals own,rival;
    std::map<StrategyPreset,Totals> perPreset;

private:
    const GameInfo info;
    const int width,height;
    struct Spot { int turn=0, action=STAY; };
    struct Checkpoint { int turn=-1, diff=0; };
    std::vector<Spot> previousSpots;
    std::array<Checkpoint,4> checkpoints{};
    int ponds=0, records=0, observations=0;

    void prefix(std::ostream& out,const char* type,const std::string& session) const {
        out << "{\"type\":" << quote(type) << ",\"session_id\":" << quote(session)
            << ",\"match_id\":" << info.id << ",\"opponent\":" << quote(opponent)
            << ",\"width\":" << width << ",\"height\":" << height;
    }
    static void messages(std::ostream& out,const std::vector<std::string>& notes) {
        out << '[';
        for (std::size_t i=0;i<notes.size();++i) { if (i) out<<','; out<<quote(notes[i]); }
        out << ']';
    }
};

class Groups {
public:
    void add(const Report& report) {
        int diff=static_cast<int>(report.own.margin);
        byOpponent[report.opponent].mergeTurns(report.own);
        byOpponent[report.opponent].result(diff);
        auto dominant=StrategyPreset::Auto;
        int turns=0;
        for (const auto& [preset,stats] : report.perPreset) {
            auto name=strategyPresetName(preset);
            byPreset[name].mergeTurns(stats);
            byPair[{name,report.opponent}].mergeTurns(stats);
            if (stats.turns>turns) { turns=stats.turns; dominant=preset; }
        }
        byPreset[strategyPresetName(dominant)].result(diff);
        byPair[{strategyPresetName(dominant),report.opponent}].result(diff);
        ++games;
    }

    void write(Journal& writer,const fs::path& file,const char* kind) const {
        auto out=jsonStream();
        out << "{\"type\":" << quote(kind) << ",\"session_id\":" << quote(writer.id)
            << ",\"matches\":" << games << ",\"preset_attribution\":\"most_blue_decisions\",\"by_preset\":";
        mapJson(out,byPreset);
        out << ",\"by_opponent\":"; mapJson(out,byOpponent);
        out << ",\"preset_vs_opponent\":[";
        bool comma=false;
        for (const auto& [labels,stats] : byPair) {
            if (comma) out<<',';
            comma=true;
            out << "{\"preset\":" << quote(labels.first) << ",\"opponent\":" << quote(labels.second)
                << ",\"result\":";
            stats.json(out); out<<'}';
        }
        out << "]}";
        writer.push(file,out.str());
        auto print=[](const char* label,const auto& rows) {
            for (const auto& [name,stats] : rows)
                std::printf("  %s %s | T/H/B %d/%d/%d | chênh điểm TB %+.1f\n",
                    label,name.c_str(),stats.wins,stats.draws,stats.losses,
                    stats.matches ? static_cast<double>(stats.margin)/stats.matches : 0.0);
        };
        std::printf("Tổng hợp Post-Mortem (%d ván)\n",games);
        print("Preset",byPreset);
        print("Đối thủ",byOpponent);
    }

private:
    std::map<std::string,Totals> byPreset,byOpponent;
    std::map<std::pair<std::string,std::string>,Totals> byPair;
    int games=0;
    static void mapJson(std::ostream& out,const std::map<std::string,Totals>& rows) {
        out<<'{';
        bool comma=false;
        for (const auto& [name,stats] : rows) {
            if (comma) out<<',';
            comma=true;
            out<<quote(name)<<':';
            stats.json(out);
        }
        out<<'}';
    }
};
} // namespace matchlog
