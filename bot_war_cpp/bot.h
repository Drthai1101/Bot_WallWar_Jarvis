// Vòng lặp bot (đã sửa so với template để canh giờ lượt và tiết kiệm request) - lấy danh sách ván, hỏi trạng thái từng ván,
// gọi decide() mỗi khi có lượt mới và gửi hành động lên server. Chỉ main.cpp include file này.
#pragma once

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <exception>
#include <filesystem>
#include <fstream>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "api.h"
#include "json.h"
#include "model.h"
#include "strategy.h"

struct GameState {
    GameInfo info;
    Board board;
    int turn = 0;
    std::string status = "Chờ";
    int posted = -1;  // lượt (turn) gần nhất đã gửi hành động
    bool done = false;
    std::string log;
    // Chỉ luồng bot dùng:
    bool playing = false;
    int savedTurn = -1;
    double nextPoll = 0;          // không hỏi trạng thái trước thời điểm này (giây)
    double lo = -1e18, hi = 1e18;  // khoảng chứa mốc bắt đầu lượt 1 theo đồng hồ máy mình
};

// Chơi mọi ván của đội (hoặc chỉ ván --match), lần lượt hỏi trạng thái và gửi hành động.
class Bot {
public:
    std::mutex mu;  // bảo vệ games và msg (luồng giao diện đọc, luồng bot ghi)
    std::vector<std::unique_ptr<GameState>> games;
    std::string msg = "Đang kết nối...";

    Bot(Api* api, long long only) : api(api), only(only) {}

    void run() {
        auto lastList = std::chrono::steady_clock::now();
        while (true) {
            bool empty, anyPlaying = false;
            {
                std::lock_guard<std::mutex> lk(mu);
                empty = games.empty();
                for (auto& g : games) anyPlaying = anyPlaying || g->playing;
            }
            if (empty || std::chrono::steady_clock::now() - lastList > std::chrono::seconds(anyPlaying ? 30 : 15)) {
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
                            games.push_back(std::move(st));
                            save(info.id, "_info.json", r.body);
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
            // Đang có ván chạy thì không hỏi các ván chưa bắt đầu (hai ván chơi lần lượt) để dành request.
            GameState* pick = nullptr;
            for (GameState* g : active)
                if ((g->playing || !anyPlaying) && (!pick || g->nextPoll < pick->nextPoll)) pick = g;
            if (!pick) continue;
            const double wait = pick->nextPoll - nowSec();
            if (wait > 0) {
                std::this_thread::sleep_for(std::chrono::duration<double>(std::min(wait, 0.5)));
                continue;
            }
            try {
                step(pick);
            } catch (std::exception& e) {  // lỗi khi tính nước không làm dừng bot
                pick->nextPoll = nowSec() + 0.5;
                std::lock_guard<std::mutex> lk(mu);
                pick->log = std::string("Lỗi: ") + e.what();
                printf("%s\n", pick->log.c_str());
            }
        }
    }

private:
    typedef std::chrono::steady_clock Clock;
    Api* api;
    long long only;

    // ---- Nhật ký trận: <thư mục dự án>/logs/van_<id>_{info,state}.json và _quyetdinh.jsonl ----
    static std::filesystem::path logFile(long long id, const char* suffix) {
        wchar_t exe[MAX_PATH] = {0};
        GetModuleFileNameW(nullptr, exe, MAX_PATH);
        const auto dir = std::filesystem::path(exe).parent_path().parent_path() / "logs";
        std::error_code ec;
        std::filesystem::create_directories(dir, ec);
        return dir / ("van_" + std::to_string(id) + suffix);
    }
    // Lỗi ghi file không được làm hỏng ván đấu nên bỏ qua.
    static void save(long long id, const char* suffix, const std::string& text, bool append = false) {
        std::ofstream f(logFile(id, suffix), std::ios::binary | (append ? std::ios::app : std::ios::trunc));
        f << text;
    }
    static std::string quote(const std::string& t) {
        std::string q = "\"";
        for (char c : t) {
            if (c == '"' || c == '\\') q += '\\';
            q += (unsigned char)c < 32 ? ' ' : c;
        }
        return q + "\"";
    }

    static double nowSec() { return std::chrono::duration<double>(Clock::now().time_since_epoch()).count(); }

    void setMsg(const std::string& m) {
        std::lock_guard<std::mutex> lk(mu);
        if (m != msg) printf("%s\n", m.c_str());
        msg = m;
    }

    // Điểm dẫn từ ván kia của cùng trận (cùng đối thủ, cùng sân), 0 nếu chưa có.
    int leadFor(const GameState* g) {
        for (auto& e : games)
            if (e.get() != g && e->done && e->info.opponent == g->info.opponent && e->info.first != g->info.first &&
                std::llabs(e->info.id - g->info.id) == 1 && e->board.structures == g->board.structures) {
                auto p = scores(e->info, e->board);
                return p.first - p.second;
            }
        return 0;
    }

    static std::vector<TurnLog> toLogs(const Json& data) {
        std::vector<TurnLog> r;
        const Json* logs = data.get("logs");
        if (!logs) return r;
        for (const Json& e : logs->a) {
            TurnLog l;
            l.turn = e["turn"].toInt();
            for (const Json& a : e["actions"].a) {
                l.actions.push_back({a["type"].toInt(), a["dir"].toInt()});
                const Json* ok = a.get("succeeded");
                l.ok.push_back(ok && ok->b);
            }
            r.push_back(l);
        }
        return r;
    }

    void setStatus(GameState* g, const std::string& s) {
        std::lock_guard<std::mutex> lk(mu);
        g->status = s;
    }

    void step(GameState* g) {
        const GameInfo info = g->info;  // chỉ luồng bot ghi vào GameState nên đọc không cần khóa
        const double D = std::max(1, info.turnSeconds), sent = nowSec();
        Resp r = api->req(L"GET", "/matches/" + std::to_string(info.id));
        const double got = nowSec();
        if (r.code == 403 && r.body.find("TooEarly") != std::string::npos) {
            setStatus(g, "Chưa bắt đầu");
            g->nextPoll = got + 2.0;
            return;
        }
        if (r.code != 200) {
            setStatus(g, "Lỗi " + std::to_string(r.code) + ": " + trimBody(r.body));
            g->nextPoll = got + (r.code == 0 || r.code >= 500 ? 0.5 : 5.0);
            return;
        }
        Json data = JsonParser(r.body).parse();
        Board board = toBoard(data["board"]);
        const int t = data["turn"].toInt(), turns = info.turns, cur = t + 1;
        const bool mine = ((cur % 2 == 1) == info.first);  // đội đi trước chơi lượt lẻ
        const int target = mine ? cur : cur + 1;           // lượt kế tiếp của mình
        g->playing = true;
        if (g->savedTurn != t) save(info.id, "_state.json", r.body), g->savedTurn = t;  // có đủ lệnh của cả hai đội tới lượt t

        // Lượt t+1 bắt đầu trong khoảng [lo, hi] + t * D (giờ máy mình); mỗi lần đọc làm hẹp khoảng này.
        g->hi = std::min(g->hi, got - t * D);
        g->lo = std::max(g->lo, sent - 0.0 - (t + 1) * D);
        if (g->lo > g->hi) {  // đồng hồ lượt của server trôi: đo lại từ lần đọc này
            g->hi = got - t * D;
            g->lo = std::min(g->hi, sent - (t + 1) * D);
        }
        const double turnEnd = g->lo + (t + 1) * D;  // sớm nhất có thể hết lượt đang diễn ra
        // Biết chưa rõ mốc thì hỏi ở giữa khoảng, đã rõ (< 0,4 giây) thì hỏi ngay sau khi sang lượt.
        const double gap = g->hi - g->lo;
        g->nextPoll = std::max((gap > 0.4 ? (g->lo + g->hi) / 2 : g->hi + 0.05) + (t + 1) * D, got + 0.5);
        if (gap > 0.4 && g->hi + (t + 1) * D - got > D * 0.98 && t > 0 && g->turn != t) g->nextPoll = got + D - 0.6;
        {
            std::lock_guard<std::mutex> lk(mu);
            g->board = board;
            g->turn = t;
            if (t >= turns) {
                g->done = true, g->playing = false;
                g->status = "Kết thúc";
                auto p = scores(info, board);
                printf("Ván #%lld: kết thúc, điểm %d - %d\n", info.id, p.first, p.second);
                return;
            }
            g->status = mine ? "Lượt của mình" : "Lượt đối thủ";
        }
        if (g->posted == t) return;
        std::string bad = verify_rules(info, board, t, toLogs(data));
        if (!bad.empty()) printf("Ván #%lld lượt %d LỆCH LUẬT: %s\n", info.id, t, bad.c_str());
        if (target > turns) { g->posted = t; return; }

        // Lượt mình: nghĩ kỹ rồi gửi. Lượt địch: gửi trước một bản dự phòng, nghĩ ngắn hơn.
        const double left = std::max(0.0, std::max(turnEnd, got + 0.3 * D) - nowSec());
        const int ms = (int)(1000 * (mine ? std::min(6.0, left - std::max(1.0, left * 0.33)) : std::min(1.0, left * 0.25)));
        std::string note;
        const double think0 = nowSec();
        std::vector<Action> actions = decide(info, board, t, std::max(60, ms), leadFor(g), &note);
        std::string body = "{\"turn\":" + std::to_string(target) + ",\"actions\":[";
        for (size_t k = 0; k < actions.size(); k++) {
            if (k) body += ",";
            body += "{\"type\":" + std::to_string(actions[k].type) + ",\"dir\":" + std::to_string(actions[k].dir) + "}";
        }
        body += "]}";
        const double think = nowSec() - think0;
        const std::string path = "/matches/" + std::to_string(info.id);
        Resp res = api->req(L"POST", path, &body);
        if (res.code == 0 || res.code >= 500) res = api->req(L"POST", path, &body);  // lỗi mạng: thử lại một lần
        g->posted = t;
        const auto sc = scores(info, board);
        char num[200];
        snprintf(num, sizeof num, "{\"turn\":%d,\"target\":%d,\"mine\":%s,\"score\":[%d,%d],\"think\":%.2f,\"left\":%.2f,\"code\":%d,", t, target,
                 mine ? "true" : "false", sc.first, sc.second, think, turnEnd - nowSec(), res.code);
        save(info.id, "_quyetdinh.jsonl", std::string(num) + "\"note\":" + quote(note) + ",\"rule\":" + quote(bad) + ",\"sent\":" + body + "}\n", true);
        std::string log = "Gửi lượt " + std::to_string(target) + (mine ? "" : " (dự phòng)") + ": " +
                          (res.code == 200 ? std::string("OK") : std::to_string(res.code) + " " + trimBody(res.body));
        printf("Ván #%lld: %s | %s\n", info.id, log.c_str(), note.c_str());
        std::lock_guard<std::mutex> lk(mu);
        g->log = log;
    }
};
