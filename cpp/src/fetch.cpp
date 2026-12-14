// lib/fetch.lua + lib/http.lua: HTTP / HTTPS GET through WinHTTP in a thread, so the panel never freezes.
// Fetch::get(url, maxBytes, callback); Fetch::update() must be called every frame and runs the callbacks.
#include "helper.hpp"

#include <windows.h>
#include <winhttp.h>

#include <atomic>
#include <thread>

namespace {

// What a worker thread shares with the main thread. The thread never touches anything else (so quitting with
// requests in flight is safe: the callbacks stay on the main thread side).
struct Result {
    std::atomic<bool> done{false};
    bool ok = false;
    std::string body, error;
};

struct Job {
    std::shared_ptr<Result> result;
    Fetch::Callback callback;
};

// never destroyed: a callback may own GL objects, which must not be freed during static destruction
std::vector<Job>& jobs() {
    static std::vector<Job>* list = new std::vector<Job>;
    return *list;
}

std::wstring wide(const std::string& s) {
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    std::wstring w(n, L'\0');
    if (n > 0) MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), &w[0], n);
    return w;
}

struct Handle {
    HINTERNET h = nullptr;
    ~Handle() {
        if (h) WinHttpCloseHandle(h);
    }
};

// Fills r.body and r.ok, or r.error. maxBytes caps the answer.
void httpGet(const std::string& url, size_t maxBytes, Result& r) {
    // ^(https?)://([^/:]+):?(%d*)(/?.*)$
    const bool secure = url.compare(0, 8, "https://") == 0;
    if (!secure && url.compare(0, 7, "http://") != 0) {
        r.error = "Bad URL: " + url;
        return;
    }
    const size_t hostStart = secure ? 8 : 7;
    size_t p = url.find_first_of("/:", hostStart);
    if (p == std::string::npos) p = url.size();
    const std::string host = url.substr(hostStart, p - hostStart);
    if (host.empty()) {
        r.error = "Bad URL: " + url;
        return;
    }
    if (p < url.size() && url[p] == ':') ++p;
    unsigned port = 0;
    bool hasPort = false;
    for (; p < url.size() && url[p] >= '0' && url[p] <= '9'; ++p) {
        hasPort = true;
        port = (port * 10 + (url[p] - '0')) & 0xFFFF;
    }
    if (!hasPort) port = secure ? 443 : 80;
    std::string path = url.substr(p);
    if (path.empty()) path = "/";

    Handle session, connection, request;  // closed in reverse order
    session.h = WinHttpOpen(L"VizHelper/1.4 (https://github.com/BGamerManu/VizHelper)", 0, nullptr, nullptr, 0);
    if (!session.h) return;  // quirk: the Lua returns no error message here

    WinHttpSetTimeouts(session.h, 10000, 10000, 15000, 20000);
    connection.h = WinHttpConnect(session.h, wide(host).c_str(), static_cast<INTERNET_PORT>(port), 0);
    if (!connection.h) {
        r.error = "Cannot connect to " + host;
        return;
    }
    request.h = WinHttpOpenRequest(connection.h, L"GET", wide(path).c_str(), nullptr, nullptr, nullptr,
                                   secure ? WINHTTP_FLAG_SECURE : 0);
    if (!request.h) {
        r.error = "WinHttpOpenRequest failed";
        return;
    }

    // Follow redirects also from http to https (the old BBC feeds do that)
    DWORD policy = 2;
    WinHttpSetOption(request.h, 88, &policy, sizeof policy);

    if (!WinHttpSendRequest(request.h, nullptr, 0, nullptr, 0, 0, 0) || !WinHttpReceiveResponse(request.h, nullptr)) {
        r.error = "No answer from " + host;
        return;
    }

    DWORD status = 0, size = sizeof status;
    WinHttpQueryHeaders(request.h, 19 + 0x20000000, nullptr, &status, &size, nullptr);  // STATUS_CODE | FLAG_NUMBER
    if (status != 200) {
        r.error = "HTTP " + std::to_string(status);
        return;
    }

    std::string body;
    char chunk[16384];
    DWORD read = 0;
    while (WinHttpReadData(request.h, chunk, sizeof chunk, &read) && read > 0) {
        if (body.size() + read > maxBytes) {
            r.error = "Answer is bigger than " + std::to_string(maxBytes / 1024) + " KB";
            return;
        }
        body.append(chunk, read);
    }
    r.body = std::move(body);
    r.ok = true;
}

}  // namespace

namespace Fetch {

void get(const std::string& url, size_t maxBytes, Callback callback) {
    if (maxBytes == 0) maxBytes = 4 * 1024 * 1024;
    auto result = std::make_shared<Result>();
    jobs().push_back({result, std::move(callback)});
    try {
        std::thread([url, maxBytes, result] {
            try {
                httpGet(url, maxBytes, *result);
            } catch (const std::exception& e) {
                result->error = e.what();
            }
            result->done = true;
        }).detach();
    } catch (const std::exception& e) {  // the thread could not be started
        result->error = e.what();
        result->done = true;
    }
}

void update() {
    // newest first, as the Lua does; a callback may start another request (appended after i)
    for (size_t i = jobs().size(); i-- > 0;) {
        if (!jobs()[i].result->done) continue;
        const Job job = std::move(jobs()[i]);
        jobs().erase(jobs().begin() + i);
        try {
            if (job.callback) job.callback(job.result->ok, job.result->body, job.result->error);
        } catch (const std::exception& e) {
            SDL_Log("fetch callback: %s", e.what());
        }
    }
}

}  // namespace Fetch

namespace Http {

std::string encode(const std::string& s) {
    static const char hex[] = "0123456789ABCDEF";
    std::string out;
    for (const char c : s) {
        const unsigned char u = static_cast<unsigned char>(c);
        if ((u >= 'a' && u <= 'z') || (u >= 'A' && u <= 'Z') || (u >= '0' && u <= '9') || c == '-' || c == '_' ||
            c == '.' || c == '~') {
            out += c;
        } else {
            out += '%';
            out += hex[u >> 4];
            out += hex[u & 15];
        }
    }
    return out;
}

}  // namespace Http
