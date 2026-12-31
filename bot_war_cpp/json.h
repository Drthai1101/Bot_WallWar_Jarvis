// Không cần sửa file này: bộ đọc JSON tối giản và chuyển JSON của server thành Board / GameInfo.
#pragma once

#include <cstdlib>
#include <cstring>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include "model.h"

struct Json {
    enum Type { Null, Bool, Num, Str, Arr, Obj } type = Null;
    bool b = false;
    double n = 0;
    std::string s;
    std::vector<Json> a;
    std::vector<std::pair<std::string, Json>> o;

    const Json* get(const std::string& key) const {
        for (auto& kv : o)
            if (kv.first == key) return &kv.second;
        return nullptr;
    }
    const Json& operator[](const std::string& key) const {
        const Json* j = get(key);
        if (!j) throw std::runtime_error("thiếu khoá JSON '" + key + "'");
        return *j;
    }
    int toInt() const { return (int)n; }
    long long toLong() const { return (long long)n; }
};

class JsonParser {
public:
    explicit JsonParser(const std::string& t) : s(t) {}
    Json parse() {
        Json v = value();
        ws();
        if (i != s.size()) fail();
        return v;
    }

private:
    const std::string& s;
    size_t i = 0;

    [[noreturn]] void fail() { throw std::runtime_error("JSON hỏng ở vị trí " + std::to_string(i)); }
    void ws() { while (i < s.size() && (s[i] == ' ' || s[i] == '\t' || s[i] == '\n' || s[i] == '\r')) i++; }
    char peek() { ws(); return i < s.size() ? s[i] : '\0'; }
    void expect(char c) { if (peek() != c) fail(); i++; }
    bool lit(const char* w) {
        size_t n = strlen(w);
        if (s.compare(i, n, w) == 0) { i += n; return true; }
        return false;
    }
    static void utf8(std::string& out, unsigned cp) {
        if (cp < 0x80) out += (char)cp;
        else if (cp < 0x800) { out += (char)(0xC0 | (cp >> 6)); out += (char)(0x80 | (cp & 0x3F)); }
        else if (cp < 0x10000) {
            out += (char)(0xE0 | (cp >> 12)); out += (char)(0x80 | ((cp >> 6) & 0x3F)); out += (char)(0x80 | (cp & 0x3F));
        } else {
            out += (char)(0xF0 | (cp >> 18)); out += (char)(0x80 | ((cp >> 12) & 0x3F));
            out += (char)(0x80 | ((cp >> 6) & 0x3F)); out += (char)(0x80 | (cp & 0x3F));
        }
    }
    unsigned hex4() {
        if (i + 4 > s.size()) fail();
        unsigned v = (unsigned)std::stoul(s.substr(i, 4), nullptr, 16);
        i += 4;
        return v;
    }
    std::string str() {
        expect('"');
        std::string out;
        while (true) {
            if (i >= s.size()) fail();
            char c = s[i++];
            if (c == '"') break;
            if (c != '\\') { out += c; continue; }
            if (i >= s.size()) fail();
            char e = s[i++];
            switch (e) {
                case '"': out += '"'; break;
                case '\\': out += '\\'; break;
                case '/': out += '/'; break;
                case 'b': out += '\b'; break;
                case 'f': out += '\f'; break;
                case 'n': out += '\n'; break;
                case 'r': out += '\r'; break;
                case 't': out += '\t'; break;
                case 'u': {
                    unsigned cp = hex4();
                    if (cp >= 0xD800 && cp < 0xDC00 && i + 6 <= s.size() && s[i] == '\\' && s[i + 1] == 'u') {
                        i += 2;
                        unsigned lo = hex4();
                        cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
                    }
                    utf8(out, cp);
                    break;
                }
                default: fail();
            }
        }
        return out;
    }
    Json value() {
        Json v;
        char c = peek();
        if (c == '{') {
            v.type = Json::Obj;
            i++;
            if (peek() == '}') { i++; return v; }
            while (true) {
                std::string k = str();
                expect(':');
                v.o.emplace_back(std::move(k), value());
                char d = peek();
                i++;
                if (d == '}') break;
                if (d != ',') fail();
            }
        } else if (c == '[') {
            v.type = Json::Arr;
            i++;
            if (peek() == ']') { i++; return v; }
            while (true) {
                v.a.push_back(value());
                char d = peek();
                i++;
                if (d == ']') break;
                if (d != ',') fail();
            }
        } else if (c == '"') {
            v.type = Json::Str;
            v.s = str();
        } else if (lit("true")) { v.type = Json::Bool; v.b = true; }
        else if (lit("false")) { v.type = Json::Bool; v.b = false; }
        else if (lit("null")) { v.type = Json::Null; }
        else {
            size_t st = i;
            while (i < s.size() && strchr("+-0123456789.eE", s[i])) i++;
            if (st == i) fail();
            v.type = Json::Num;
            v.n = std::strtod(s.substr(st, i - st).c_str(), nullptr);
        }
        return v;
    }
};

inline Grid toGrid(const Json* j) {
    Grid g;
    if (!j || j->type != Json::Arr) return g;
    for (auto& row : j->a) {
        std::vector<int> r;
        for (auto& c : row.a) r.push_back(c.toInt());
        g.push_back(std::move(r));
    }
    return g;
}

inline Board toBoard(const Json& j) {
    Board b;
    b.width = j["width"].toInt();
    b.height = j["height"].toInt();
    if (const Json* m = j.get("mason")) b.mason = m->toInt();
    b.structures = toGrid(j.get("structures"));
    b.masons = toGrid(j.get("masons"));
    b.walls = toGrid(j.get("walls"));
    b.territories = toGrid(j.get("territories"));
    return b;
}

inline GameInfo toGameInfo(const Json& j) {
    GameInfo g;
    g.id = j["id"].toLong();
    g.turns = j["turns"].toInt();
    if (const Json* t = j.get("turnSeconds")) g.turnSeconds = t->toInt();
    if (const Json* b = j.get("bonus")) {
        if (const Json* v = b->get("wall")) g.bonusWall = v->toInt();
        if (const Json* v = b->get("territory")) g.bonusTerritory = v->toInt();
        if (const Json* v = b->get("castle")) g.bonusCastle = v->toInt();
    }
    if (const Json* f = j.get("first")) g.first = f->b;
    if (const Json* o = j.get("opponent")) g.opponent = o->s;
    return g;
}
