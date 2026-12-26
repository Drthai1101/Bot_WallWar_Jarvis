// Không cần sửa file này: đọc tham số dòng lệnh, khởi động luồng bot và mở giao diện.
// Bot WallWar - template C++17 cho Windows. Chiến thuật nằm trong strategy.cpp (xem hướng dẫn ở đó).

#include <cstdio>
#include <cstdlib>
#include <exception>
#include <string>
#include <thread>

#include "api.h"
#include "bot.h"
#include "gui.h"

bool setStrategyMode(const std::string& name);

int main(int argc, char** argv) {
    SetConsoleOutputCP(CP_UTF8);
    setvbuf(stdout, nullptr, _IONBF, 0);
    std::string server = SERVER, token = TOKEN;
    long long match = -1;
    for (int i = 1; i < argc; i++) {
        std::string a = argv[i];
        bool hasNext = i + 1 < argc;
        if (a == "--server" && hasNext) server = argv[++i];
        else if (a == "--token" && hasNext) token = argv[++i];
        else if (a == "--mode" && hasNext) {
            if (!setStrategyMode(argv[++i])) {
                std::fprintf(stderr, "--mode: auto | sprint | marathon | breach\n");
                return 2;
            }
        }
        else if (a == "--match" && hasNext) match = std::atoll(argv[++i]);  // chỉ chơi ván có id này
        else {
            printf("Cách dùng: bot.exe --token TOKEN [--server URL] [--match ID_VAN] [--mode auto|sprint|marathon|breach]\n");
            return 2;
        }
    }
    if (token.empty()) {
        printf("thiếu token: sửa TOKEN trong api.h hoặc chạy với --token\n");
        return 2;
    }
    Api* api;
    try {
        api = new Api(server, token);
    } catch (std::exception& e) {
        printf("Lỗi: %s\n", e.what());
        return 1;
    }
    gBot = new Bot(api, match);  // không giải phóng: luồng bot chạy tới khi thoát chương trình
    std::thread([] { gBot->run(); }).detach();

    run_gui();
    ExitProcess(0);  // dừng luôn luồng bot
}
