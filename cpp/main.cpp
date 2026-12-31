// Online client entry point and command-line options.
// Bot WallWar - template C++17 cho Windows. Chiến thuật nằm trong strategy.cpp (xem hướng dẫn ở đó).

#include <cstdio>
#include <cstdlib>
#include <exception>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <thread>

#include "api.h"
#include "bot.h"
#include "gui.h"

namespace {
std::string trim(const std::string& value) {
    auto start = value.find_first_not_of(" \t\r\n");
    if (start == std::string::npos) return {};
    return value.substr(start, value.find_last_not_of(" \t\r\n") - start + 1);
}

std::string readTeamToken(const std::filesystem::path& file) {
    std::ifstream input(file, std::ios::binary);
    std::string line;
    while (std::getline(input, line)) {
        if (line.compare(0, 3, "\xEF\xBB\xBF") == 0) line.erase(0, 3);
        auto equal = line.find('=');
        if (equal == std::string::npos || trim(line.substr(0, equal)) != "TEAM_TOKEN") continue;
        auto value = trim(line.substr(equal + 1));
        if (value.size() >= 2 && (value.front() == '"' || value.front() == '\'') &&
            value.back() == value.front()) {
            value = value.substr(1, value.size() - 2);
        }
        return value;
    }
    return {};
}

std::string loadTeamToken() {
    wchar_t executable[32768];
    DWORD length = GetModuleFileNameW(nullptr, executable, static_cast<DWORD>(std::size(executable)));
    if (!length || length >= std::size(executable)) return {};
    auto dir = std::filesystem::path(executable).parent_path();
    auto root = dir.filename() == L"cpp" ? dir.parent_path() : dir;
    return readTeamToken(root / L".env");
}
} // namespace

int main(int argc, char** argv) {
    SetConsoleOutputCP(CP_UTF8);
    setvbuf(stdout, nullptr, _IONBF, 0);
    std::string server = SERVER;
    std::string token = loadTeamToken();
    if (token.empty()) token = TOKEN;
    long long match = -1;
    matchlog::fs::path logFile;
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
        else if (a == "--preset" && hasNext) {
            if (!setStrategyPreset(argv[++i])) {
                std::fprintf(stderr, "--preset: auto | castle | pond | wide | brawl\n");
                return 2;
            }
        }
        else if (a == "--log" && hasNext && argv[i+1][0]) logFile=matchlog::fs::u8path(argv[++i]);
        else if (a == "--match" && hasNext) match = std::atoll(argv[++i]);  // chỉ chơi ván có id này
        else {
            printf("Cách dùng: bot.exe [--token TOKEN] [--server URL] [--match ID_VAN] [--mode auto|sprint|marathon|breach] [--preset auto|castle|pond|wide|brawl] [--log FILE.jsonl]\n");
            return 2;
        }
    }
    if (token.empty()) {
        printf("Thiếu token: điền TEAM_TOKEN trong tệp .env ở thư mục gốc của dự án.\n");
        return 2;
    }
    Api* api;
    try {
        api = new Api(server, token);
    } catch (std::exception& e) {
        printf("Lỗi: %s\n", e.what());
        return 1;
    }
    auto* journal=new matchlog::Journal();
    gBot = new Bot(api,match,journal,std::move(logFile));  // không giải phóng: luồng bot chạy tới khi thoát chương trình
    std::thread([] { gBot->run(); }).detach();

    run_gui();
    journal->close();
    ExitProcess(0);  // dừng luôn luồng bot
}
