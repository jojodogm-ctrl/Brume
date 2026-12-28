#include "metrics.h"

#include <winsock2.h>
#include <windows.h>
#include <charconv>
#include <stdexcept>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace brume::test {
namespace {

std::string response(std::string_view request) {
    if (request.starts_with("GET /deferred.js ")) {
        Sleep(1400);
        return "HTTP/1.1 200 OK\r\nContent-Type: text/javascript\r\nConnection: close\r\nContent-Length: 0\r\n\r\n";
    }
    if (request.starts_with("GET /badge.svg ")) {
        std::string body = R"(<svg xmlns="http://www.w3.org/2000/svg" width="56" height="22"><rect width="56" height="22" fill="green"/></svg>)";
        return "HTTP/1.1 200 OK\r\nContent-Type: image/svg+xml\r\nConnection: close\r\nContent-Length: " +
               std::to_string(body.size()) + "\r\n\r\n" + body;
    }
    if (request.starts_with("GET /files/")) {
        std::string name = request.starts_with("GET /files/slow ") ? "Archive.txt" : "Notes de voyage.txt";
        if (request.starts_with("GET /files/guide ")) name = "Guide des refuges et des sentiers des Alpes.txt";
        if (request.starts_with("GET /files/installer ")) name = "Setup.MSI";
        if (request.starts_with("GET /files/program ")) name = "Setup.EXE";
        if (request.starts_with("GET /files/archive ")) name = "Archive.zip";
        std::string body(12500,'a');
        return "HTTP/1.1 200 OK\r\nContent-Type: text/plain\r\nContent-Disposition: attachment; filename=\"" +
               name + "\"\r\nCache-Control: no-store\r\nConnection: close\r\nContent-Length: " +
               std::to_string(body.size()) + "\r\n\r\n" + body;
    }
    constexpr std::string_view route = "GET /page/";
    int number = 0;
    if (request.starts_with(route)) {
        auto [end, error] = std::from_chars(request.data() + route.size(), request.data() + request.size(), number);
        if (error == std::errc{} && end < request.data() + request.size() && *end == ' ') {
            auto name = "Page " + std::to_string(number);
            if (number==20 && request.find("brume_density=compact")==std::string_view::npos)
                name = "Missing site preference";
            auto next = "/page/" + std::to_string(number + 1LL);
            auto body = "<!doctype html><meta charset=utf-8><title>" + name + "</title>"
                "<style>body{min-height:3200px;max-width:48rem;margin:10vh auto;font:18px/1.6 system-ui}</style>"
                "<main><h1>" + name + "</h1><p>A local test page for browser navigation.</p>"
                "<label>Notes <input id=field></label>"
                "<nav><a id=next href='" + next + "'>Next</a> "
                "<a id=popup target=_blank href='" + next + "'>Open in new tab</a></nav></main>";
            if (number==12)
                body += "<a href='/files/guide' style='position:fixed;left:0;top:0;width:80px;height:60px'>Guide</a>";
            if (number==21)
                body += "<form><input autocomplete=username><input type=password autocomplete=current-password></form>";
            if (number==67) body += "<script defer src='/deferred.js'></script>";
            if (number==71) Sleep(700);
            if (number==171)
                body = "<!doctype html><title>Page 171</title><body><script>setTimeout(()=>{"
                       "document.body.style.background='#335566';document.body.textContent='Ready'},700)</script>";
            std::string preference = number==19 ?
                "Set-Cookie: brume_density=compact; Max-Age=3600; HttpOnly; SameSite=Lax; Path=/\r\n" : "";
            return "HTTP/1.1 200 OK\r\n" + preference + "Content-Type: text/html; charset=utf-8\r\n"
                "Cache-Control: no-store\r\nConnection: close\r\nContent-Length: "
                + std::to_string(body.size()) + "\r\n\r\n" + body;
        }
    }
    return "HTTP/1.1 204 No Content\r\nConnection: close\r\n\r\n";
}

bool readRequest(SOCKET client, std::string& request) {
    char buffer[2048];
    int count = recv(client, buffer, sizeof(buffer), 0);
    if (count <= 0) return false;
    request.append(buffer, count);
    if (request.size() > 16384) return false;
    if (request.find("\r\n\r\n") == std::string::npos) return true;
    auto answer = response(request);
    for (std::size_t offset = 0; offset < answer.size();) {
        int size = static_cast<int>(answer.size()-offset);
        if (request.starts_with("GET /files/slow ") || request.starts_with("GET /files/installer ") ||
            request.starts_with("GET /files/program ") || request.starts_with("GET /files/archive ")) {
            if (!offset) size = 5200;
            else Sleep(1200);
        }
        int sent = send(client,answer.data()+offset,size,0);
        if (sent <= 0) break;
        offset += sent;
    }
    return false;
}

void serve(std::stop_token stop, SOCKET listener) {
    struct Client {
        ULONGLONG deadline;
        std::string request;
    };
    std::unordered_map<SOCKET, Client> clients;
    while (!stop.stop_requested()) {
        fd_set readable{};
        FD_SET(listener, &readable);
        for (auto& [socket, _] : clients) FD_SET(socket, &readable);
        timeval timeout{0, 50000};
        if (select(0, &readable, nullptr, nullptr, &timeout) == SOCKET_ERROR) break;
        auto now = GetTickCount64();
        if (FD_ISSET(listener, &readable)) {
            SOCKET client = accept(listener, nullptr, nullptr);
            if (client != INVALID_SOCKET) {
                if (clients.size() < FD_SETSIZE - 1) clients.emplace(client, Client{now + 2000, {}});
                else closesocket(client);
            }
        }
        for (auto it = clients.begin(); it != clients.end();) {
            auto& [socket, client] = *it;
            if (now >= client.deadline || (FD_ISSET(socket, &readable) && !readRequest(socket, client.request))) {
                closesocket(socket);
                it = clients.erase(it);
            } else {
                ++it;
            }
        }
    }
    for (auto& [socket, _] : clients) closesocket(socket);
}

}

bool engineStopped() {
    return webProcesses().size()==1;
}

Memory measure(std::vector<ProcessSample>* details) {
    if (auto sample = memoryUsage(0,details)) return *sample;
    throw std::runtime_error("Memory counters unavailable");
}

TestSite::TestSite() {
    WSADATA data;
    if (WSAStartup(MAKEWORD(2, 2), &data) != 0) throw std::runtime_error("Winsock unavailable");
    listener = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    try {
        sockaddr_in local{};
        local.sin_family = AF_INET;
        local.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        auto address = reinterpret_cast<sockaddr*>(&local);
        int size = sizeof(local);
        u_long nonblocking = 1;
        if (listener == INVALID_SOCKET || bind(listener, address, size) || listen(listener, SOMAXCONN)
            || getsockname(listener, address, &size) || ioctlsocket(listener, FIONBIO, &nonblocking)) {
            throw std::runtime_error("Cannot listen on loopback");
        }
        port = ntohs(local.sin_port);
        worker = std::jthread(serve, listener);
    } catch (...) {
        if (listener != INVALID_SOCKET) closesocket(listener);
        WSACleanup();
        throw;
    }
}

TestSite::~TestSite() {
    worker.request_stop();
    worker.join();
    closesocket(listener);
    WSACleanup();
}

std::wstring TestSite::url(int n) const {
    return L"http://127.0.0.1:" + std::to_wstring(port) + L"/page/" + std::to_wstring(n);
}

}
