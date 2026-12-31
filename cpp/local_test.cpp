// WallWar benchmark and local playback. Only the active team submits actions each turn.
#include "gui.h"
#include "boss_rival.h"
#include "json.h"
#include "match_log.h"
#include "strategy.h"

#include <array>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <iterator>
#include <limits>
#include <locale>
#include <optional>
#include <sstream>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

namespace {
namespace fs = std::filesystem;
using Clock = std::chrono::steady_clock;
constexpr int MaxSide = 25;
constexpr int MaxMasons = 6;
constexpr int MaxCells = MaxSide * MaxSide;
constexpr int QuickMs = 7;

struct Options {
    fs::path map, directory, log;
    std::string preset = "auto", opponent = "mirror";
    bool all18 = false, small9 = false, swap = false, verbose = false, quick = true, help = false;
    bool gui = false, headless = false;
};

Options parseOptions(int argc, char** argv) {
    Options options;
    for (int i = 1; i < argc; ++i) {
        const std::string flag = argv[i];
        auto value = [&]() -> std::string {
            if (i + 1 == argc || std::string(argv[i+1]).rfind("--", 0) == 0 || !*argv[i+1])
                throw std::invalid_argument("missing value for " + flag);
            return argv[++i];
        };
        if (flag == "--map") options.map = fs::u8path(value());
        else if (flag == "--map-dir") options.directory = fs::u8path(value());
        else if (flag == "--all18") options.all18 = true;
        else if (flag == "--small9") options.small9 = true;
        else if (flag == "--gui") options.gui = true;
        else if (flag == "--headless") options.headless = true;
        else if (flag == "--preset") options.preset = value();
        else if (flag == "--opponent") options.opponent = value();
        else if (flag == "--log") options.log = fs::u8path(value());
        else if (flag == "--swap") options.swap = true;
        else if (flag == "--no-swap") options.swap = false;
        else if (flag == "--quiet") options.verbose = false;
        else if (flag == "--verbose") options.verbose = true;
        else if (flag == "--quick") options.quick = true;
        else if (flag == "--full") options.quick = false;
        else if (flag == "--help" || flag == "-h") options.help = true;
        else throw std::invalid_argument("unknown option " + flag);
    }
    if (options.all18 && options.small9)
        throw std::invalid_argument("--all18 cannot be combined with --small9");
    if (!options.map.empty() && (!options.directory.empty() || options.all18 || options.small9))
        throw std::invalid_argument("--map cannot be combined with --map-dir, --all18 or --small9");
    if (options.gui && (options.headless || (!options.directory.empty() && !options.all18 && !options.small9)))
        throw std::invalid_argument("--gui supports --map, --all18 or --small9");
    if (options.map.empty() && options.directory.empty() && !options.gui && !options.small9) options.all18 = true;
    if (!setStrategyPreset(options.preset))
        throw std::invalid_argument("unknown --preset " + options.preset);
    if (options.opponent != "mirror" && options.opponent != "boss" && !setStrategyPreset(options.opponent))
        throw std::invalid_argument("unknown --opponent " + options.opponent);
    return options;
}

void printHelp() {
    std::cout <<
        "Usage: local_test.exe [--map <file> | --map-dir <dir> | --all18 | --small9]\n"
        "  --all18                         run A11 through C25 from ./maps or ../maps (default)\n"
        "  --small9                        run A11/A13/A15 through C11/C13/C15\n"
        "                                  optionally set the directory with --map-dir\n"
        "  --gui                           open playback with map and swap controls\n"
        "  --headless                      run in the console (default for batches)\n"
        "  --preset auto|castle|pond|wide|brawl            default: auto\n"
        "  --opponent mirror|auto|castle|pond|wide|brawl|boss   default: mirror\n"
        "  --swap                          play as Blue, then as Red, on each map\n"
        "  --no-swap                       play once as Blue on each map (default)\n"
        "  --quiet | --verbose             table only (default) or include every board and score\n"
        "  --quick | --full                7 ms search cap (default) or phase search budget\n"
        "  --log <path>                    append JSONL (default: logs/local_<session>.jsonl)\n";
}

struct Map {
    std::string name;
    Board board;
    GameInfo game;
};

int readInt(const Json& field, const char* name, int min, int max) {
    if (field.type != Json::Num || !std::isfinite(field.n) ||
        field.n < min || field.n > max || std::trunc(field.n) != field.n)
        throw std::runtime_error(std::string(name) + " must be an integer in " +
                                 std::to_string(min) + ".." + std::to_string(max));
    return field.toInt();
}

Grid readGrid(const Json& object, const char* key, const Board& board,
              int min, int max, bool optional = false) {
    const Json* field = object.get(key);
    Grid grid(board.height, std::vector<int>(board.width));
    if (!field && optional) return grid;
    if (!field || field->type != Json::Arr || field->a.size() != size_t(board.height))
        throw std::runtime_error(std::string(key) + " must have " + std::to_string(board.height) + " rows");
    for (int y = 0; y < board.height; ++y) {
        const Json& row = field->a[y];
        if (row.type != Json::Arr || row.a.size() != size_t(board.width))
            throw std::runtime_error(std::string(key) + " rows must have " +
                                     std::to_string(board.width) + " columns");
        for (int x = 0; x < board.width; ++x) grid[y][x] = readInt(row.a[x], key, min, max);
    }
    return grid;
}

Map loadMap(const fs::path& path) {
    try {
        std::ifstream input(path, std::ios::binary);
        if (!input) throw std::runtime_error("cannot open map");
        std::string data((std::istreambuf_iterator<char>(input)), {});
        if (data.compare(0, 3, "\xef\xbb\xbf") == 0) data.erase(0, 3);
        const Json root = JsonParser(data).parse();
        const Json& config = root.get("match") ? root["match"] : root;
        const Json& tiles = config.get("board") ? config["board"] : config;
        Map map;
        map.name = path.filename().u8string();
        Board& b = map.board;
        GameInfo& g = map.game;
        b.width = readInt(tiles["width"], "width", 1, MaxSide);
        b.height = readInt(tiles["height"], "height", 1, MaxSide);
        b.mason = readInt(tiles["mason"], "mason", 1, MaxMasons);
        g.turns = readInt(config["turns"], "turns", 2, std::numeric_limits<int>::max()/10);
        g.turnSeconds = readInt(config["turnSeconds"], "turnSeconds", 1, 15);
        const Json* bonus = config.get("bonus");
        auto points = [&](const char* nested, const char* flat) {
            return bonus ? readInt((*bonus)[nested], nested, 1, 100)
                         : readInt(config[flat], flat, 1, 100);
        };
        g.bonusWall = points("wall", "bonusWall");
        g.bonusTerritory = points("territory", "bonusTerritory");
        g.bonusCastle = points("castle", "bonusCastle");
        b.structures = readGrid(tiles, "structures", b, 0, CASTLE);
        b.masons = readGrid(tiles, "masons", b, -b.mason, b.mason);
        b.walls = readGrid(tiles, "walls", b, 0, 2, true);
        b.territories = readGrid(tiles, "territories", b, 0, 3, true);

        std::array<int, 2*MaxMasons+1> count{};
        for (int y = 0; y < b.height; ++y) for (int x = 0; x < b.width; ++x) {
            int id = b.masons[y][x];
            if (id && b.structures[y][x] == POND)
                throw std::runtime_error("a mason starts on a pond");
            if (b.walls[y][x] && b.structures[y][x] == CASTLE)
                throw std::runtime_error("a wall starts on a castle");
            ++count[id+MaxMasons];
        }
        for (int id = 1; id <= b.mason; ++id)
            if (count[MaxMasons+id] != 1 || count[MaxMasons-id] != 1)
                throw std::runtime_error("masons must contain each signed ID exactly once");
        return map;
    } catch (const std::exception& error) {
        throw std::runtime_error(path.u8string() + ": " + error.what());
    }
}

std::vector<Map> loadMaps(const Options& options) {
    if (!options.map.empty()) return {loadMap(options.map)};
    fs::path directory = options.directory;
    if (directory.empty()) directory = fs::is_directory("maps") ? "maps" : "../maps";
    std::vector<fs::path> paths;
    if (options.all18 || options.small9) {
        for (char family : {'A', 'B', 'C'}) for (int size : {11, 13, 15, 17, 21, 25}) {
            if (options.small9 && size > 15) continue;
            const std::string name = family + std::to_string(size);
            auto plain = directory / (name + ".json");
            auto config = directory / (name + ".config.json");
            const bool hasPlain = fs::is_regular_file(plain), hasConfig = fs::is_regular_file(config);
            if (hasPlain == hasConfig)
                throw std::runtime_error((directory / name).u8string() +
                                         (hasPlain ? ": duplicate official map" : ": missing official map"));
            paths.push_back(hasPlain ? plain : config);
        }
    } else {
        for (const auto& entry : fs::directory_iterator(directory))
            if (entry.is_regular_file() && entry.path().extension() == ".json") paths.push_back(entry.path());
        if (paths.empty()) throw std::runtime_error("no .json maps in " + directory.u8string());
    }
    std::sort(paths.begin(), paths.end());
    std::vector<Map> maps;
    maps.reserve(paths.size());
    for (const auto& path : paths) maps.push_back(loadMap(path));
    return maps;
}

Map loadGuiMap(const Options& options) {
    if (!options.map.empty()) return loadMap(options.map);
    const auto directories = options.directory.empty() ? std::vector<fs::path>{"maps", "../maps"}
                                                       : std::vector<fs::path>{options.directory};
    for (const auto& directory : directories)
        for (const char* filename : {"A11.json", "A11.config.json"}) {
            const auto path = directory / filename;
            if (fs::is_regular_file(path)) return loadMap(path);
        }
    throw std::runtime_error("A11 was not found in ./maps or ../maps; use --map <file>");
}

int swapTeams(int mask) { return ((mask & 1) << 1) | (mask >> 1); }

void updateTerritories(Board& b) {
    std::array<int, MaxCells> closed{};
    for (int team : {1, 2}) {
        std::array<bool, MaxCells> outside{};
        std::array<int, MaxCells> queue{};
        int head = 0, tail = 0;
        auto visit = [&](int x, int y) {
            if (x < 0 || x >= b.width || y < 0 || y >= b.height) return;
            int cell = y*b.width+x;
            if (outside[cell] || b.walls[y][x] == team) return;
            outside[cell] = true;
            queue[tail++] = cell;
        };
        for (int x = 0; x < b.width; ++x) { visit(x, 0); visit(x, b.height-1); }
        for (int y = 0; y < b.height; ++y) { visit(0, y); visit(b.width-1, y); }
        while (head < tail) {
            const int cell = queue[head++];
            for (int d = 2; d <= 8; d += 2)
                visit(cell%b.width+DX[d], cell/b.width+DY[d]);
        }
        for (int y = 0; y < b.height; ++y) for (int x = 0; x < b.width; ++x)
            if (!outside[y*b.width+x] && b.walls[y][x] != team) closed[y*b.width+x] |= team;
    }
    for (int y = 0; y < b.height; ++y) for (int x = 0; x < b.width; ++x) {
        const int claim = closed[y*b.width+x];
        const int open = b.walls[y][x] ? 0 : b.territories[y][x] & ~swapTeams(claim);
        b.territories[y][x] = claim | open;
    }
}

// Collect each phase before applying it. Movement sees post-masonry walls and
// pre-movement occupancy, and every mover in a collision stays at its origin.
int resolveTurn(Board& b, const std::vector<Action>& plan) {
    if (plan.size() != size_t(b.mason))
        return static_cast<int>(std::max(plan.size(), size_t(b.mason)));

    std::array<int, MaxMasons> origin{}, target{};
    target.fill(-1);
    for (int y = 0; y < b.height; ++y) for (int x = 0; x < b.width; ++x)
        if (b.masons[y][x] > 0) origin[b.masons[y][x]-1] = y*b.width+x;

    int invalid = 0;
    for (int i = 0; i < b.mason; ++i) {
        const auto [type, dir] = plan[i];
        if (type == STAY && dir == 0) continue;
        if (type < MOVE || type > DESTROY || dir < 1 || dir > 8 || (type != MOVE && dir%2)) {
            ++invalid;
            continue;
        }
        const int x = origin[i]%b.width+DX[dir], y = origin[i]/b.width+DY[dir];
        if (x < 0 || x >= b.width || y < 0 || y >= b.height) ++invalid;
        else target[i] = y*b.width+x;
    }

    bool wallsChanged = false;
    for (int phase : {DESTROY, BUILD, MOVE}) {
        auto accepted = target;
        for (int i = 0; i < b.mason; ++i) {
            if (plan[i].type != phase || target[i] < 0) {
                accepted[i] = -1;
                continue;
            }
            const int x = target[i]%b.width, y = target[i]/b.width;
            const int wall = b.walls[y][x], mason = b.masons[y][x], terrain = b.structures[y][x];
            const bool legal = phase == DESTROY ? wall != 0 :
                phase == BUILD ? !wall && mason >= 0 && terrain != CASTLE :
                wall != 2 && !mason && terrain != POND;
            if (!legal) {
                accepted[i] = -1;
                ++invalid;
            }
        }
        for (int i = 0; i < b.mason; ++i) {
            const int cell = accepted[i];
            if (cell < 0) continue;
            const int x = cell%b.width, y = cell/b.width;
            if (phase == MOVE) {
                if (std::count(accepted.begin(), accepted.end(), cell) != 1) {
                    ++invalid;
                    continue;
                }
                b.masons[origin[i]/b.width][origin[i]%b.width] = 0;
                b.masons[y][x] = i+1;
            } else {
                b.walls[y][x] = phase == BUILD ? 1 : 0;
                b.territories[y][x] = 0;
                wallsChanged = true;
            }
        }
    }
    if (wallsChanged) updateTerritories(b);
    return invalid;
}

void reverseView(const Board& source, Board& destination) {
    for (int y = 0; y < source.height; ++y) for (int x = 0; x < source.width; ++x) {
        destination.masons[y][x] = -source.masons[y][x];
        destination.walls[y][x] = swapTeams(source.walls[y][x]);
        destination.territories[y][x] = swapTeams(source.territories[y][x]);
    }
}

struct Timing {
    double total = 0, peak = 0;
    long long decisions = 0, overSearch = 0, overTournament = 0, overServer = 0;

    void add(double ms, int searchMs, int tournamentMs, int serverMs) {
        total += ms;
        peak = std::max(peak, ms);
        ++decisions;
        overSearch += ms > searchMs;
        overTournament += ms > tournamentMs;
        overServer += ms > serverMs;
    }

    void merge(const Timing& other) {
        total += other.total;
        peak = std::max(peak, other.peak);
        decisions += other.decisions;
        overSearch += other.overSearch;
        overTournament += other.overTournament;
        overServer += other.overServer;
    }
};

struct Player {
    GameInfo game;
    Board board;
    StrategyContext context;
    OpponentProfile profile;
    std::string preset;
};

struct Result {
    std::pair<int, int> score{};
    std::array<std::string, 2> preset;
    Timing timing;
    long long invalid = 0;

    int diff() const { return score.first-score.second; }
    const char* outcome() const { return diff() > 0 ? "W" : diff() < 0 ? "L" : "D"; }
};

std::vector<int> flatten(const Grid& grid) {
    std::vector<int> cells;
    cells.reserve(grid.size()*grid.front().size());
    for (const auto& row : grid) cells.insert(cells.end(), row.begin(), row.end());
    return cells;
}

struct Playback {
    Bot display{nullptr, -1};
    std::condition_variable changed;
    bool paused = false, stopped = false, running = false;

    bool nextTurn() {
        std::unique_lock<std::mutex> lock(display.mu);
        changed.wait_for(lock, std::chrono::milliseconds(120), [&] { return stopped || paused; });
        changed.wait(lock, [&] { return stopped || !paused; });
        return !stopped;
    }

    void publish(const GameInfo& game, const Board& board, int turn, const std::string& detail) {
        std::lock_guard<std::mutex> lock(display.mu);
        if (turn == 0) {
            auto state = std::make_unique<GameState>();
            state->info = game;
            display.games.push_back(std::move(state));
        }
        auto& state = *display.games.back();
        state.board = board;
        state.turn = turn;
        state.done = turn == game.turns;
        state.status = state.done ? "Kết thúc" : "Đang mô phỏng";
        state.log = detail;
    }

    void pause(bool value) {
        {
            std::lock_guard<std::mutex> lock(display.mu);
            if (!running) return;
            paused = value;
            display.msg = value ? "Đã tạm dừng" : "Đang mô phỏng";
        }
        changed.notify_all();
    }

    void stop() {
        {
            std::lock_guard<std::mutex> lock(display.mu);
            stopped = true;
        }
        changed.notify_all();
    }
};

void printBoard(const Board& b) {
    for (int y = 0; y < b.height; ++y) {
        for (int x = 0; x < b.width; ++x) {
            const int id = b.masons[y][x], wall = b.walls[y][x], terrain = b.structures[y][x];
            const char tile = id > 0 ? char('A'+id-1) : id < 0 ? char('a'-id-1) :
                wall == 1 ? 'W' : wall == 2 ? 'w' : terrain == POND ? '~' : terrain == CASTLE ? 'C' : '.';
            std::cout << tile << ".+-*"[b.territories[y][x]] << ' ';
        }
        std::cout << '\n';
    }
}

std::optional<Result> play(const Map& map, bool first, const Options& options, long long id,
                           std::ostream& log, const std::string& session, Playback* playback) {
    std::array<Player, 2> players{};
    auto& us = players[0];
    auto& opponent = players[1];
    us.board = map.board;
    updateTerritories(us.board);
    opponent.board = us.board;
    reverseView(us.board, opponent.board);
    if (!first) std::swap(us.board, opponent.board);
    us.preset = options.preset;
    opponent.preset = options.opponent == "mirror" ? us.preset : options.opponent;
    std::unique_ptr<BossRival> boss;
    if (opponent.preset == "boss") {
        const auto& b = map.board;
        const auto& g = map.game;
        boss = std::make_unique<BossRival>(b.width, b.height, b.mason, g.turns, !first,
            g.bonusWall, g.bonusTerritory, g.bonusCastle, flatten(b.structures));
    }

    Result result;
    for (int side : {0, 1}) {
        auto& player = players[side];
        player.game = map.game;
        player.game.id = id;
        player.game.first = side == 0 ? first : !first;
        player.game.opponent = players[1-side].preset;
        player.profile.home.reset(player.board);
        player.context.home = &player.profile.home;
        if (side == 1 && boss) {
            result.preset[side] = "boss";
            continue;
        }
        setStrategyPreset(player.preset);
        player.context.prepared = prepareStrategy(player.game, player.board);
        player.context.timeLimitMs = options.quick ? QuickMs : 0;
        result.preset[side] = strategyPresetName(player.context.prepared);
    }

    Board next = us.board;
    const int tournamentMs = decisionBudgetMs(map.game, next.width*next.height);
    const int serverMs = 1000*map.game.turnSeconds;
    if (playback) {
        auto info = us.game;
        info.opponent = result.preset[1] + " · " + map.name;
        playback->publish(info, us.board, 0, "Preset " + result.preset[0]);
    }
    if (options.verbose) {
        const auto [ours, theirs] = scores(us.game, us.board);
        std::cout << '\n' << map.name << " | " << (first ? "1st (Blue)" : "2nd (Red)")
                  << " | start " << ours << ':' << theirs << '\n'
                  << "Tiles: A-F/a-f masons, W/w walls, C castle, ~ pond. Claims: + us, - opp, * both.\n";
        printBoard(us.board);
    }

    const std::string key = ",\"session_id\":" + matchlog::quote(session) +
        ",\"match_id\":" + std::to_string(id) + ",\"map\":" + matchlog::quote(map.name) +
        ",\"first\":" + (first ? "true" : "false");
    for (int turn = 1; turn <= map.game.turns; ++turn) {
        if (playback && !playback->nextTurn()) return std::nullopt;
        const int side = ((turn%2 == 1) == first) ? 0 : 1;
        auto& active = players[side];
        auto& waiting = players[1-side];
        active.context.completedTurn = turn-1;
        active.context.targetTurn = turn;
        active.context.opponent = active.profile.style(turn-1);
        const int searchMs = searchBudgetMs(active.game, next.width*next.height, turn,
                                            active.context.timeLimitMs);
        const bool bossTurn = side == 1 && boss;
        if (!bossTurn) setStrategyPreset(active.preset);
        const auto start = Clock::now();
        std::vector<Action> actions;
        if (bossTurn) {
            const auto proposal = boss->choose(turn-1, searchMs, flatten(active.board.walls),
                flatten(active.board.territories), flatten(active.board.masons));
            actions.reserve(proposal.size());
            for (auto [type, dir] : proposal) actions.push_back({type, dir});
        } else {
            actions = decide(active.game, active.board, active.context);
        }
        const double ms = std::chrono::duration<double, std::milli>(Clock::now()-start).count();
        result.timing.add(ms, searchMs, tournamentMs, serverMs);
        const int invalid = resolveTurn(active.board, actions);
        result.invalid += invalid;
        if (!invalid) {
            active.context.confirmedOwnTurn = turn;
            std::copy(actions.begin(),actions.end(),active.context.confirmedOwnActions);
        }

        reverseView(active.board, next);
        for (int y = 0; y < next.height; ++y) for (int x = 0; x < next.width; ++x) {
            const int mason = waiting.board.masons[y][x];
            if (mason < 0) waiting.context.previousEnemy[-mason-1] = y*next.width+x+1;
        }
        waiting.profile.observe(waiting.game, waiting.board, next, turn-1, turn,
                                invalid ? nullptr : actions.data());
        std::swap(waiting.board, next);
        const auto [ours, theirs] = scores(us.game, us.board);
        log << "{\"type\":\"local_turn\"" << key << ",\"turn\":" << turn
            << ",\"side\":" << side << ",\"preset\":" << matchlog::quote(result.preset[side])
            << ",\"elapsed_ms\":" << ms << ",\"search_budget_ms\":" << searchMs
            << ",\"tournament_budget_ms\":" << tournamentMs << ",\"turn_limit_ms\":" << serverMs
            << ",\"us\":" << ours << ",\"opponent\":" << theirs << ",\"invalid_actions\":" << invalid << "}\n";
        if (options.verbose || invalid) {
            std::cout << map.name << " | turn " << turn << " (" << (side == 0 ? "Us" : "Opp")
                      << ") | " << ours << ':' << theirs << " | " << ms << " ms"
                      << " | invalid " << invalid << '\n';
            if (options.verbose) printBoard(us.board);
        }
        result.score = {ours, theirs};
        if (playback) {
            std::ostringstream detail;
            detail << (side == 0 ? "Bot" : "Đối thủ") << " · " << std::fixed << std::setprecision(2)
                   << ms << " ms · Sai luật: " << result.invalid;
            playback->publish(us.game, us.board, turn, detail.str());
        }
    }
    log << "{\"type\":\"local_match\"" << key << ",\"turns\":" << map.game.turns
        << ",\"turn_seconds\":" << map.game.turnSeconds
        << ",\"bonus_wall\":" << map.game.bonusWall << ",\"bonus_territory\":" << map.game.bonusTerritory
        << ",\"bonus_castle\":" << map.game.bonusCastle
        << ",\"us\":" << result.score.first << ",\"opponent\":" << result.score.second
        << ",\"worst_ms\":" << result.timing.peak << ",\"invalid_actions\":" << result.invalid << "}\n";
    return result;
}

int run(const std::vector<Map>& maps, const Options& options, Playback* playback = nullptr) {
    const std::string session = matchlog::sessionId();
    const fs::path logDirectory = fs::current_path().filename() == "cpp" ? "../logs" : "logs";
    const auto path = options.log.empty() ? logDirectory / ("local_" + session + ".jsonl") : options.log;
    if (path.has_parent_path()) fs::create_directories(path.parent_path());
    std::ofstream log(path, std::ios::app);
    if (!log) throw std::runtime_error("cannot open log " + path.u8string());
    log.exceptions(std::ios::badbit | std::ios::failbit);
    log.imbue(std::locale::classic());
    log << std::fixed << std::setprecision(3);
    std::cout << std::fixed << std::setprecision(2)
              << maps.size() << " maps | " << (options.quick ? "quick (7 ms search cap)" : "full (phase search budget)")
              << " | presets " << options.preset << " vs " << options.opponent << '\n'
              << "JSONL: " << path.u8string() << '\n'
              << "Map | Role | Preset (Us/Opp) | Score (Us vs Opp) | Diff | Result | MaxTime(ms) | Invalid\n";
    long long games = 0, wins = 0, losses = 0, draws = 0, invalid = 0, totalDiff = 0;
    Timing timing;
    for (const auto& map : maps) {
        for (bool first : {true, false}) {
            if (!first && !options.swap) break;
            const auto finished = play(map, first, options, ++games, log, session, playback);
            if (!finished) return 0;
            const auto& result = *finished;
            wins += result.diff() > 0;
            losses += result.diff() < 0;
            draws += result.diff() == 0;
            totalDiff += result.diff();
            invalid += result.invalid;
            timing.merge(result.timing);
            std::cout << map.name << " | " << (first ? "1st" : "2nd") << " | "
                      << result.preset[0] << '/' << result.preset[1]
                      << " | " << result.score.first << ':' << result.score.second
                      << " | " << std::showpos << result.diff() << std::noshowpos
                      << " | " << result.outcome() << " | " << result.timing.peak
                      << " | " << result.invalid << std::endl;
        }
    }
    log.flush();
    std::cout << "\nGames | Turns | W/L/D | Win Rate (%) | Average Score Diff | Worst Turn Time (ms) | Invalid\n"
              << games << " | " << timing.decisions << " | " << wins << '/' << losses << '/' << draws
              << " | " << (100.0*wins/games) << " | " << (double(totalDiff)/games)
              << " | " << timing.peak << " | " << invalid << '\n'
              << "Average turn time " << timing.total/timing.decisions << " ms"
              << " | decisions over search/tournament/server limits "
              << timing.overSearch << '/' << timing.overTournament << '/' << timing.overServer << '\n';
    return invalid == 0 ? 0 : 1;
}

int runPlayback(const Options& options) {
    const std::vector<Map> singleMap{loadGuiMap(options)};
    const auto& map = singleMap.front();
    Playback playback;
    std::thread worker;
    int result = 0; // Only the worker writes this. The window thread reads it after join.
    auto stopWorker = [&] {
        playback.stop();
        if (worker.joinable()) worker.join();
    };
    auto startWorker = [&](Options settings, const std::string& selectedMap) {
        stopWorker();
        {
            std::lock_guard<std::mutex> lock(playback.display.mu);
            playback.stopped = playback.paused = false;
            playback.running = true;
            playback.display.games.clear();
            playback.display.msg = "Đang mô phỏng " +
                (selectedMap == "all18" ? std::string("18 bản đồ") :
                 selectedMap == "small9" ? std::string("9 bản đồ nhỏ") : map.name);
        }
        worker = std::thread([&, settings = std::move(settings), selectedMap] {
            try {
                if (selectedMap == "all18" || selectedMap == "small9") {
                    auto suite = settings;
                    suite.map.clear();
                    suite.all18 = selectedMap == "all18";
                    suite.small9 = selectedMap == "small9";
                    result = run(loadMaps(suite), suite, &playback);
                } else {
                    result = run(singleMap, settings, &playback);
                }
                std::lock_guard<std::mutex> lock(playback.display.mu);
                playback.running = false;
                if (!playback.stopped) playback.display.msg = result ? "Có hành động sai luật" : "Đã hoàn tất";
            } catch (const std::exception& error) {
                result = 2;
                std::lock_guard<std::mutex> lock(playback.display.mu);
                playback.running = false;
                playback.display.msg = std::string("Lỗi mô phỏng: ") + error.what();
                std::cerr << playback.display.msg << '\n';
            }
        });
    };
    const LocalGuiValues initial{
        options.all18 ? "all18" : options.small9 ? "small9" : map.name,
        std::to_string(map.board.width) + "x" + std::to_string(map.board.height),
        std::to_string(map.game.turns), std::to_string(map.game.turnSeconds), options.opponent, options.preset,
        options.swap ? "swap" : "no swap"
    };
    auto applied = initial;
    auto apply = [&](const LocalGuiValues& fields, bool restart) {
        bool running;
        {
            std::lock_guard<std::mutex> lock(playback.display.mu);
            running = playback.running;
        }
        if (!restart && running && fields[LocalMap] == applied[LocalMap] &&
            fields[LocalPreset] == applied[LocalPreset] && fields[LocalRival] == applied[LocalRival] &&
            fields[LocalSwap] == applied[LocalSwap]) {
            playback.pause(false);
            return;
        }
        auto settings = options;
        settings.preset = fields[LocalPreset];
        settings.opponent = fields[LocalRival];
        settings.swap = fields[LocalSwap] == "swap";
        startWorker(std::move(settings), fields[LocalMap]);
        applied = fields;
    };
    LocalGuiOptions controls{
        initial,
        [&](const LocalGuiValues& fields) { apply(fields, true); },
        [&](const LocalGuiValues& fields) { apply(fields, false); },
        [&] { playback.pause(true); }
    };
    controls.choices[LocalMap] = {map.name, "small9", "all18"};
    for (int field : {LocalBoardSize, LocalTurns, LocalSeconds})
        controls.choices[field] = {initial[field]};
    controls.choices[LocalPreset] = {"auto", "castle", "pond", "wide", "brawl"};
    controls.choices[LocalRival] = {"mirror", "auto", "castle", "pond", "wide", "brawl", "boss"};
    controls.choices[LocalSwap] = {"no swap", "swap"};

    startWorker(options, initial[LocalMap]);
    gBot = &playback.display;
    bool opened;
    try {
        opened = run_gui(L"WallWar Local", 60, &controls);
    } catch (...) {
        stopWorker();
        gBot = nullptr;
        throw;
    }
    stopWorker();
    gBot = nullptr;
    if (!opened) throw std::runtime_error("could not run the local GUI");
    return result;
}
} // namespace

int main(int argc, char** argv) {
    SetConsoleOutputCP(CP_UTF8);
    try {
        const auto options = parseOptions(argc, argv);
        if (options.help) {
            printHelp();
            return 0;
        }
        if (options.gui || (!options.map.empty() && !options.headless))
            return runPlayback(options);
        return run(loadMaps(options), options);
    } catch (const std::exception& error) {
        std::cerr << "Error: " << error.what() << '\n';
        return 2;
    }
}
