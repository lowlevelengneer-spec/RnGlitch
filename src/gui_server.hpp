#pragma once

#include <atomic>
#include <chrono>
#include <cstdint>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "params.hpp"
#include "pipeline.hpp"

// Tiny dependency-free HTTP server (POSIX sockets) serving the control GUI:
//   GET  /              -> embedded HTML/JS page
//   GET  /api/params    -> current Params as JSON
//   POST /api/params    -> partial JSON update, returns the new Params
//   POST /api/action    -> {"action":"burst"|"freeze"}
//   GET  /api/stats     -> pipeline counters
//   GET  /preview.png   -> latest processed frame (downscaled PNG)
//   GET  /healthz       -> "ok"
class GuiServer {
public:
    GuiServer(SharedParamsPtr params, Pipeline& pipeline, std::string addr);
    ~GuiServer();

    bool start();
    void stop();

private:
    void acceptLoop();
    void handleClient(int fd);
    void servePreviewPng(int fd);
    std::string statsJson();

    SharedParamsPtr params_;
    Pipeline& pipeline_;
    std::string addr_; // "127.0.0.1:8080"

    int listenFd_ = -1;
    std::atomic<bool> running_{false};
    std::thread acceptThread_;

    // Preview PNG cache: re-encode at most every 100 ms.
    std::mutex previewMutex_;
    std::vector<uint8_t> previewPng_;
    int64_t previewSeq_ = -2;
    std::chrono::steady_clock::time_point lastEncode_{};
};
