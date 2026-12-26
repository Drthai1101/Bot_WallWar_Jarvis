// Không cần sửa file này: gọi API server qua WinHTTP (gửi token, tối đa 5 request / 5 giây,
// tự thử lại khi gặp 429) và địa chỉ server / token mặc định.
#pragma once

#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <winhttp.h>

#include <chrono>
#include <deque>
#include <stdexcept>
#include <string>
#include <thread>

#ifdef _MSC_VER
#pragma comment(lib, "winhttp.lib")
#pragma comment(lib, "gdi32.lib")
#pragma comment(lib, "user32.lib")
#endif

inline std::string SERVER = "https://procon-server.2nghin0tram16.workers.dev";
inline std::string TOKEN = "";  // dán token của đội vào đây, hoặc chạy với --token
// Server giới hạn mỗi token tối đa 5 request trong bất kỳ 5 giây nào (gửi dồn được, trung bình 1 request/giây).
inline constexpr size_t MAX_REQUESTS = 5;
inline constexpr int WINDOW_MS = 5200;  // 5 giây + 0,2 giây dự phòng độ trễ mạng

// ======================= Tiện ích chuỗi =======================
inline std::wstring widen(const std::string& s) {
    if (s.empty()) return L"";
    int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0);
    std::wstring w(n, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), &w[0], n);
    return w;
}

inline std::string trimBody(std::string s) {  // nội dung lỗi gọn trên 1 dòng
    for (char& c : s)
        if (c == '\r' || c == '\n') c = ' ';
    if (s.size() > 200) s = s.substr(0, 200) + "...";
    return s;
}

// ======================= HTTP (WinHTTP) =======================
struct Resp {
    int code = 0;      // mã HTTP, 0 nếu lỗi mạng
    std::string body;  // nội dung thô (hoặc mô tả lỗi mạng)
};

class Api {
public:
    Api(const std::string& server, const std::string& token) : token(token) {
        std::wstring url = widen(server);
        while (!url.empty() && url.back() == L'/') url.pop_back();
        URL_COMPONENTS uc{};
        uc.dwStructSize = sizeof(uc);
        wchar_t hostBuf[256] = {0}, pathBuf[1024] = {0};
        uc.lpszHostName = hostBuf;
        uc.dwHostNameLength = 256;
        uc.lpszUrlPath = pathBuf;
        uc.dwUrlPathLength = 1024;
        if (!WinHttpCrackUrl(url.c_str(), 0, 0, &uc)) throw std::runtime_error("địa chỉ server không hợp lệ");
        host = hostBuf;
        prefix = pathBuf;
        port = uc.nPort;
        secure = uc.nScheme == INTERNET_SCHEME_HTTPS;
        session = WinHttpOpen(L"bot-wallwar-template", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, WINHTTP_NO_PROXY_NAME,
                              WINHTTP_NO_PROXY_BYPASS, 0);
        if (!session) throw std::runtime_error("WinHttpOpen thất bại");
        WinHttpSetTimeouts(session, 10000, 10000, 10000, 10000);
        connect = WinHttpConnect(session, host.c_str(), port, 0);
        if (!connect) throw std::runtime_error("WinHttpConnect thất bại");
    }

    // Trả về (mã HTTP, nội dung). Tự giãn cách và thử lại khi gặp 429.
    Resp req(const wchar_t* method, const std::string& path, const std::string* body = nullptr) {
        for (int attempt = 0; attempt < 5; attempt++) {
            while (sent.size() >= MAX_REQUESTS) {  // đủ 5 request trong cửa sổ: chờ request cũ nhất ra khỏi cửa sổ
                auto until = sent.front() + std::chrono::milliseconds(WINDOW_MS);
                if (std::chrono::steady_clock::now() < until) std::this_thread::sleep_for(until - std::chrono::steady_clock::now());
                sent.pop_front();
            }
            sent.push_back(std::chrono::steady_clock::now());
            Resp r = once(method, path, body);
            if (r.code == 429) { std::this_thread::sleep_for(std::chrono::seconds(1)); continue; }
            return r;
        }
        return {429, "Too Many Requests"};
    }

private:
    std::string token;
    std::wstring host, prefix;
    INTERNET_PORT port = 443;
    bool secure = true;
    HINTERNET session = nullptr, connect = nullptr;
    std::deque<std::chrono::steady_clock::time_point> sent;  // thời điểm các request gần nhất

    Resp once(const wchar_t* method, const std::string& path, const std::string* body) {
        Resp r;
        std::wstring full = prefix + widen(path);
        HINTERNET h = WinHttpOpenRequest(connect, method, full.c_str(), nullptr, WINHTTP_NO_REFERER,
                                         WINHTTP_DEFAULT_ACCEPT_TYPES, secure ? WINHTTP_FLAG_SECURE : 0);
        if (!h) {
            r.body = "WinHTTP lỗi " + std::to_string(GetLastError());
            return r;
        }
        std::wstring headers = L"procon-token: " + widen(token) + L"\r\nContent-Type: application/json\r\n";
        DWORD len = body ? (DWORD)body->size() : 0;
        BOOL ok = WinHttpSendRequest(h, headers.c_str(), (DWORD)-1L,
                                     body ? (LPVOID)body->data() : WINHTTP_NO_REQUEST_DATA, len, len, 0) &&
                  WinHttpReceiveResponse(h, nullptr);
        if (!ok) {
            r.body = "WinHTTP lỗi " + std::to_string(GetLastError());
            WinHttpCloseHandle(h);
            return r;
        }
        DWORD status = 0, sz = sizeof(status);
        WinHttpQueryHeaders(h, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX,
                            &status, &sz, WINHTTP_NO_HEADER_INDEX);
        r.code = (int)status;
        while (true) {
            DWORD avail = 0;
            if (!WinHttpQueryDataAvailable(h, &avail) || avail == 0) break;
            std::string buf(avail, '\0');
            DWORD got = 0;
            if (!WinHttpReadData(h, &buf[0], avail, &got) || got == 0) break;
            r.body.append(buf.data(), got);
        }
        WinHttpCloseHandle(h);
        return r;
    }
};
