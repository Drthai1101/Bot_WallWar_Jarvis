// Không cần sửa file này: vòng lặp bot - lấy danh sách ván, hỏi trạng thái từng ván,
// gọi decide() mỗi khi có lượt mới và gửi hành động lên server. Chỉ main.cpp include file này.
#pragma once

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

struct GameState {
    GameInfo info;
    Board board;
    int turn = 0;
    std::string status = "Chờ";
    int posted = -1;  // lượt (turn) gần nhất đã gửi hành động
    bool done = false;
    std::string log;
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

    void setMsg(const std::string& m) {
        std::lock_guard<std::mutex> lk(mu);
        if (m != msg) printf("%s\n", m.c_str());
        msg = m;
    }

    void step(GameState* g) {
        GameInfo info;
        int posted;
        {
            std::lock_guard<std::mutex> lk(mu);
            info = g->info;
            posted = g->posted;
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
        Board board = toBoard(data["board"]);
        int t = data["turn"].toInt(), turns = info.turns;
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
        std::vector<Action> actions = decide(info, board);
        std::string body = "{\"turn\":" + std::to_string(target) + ",\"actions\":[";
        for (size_t k = 0; k < actions.size(); k++) {
            if (k) body += ",";
            body += "{\"type\":" + std::to_string(actions[k].type) + ",\"dir\":" + std::to_string(actions[k].dir) + "}";
        }
        body += "]}";
        Resp res = api->req(L"POST", "/matches/" + std::to_string(info.id), &body);
        std::string log = "Gửi lượt " + std::to_string(target) + ": " +
                          (res.code == 200 ? std::string("OK") : std::to_string(res.code) + " " + trimBody(res.body));
        printf("Ván #%lld: %s\n", info.id, log.c_str());
        std::lock_guard<std::mutex> lk(mu);
        g->log = log;
    }
};
