// Không cần sửa file này: đọc tham số dòng lệnh, khởi động luồng bot và mở giao diện.
// Bot WallWar - template C++17 cho Windows. Chiến thuật nằm trong strategy.cpp (xem hướng dẫn ở đó).

#include <cstdio>
#include <cstdlib>
#include <exception>
#include <fstream>
#include <string>
#include <thread>

#include "api.h"
#include "bot.h"
#include "gui.h"

int main(int argc, char** argv) {
    SetConsoleOutputCP(CP_UTF8);
    setvbuf(stdout, nullptr, _IONBF, 0);
    std::string server = SERVER, token = TOKEN;
    long long match = -1;
    bool gui = true;
    for (int i = 1; i < argc; i++) {
        std::string a = argv[i];
        bool hasNext = i + 1 < argc;
        if (a == "--server" && hasNext) server = argv[++i];
        else if (a == "--token" && hasNext) token = argv[++i];
        else if (a == "--match" && hasNext) match = std::atoll(argv[++i]);  // chỉ chơi ván có id này
        else if (a == "--nogui") gui = false;  // chỉ in log ra màn hình lệnh
        else {
            printf("Cách dùng: bot.exe --token TOKEN [--server URL] [--match ID_VAN] [--nogui]\n");
            return 2;
        }
    }
    for (const char* f : {"token.txt", "../token.txt", "cpp/token.txt"})  // token.txt đã có trong .gitignore
        if (token.empty()) std::ifstream(f) >> token;
    if (token.empty()) {
        printf("thiếu token: ghi token vào file token.txt hoặc chạy với --token\n");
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
    if (!gui) { gBot->run(); return 0; }
    std::thread([] { gBot->run(); }).detach();

    run_gui();
    ExitProcess(0);  // dừng luôn luồng bot
}
