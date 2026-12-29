#include "gui_server.hpp"

#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <thread>

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <unistd.h>

#include "gui_page.hpp"
#include "jpeg.hpp"
#include "png.hpp"

namespace {



bool sendAllBytes(int fd, const uint8_t* data, size_t len) {
    size_t sent = 0;
    while (sent < len) {
        ssize_t n = ::send(fd, data + sent, len - sent, 0);
        if (n < 0) {
            if (errno == EINTR) continue;
            return false;
        }
        if (n == 0) return false;
        sent += size_t(n);
    }
    return true;
}

bool sendAll(int fd, const std::string& data) {
    return sendAllBytes(fd, reinterpret_cast<const uint8_t*>(data.data()), data.size());
}

void sendResponse(int fd, const char* status, const char* contentType, const std::string& body) {
    char hdr[512];
    int n = std::snprintf(hdr, sizeof(hdr),
                          "HTTP/1.1 %s\r\nContent-Type: %s\r\nContent-Length: %zu\r\n"
                          "Cache-Control: no-store\r\nConnection: close\r\n\r\n",
                          status, contentType, body.size());
    sendAll(fd, std::string(hdr, size_t(n)));
    if (!body.empty()) sendAll(fd, body);
}

bool parseAddr(const std::string& addr, std::string& host, int& port) {
    size_t colon = addr.rfind(':');
    if (colon == std::string::npos) return false;
    host = addr.substr(0, colon);
    if (host.empty()) host = "0.0.0.0";
    port = std::atoi(addr.c_str() + colon + 1);
    return port > 0 && port < 65536;
}

} // namespace

GuiServer::GuiServer(SharedParamsPtr params, Pipeline& pipeline, std::string addr)
    : params_(std::move(params)), pipeline_(pipeline), addr_(std::move(addr)) {}

GuiServer::~GuiServer() { stop(); }

bool GuiServer::start() {
    std::string host;
    int port = 0;
    if (!parseAddr(addr_, host, port)) return false;
    int fd = ::socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) return false;
    int one = 1;
    ::setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
    sockaddr_in sin{};
    sin.sin_family = AF_INET;
    sin.sin_port = htons(uint16_t(port));
    if (host == "0.0.0.0") {
        sin.sin_addr.s_addr = INADDR_ANY;
    } else if (::inet_pton(AF_INET, host.c_str(), &sin.sin_addr) != 1) {
        ::close(fd);
        return false;
    }
    if (::bind(fd, reinterpret_cast<sockaddr*>(&sin), sizeof(sin)) != 0 ||
        ::listen(fd, 16) != 0) {
        ::close(fd);
        return false;
    }
    listenFd_ = fd;
    running_ = true;
    acceptThread_ = std::thread(&GuiServer::acceptLoop, this);
    return true;
}

void GuiServer::stop() {
    running_ = false;
    if (listenFd_ >= 0) {
        ::shutdown(listenFd_, SHUT_RDWR);
        ::close(listenFd_);
        listenFd_ = -1;
    }
    if (acceptThread_.joinable()) acceptThread_.join();
}

void GuiServer::acceptLoop() {
    while (running_.load()) {
        sockaddr_in client{};
        socklen_t len = sizeof(client);
        int fd = ::accept(listenFd_, reinterpret_cast<sockaddr*>(&client), &len);
        if (fd < 0) {
            if (errno == EINTR && running_.load()) continue;
            break;
        }
        std::thread([this, fd]() { handleClient(fd); }).detach();
    }
}

std::string GuiServer::statsJson() {
    PipelineStats s = pipeline_.stats();
    char buf[1024];
    std::snprintf(buf, sizeof(buf),
                  "{\"framesIn\":%lld,\"framesOut\":%lld,\"fpsOut\":%.3g,\"buffered\":%.3g,"
                  "\"burst\":%.3g,\"speed\":%.3g,\"latencyMs\":%.3g,"
                  "\"uptimeSec\":%lld,\"started\":%s,\"nearLive\":%s,\"chewing\":%s,"
                  "\"chews\":%lld,\"fpsTarget\":%d,"
                  "\"audioOn\":%s,\"audioAvailable\":%s,\"audioLevel\":%.3g,\"audioBeat\":%.3g,"
                  "\"bpm\":%.3g,\"demoMode\":%s,\"demoRequested\":%s}",
                  (long long)s.framesIn, (long long)s.framesOut, s.fpsOut, s.buffered, s.burst,
                  s.speed, s.latencyMs, (long long)s.uptimeSec, s.started ? "true" : "false",
                  s.nearLive ? "true" : "false", s.chewing ? "true" : "false",
                  (long long)s.chews, s.fpsTarget,
                  s.audioOn ? "true" : "false", s.audioAvailable ? "true" : "false",
                  s.audioLevel, s.audioBeat, s.bpm,
                  s.demo ? "true" : "false", s.demoRequested ? "true" : "false");
    return std::string(buf);
}

void GuiServer::servePreviewPng(int fd) {
    Frame f;
    if (!pipeline_.latestPreviewFrame(f)) {
        sendResponse(fd, "503 Service Unavailable", "text/plain", "no frame yet\n");
        return;
    }
    const int64_t seq = pipeline_.previewSeq();
    {
        std::lock_guard<std::mutex> lk(previewMutex_);
        auto now = std::chrono::steady_clock::now();
        bool stale = std::chrono::duration_cast<std::chrono::milliseconds>(now - lastEncode_).count() >= 100;
        if (!previewPng_.empty() && (seq == previewSeq_ || !stale)) {
            std::string body(previewPng_.begin(), previewPng_.end());
            sendResponse(fd, "200 OK", "image/png", body);
            return;
        }
        // Downscale wide frames for a snappy preview.
        Frame small = f;
        if (f.w > 720) {
            int nw = 720;
            int nh = std::max(1, int(int64_t(f.h) * nw / f.w));
            small = resizeNearest(f, nw, nh);
        }
        auto png = encodePngRGB(small);
        previewPng_ = png;
        previewSeq_ = seq;
        lastEncode_ = now;
        std::string body(previewPng_.begin(), previewPng_.end());
        sendResponse(fd, "200 OK", "image/png", body);
    }
}

bool GuiServer::getPreviewJpeg(std::vector<uint8_t>& out, int64_t& seqOut) {
    std::lock_guard<std::mutex> lk(previewMutex_);
    const int64_t seq = pipeline_.previewSeq();
    if (seq < 0) return false;
    if (previewJpeg_.empty() || seq != previewJpegSeq_) {
        Frame f;
        if (!pipeline_.latestPreviewFrame(f)) return false;
        Frame small = f;
        if (f.w > 640) {
            int nw = 640;
            int nh = std::max(1, int(int64_t(f.h) * nw / f.w));
            small = resizeNearest(f, nw, nh);
        }
        previewJpeg_ = encodeJpegRGB(small, 75);
        previewJpegSeq_ = seq;
    }
    out = previewJpeg_;
    seqOut = previewJpegSeq_;
    return true;
}

void GuiServer::serveStream(int fd) {
    const std::string header =
        "HTTP/1.1 200 OK\r\n"
        "Content-Type: multipart/x-mixed-replace; boundary=frame\r\n"
        "Cache-Control: no-store, no-cache\r\n"
        "Pragma: no-cache\r\n"
        "Connection: close\r\n\r\n";
    if (!sendAll(fd, header)) return;
    int64_t lastSent = -1;
    std::vector<uint8_t> jpeg;
    while (running_.load()) {
        const int64_t seq = pipeline_.previewSeq();
        if (seq >= 0 && seq != lastSent) {
            int64_t encodedSeq = -1;
            if (getPreviewJpeg(jpeg, encodedSeq)) {
                std::string partHdr = "--frame\r\nContent-Type: image/jpeg\r\nContent-Length: " +
                                      std::to_string(jpeg.size()) + "\r\n\r\n";
                if (!sendAll(fd, partHdr)) break;
                if (!sendAllBytes(fd, jpeg.data(), jpeg.size())) break;
                lastSent = encodedSeq;
                continue;
            }
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
}

void GuiServer::handleClient(int fd) {
    struct timeval tv{};
    tv.tv_sec = 5;
    ::setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    ::setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));

    std::string req;
    char buf[4096];
    size_t headerEnd = std::string::npos;
    size_t contentLength = 0;
    while (headerEnd == std::string::npos) {
        ssize_t n = ::recv(fd, buf, sizeof(buf), 0);
        if (n <= 0) {
            ::close(fd);
            return;
        }
        req.append(buf, size_t(n));
        headerEnd = req.find("\r\n\r\n");
        if (headerEnd == std::string::npos && req.size() > 16384) {
            ::close(fd);
            return;
        }
    }
    // Parse request line + Content-Length.
    size_t lineEnd = req.find("\r\n");
    std::string firstLine = req.substr(0, lineEnd);
    std::string method, rawPath;
    {
        size_t sp1 = firstLine.find(' ');
        size_t sp2 = firstLine.rfind(' ');
        if (sp1 != std::string::npos && sp2 != std::string::npos && sp2 > sp1) {
            method = firstLine.substr(0, sp1);
            rawPath = firstLine.substr(sp1 + 1, sp2 - sp1 - 1);
        }
    }
    {
        size_t cl = req.find("Content-Length:");
        if (cl != std::string::npos) contentLength = size_t(std::atol(req.c_str() + cl + 15));
    }
    std::string body = req.substr(headerEnd + 4);
    while (body.size() < contentLength) {
        ssize_t n = ::recv(fd, buf, sizeof(buf), 0);
        if (n <= 0) break;
        body.append(buf, size_t(n));
    }

    std::string path = rawPath.substr(0, rawPath.find('?'));

    if (method == "GET" && (path == "/" || path == "/index.html")) {
        sendResponse(fd, "200 OK", "text/html; charset=utf-8", kGuiIndexHtml);
    } else if (method == "GET" && path == "/healthz") {
        sendResponse(fd, "200 OK", "text/plain", "ok\n");
    } else if (method == "GET" && path == "/api/params") {
        sendResponse(fd, "200 OK", "application/json", params_->json());
    } else if (method == "POST" && path == "/api/params") {
        params_->applyJson(body);
        sendResponse(fd, "200 OK", "application/json", params_->json());
    } else if (method == "POST" && path == "/api/action") {
        if (body.find("burst") != std::string::npos) pipeline_.triggerBurst();
        else if (body.find("chew") != std::string::npos) pipeline_.triggerChew();
        else if (body.find("freeze") != std::string::npos) pipeline_.triggerFreeze();
        else if (body.find("toggle_demo") != std::string::npos)
            pipeline_.setDemoMode(!pipeline_.demoMode());
        else if (body.find("demo_on") != std::string::npos) pipeline_.setDemoMode(true);
        else if (body.find("demo_off") != std::string::npos) pipeline_.setDemoMode(false);
        else if (body.find("toggle_audio") != std::string::npos)
            pipeline_.setAudioEnabled(!pipeline_.audioEnabled(), "monitor");
        else if (body.find("audio_on") != std::string::npos)
            pipeline_.setAudioEnabled(true, "monitor");
        else if (body.find("audio_off") != std::string::npos)
            pipeline_.setAudioEnabled(false, "monitor");
        sendResponse(fd, "200 OK", "application/json", "{\"ok\":true}");
    } else if (method == "GET" && path == "/api/stats") {
        sendResponse(fd, "200 OK", "application/json", statsJson());
    } else if (method == "GET" && path == "/stream.mjpg") {
        serveStream(fd);
    } else if (method == "GET" && path == "/preview.png") {
        servePreviewPng(fd);
    } else {
        sendResponse(fd, "404 Not Found", "application/json", "{\"error\":\"not found\"}");
    }
    ::close(fd);
}
