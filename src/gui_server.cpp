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

#include "jpeg.hpp"
#include "png.hpp"

namespace {

const char* kIndexHtml = R"HTML(<!DOCTYPE html>
<html lang="ru"><head><meta charset="utf-8">
<meta name="viewport" content="width=device-width, initial-scale=1">
<title>RnGlitch</title>
<style>
:root{--bg:#0b0b10;--panel:#14141c;--line:#2a2a3a;--txt:#c8ffd4;--mag:#ff2e88;--cyn:#2ee6ff;--dim:#7a8a80}
*{box-sizing:border-box}
body{margin:0;background:var(--bg);color:var(--txt);font:14px/1.45 ui-monospace,Menlo,Consolas,monospace}
header{padding:14px 18px;border-bottom:1px solid var(--line)}
h1{margin:0;font-size:22px;letter-spacing:3px;text-shadow:2px 0 var(--mag),-2px 0 var(--cyn)}
.sub{color:var(--dim);font-size:12px;margin-top:4px}
main{display:grid;grid-template-columns:320px 1fr;gap:16px;padding:16px 18px;align-items:start}
@media(max-width:900px){main{grid-template-columns:1fr}}
.panel{background:var(--panel);border:1px solid var(--line);border-radius:10px;padding:14px 16px}
.ctrl{margin:0 0 14px}
.ctrl label{display:flex;justify-content:space-between;color:var(--dim);font-size:12px;text-transform:uppercase;letter-spacing:1px}
.ctrl label b{color:var(--txt)}
input[type=range]{width:100%;accent-color:var(--mag)}
.btns{display:flex;gap:10px;margin:14px 0}
button{flex:1;padding:12px;border:1px solid var(--line);border-radius:8px;background:#1c1c28;color:var(--txt);
 font:inherit;font-weight:bold;cursor:pointer;letter-spacing:1px}
button:active{transform:translateY(1px)}
#burstBtn{border-color:var(--mag);color:#ffb3d1}
#freezeBtn{border-color:var(--cyn);color:#b3f2ff}
#chewBtn{border-color:#ffb347;color:#ffd9a8}
#demoBtn{border-color:var(--cyn);color:#b3f2ff}
#demoBtn.on{background:var(--cyn);color:#06202a}
input[type=range]:disabled{opacity:.35}
.onoff{display:flex;justify-content:space-between;align-items:center;margin-bottom:14px}
.onoff input{width:20px;height:20px;accent-color:var(--mag)}
#previewWrap{padding:8px}
#preview{width:100%;max-height:62vh;object-fit:contain;background:#000;border-radius:6px;display:block}
.chips{display:flex;flex-wrap:wrap;gap:8px;margin-top:10px}
.chip{border:1px solid var(--line);border-radius:999px;padding:4px 12px;font-size:12px;color:var(--dim)}
.chip b{color:var(--txt)}
.hint{color:var(--dim);font-size:12px;margin-top:12px}
kbd{border:1px solid var(--line);border-radius:4px;padding:0 5px;color:var(--cyn)}
</style></head><body>
<header><h1>RnGlitch</h1>
<div class="sub">near-live glitch machine &middot; чёрное &times; центр &middot; v4l2loopback для звонков &middot; DEMO для настройки без камеры</div></header>
<main>
<section class="panel">
  <div class="onoff"><span>ЭФФЕКТЫ ВКЛЮЧЕНЫ</span><input type="checkbox" id="enabled"></div>
  <div class="onoff"><span>NEAR-LIVE (без задержки)</span><input type="checkbox" id="nearLive"></div>
  <div id="sliders"></div>
  <div class="btns">
    <button id="burstBtn">BURST</button>
    <button id="freezeBtn">FREEZE</button>
    <button id="chewBtn">CHEW</button>
    <button id="demoBtn">DEMO: OFF</button>
  </div>
  <div class="hint"><b>DEMO</b> — синтетическая сцена вместо камеры: настройте эффекты и
  «рваное» движение здесь, затем выключите DEMO, чтобы вернуться к камере тем же пресетом.<br>
  <b>NEAR-LIVE</b> — задержка ~0.1 сек: картинка почти в реальном времени, а движение
  ломается чередованием замедления и ускорения (slow &rarr; fast с ре-синхронизацией к живому краю).
  Иногда видео ещё и «зажёвывает»: откатывается на пару старых кадров и показывает их 2–3 раза.
  Кнопка CHEW запускает то же самое вручную.
  Выключите NEAR-LIVE — заработает старый буфер на <b>bufferSeconds</b> секунд с прыжками по записи.</div>
</section>
<section class="panel" id="previewWrap">
  <img id="preview" alt="preview" src="/stream.mjpg">
  <div class="chips">
    <span class="chip">in <b id="stIn">0</b></span>
    <span class="chip">out <b id="stOut">0</b></span>
    <span class="chip">fps <b id="stFps">0</b></span>
    <span class="chip">buffered <b id="stBuf">0</b> f</span>
    <span class="chip">latency <b id="stLat">0</b> ms</span>
    <span class="chip">speed <b id="stSpeed">1.00x</b></span>
    <span class="chip">source <b id="stSrc">live</b></span>
    <span class="chip">burst <b id="stBurst">0.00</b></span>
    <span class="chip">uptime <b id="stUp">0</b>s</span>
  </div>
  <div class="hint">Превью — realtime MJPEG-стрим с сервера (каждый обработанный кадр, как на виртуальной камере). В звонке собеседник видит тот же обработанный поток.</div>
</section>
</main>
<script>
const DEFS=[
 ["intensity","Сила глитча (master)",0,2,0.05],
 ["pixelate","Пикселизация (блок px, 0=выкл)",0,32,1],
 ["tear","Разрывы полос",0,1,0.05],
 ["rgbSplit","RGB-сплит (px)",0,24,1],
 ["noise","Шум (по чёрному в центре)",0,1,0.05],
 ["blackBoost","Упор по чёрным пикселям (^)",0,5,0.1],
 ["centerFocus","Фокус на центр кадра",0,3,0.1],
 ["jerkiness","Рывки/замедления (время)",0,1,0.05],
 ["bufferSeconds","Буфер, сек (при выкл. NEAR-LIVE)",0,6,0.1]
];
const sliders=document.getElementById('sliders'), inputs={};
for(const [key,label,min,max,step] of DEFS){
  const d=document.createElement('div');d.className='ctrl';
  d.innerHTML='<label><span>'+label+'</span><b id="v_'+key+'"></b></label>'+
    '<input type="range" id="in_'+key+'" min="'+min+'" max="'+max+'" step="'+step+'">';
  sliders.appendChild(d); inputs[key]=d.querySelector('input');
}
let timer=null;
const nearLiveEl=document.getElementById('nearLive');
function collect(){const o={enabled:document.getElementById('enabled').checked,
  nearLive:nearLiveEl.checked};
  for(const k in inputs)o[k]=parseFloat(inputs[k].value);return o;}
function syncNearLive(){inputs.bufferSeconds.disabled=nearLiveEl.checked;}
function send(){fetch('/api/params',{method:'POST',headers:{'Content-Type':'application/json'},
  body:JSON.stringify(collect())}).catch(()=>{});}
function labels(){for(const k in inputs)document.getElementById('v_'+k).textContent=inputs[k].value;}
for(const k in inputs)inputs[k].addEventListener('input',()=>{labels();
  clearTimeout(timer);timer=setTimeout(send,120);});
document.getElementById('enabled').addEventListener('change',send);
nearLiveEl.addEventListener('change',()=>{syncNearLive();send();});
async function load(){try{const p=await(await fetch('/api/params')).json();
  document.getElementById('enabled').checked=!!p.enabled;
  if(p.nearLive!==undefined)nearLiveEl.checked=!!p.nearLive;
  for(const k in inputs)if(p[k]!==undefined)inputs[k].value=p[k];labels();syncNearLive();}catch(e){}}
async function action(a){await fetch('/api/action',{method:'POST',
  headers:{'Content-Type':'application/json'},body:JSON.stringify({action:a})}).catch(()=>{});}
document.getElementById('burstBtn').onclick=()=>action('burst');
document.getElementById('freezeBtn').onclick=()=>action('freeze');
document.getElementById('chewBtn').onclick=()=>action('chew');
document.getElementById('demoBtn').onclick=async()=>{
  await action('toggle_demo');
  setTimeout(async()=>{try{const s=await(await fetch('/api/stats')).json();paintStats(s);}catch(e){}},250);
};
// Превью — настоящий MJPEG-стрим: браузер сам обновляет <img> по мере
// прихода кадров (см. src="/stream.mjpg"), JS-поллинг больше не нужен.
function paintStats(s){
  stIn.textContent=s.framesIn;stOut.textContent=s.framesOut;
  stFps.textContent=s.fpsOut.toFixed(1);stBuf.textContent=Math.round(s.buffered);
  stLat.textContent=Math.round(s.latencyMs);
  stSpeed.textContent=(s.speed||1).toFixed(2)+'x'+(s.chewing?' chew':'');
  stSrc.textContent=s.demoMode?'demo':(s.demoRequested?'live?':'live');
  const db=document.getElementById('demoBtn');
  db.textContent=s.demoRequested?'DEMO: ON':'DEMO: OFF';
  db.classList.toggle('on',!!s.demoRequested);
  stBurst.textContent=s.burst.toFixed(2);stUp.textContent=s.uptimeSec;}
setInterval(async()=>{try{const s=await(await fetch('/api/stats')).json();paintStats(s);}catch(e){}},500);
load();
</script></body></html>
)HTML";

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
                  "\"demoMode\":%s,\"demoRequested\":%s}",
                  (long long)s.framesIn, (long long)s.framesOut, s.fpsOut, s.buffered, s.burst,
                  s.speed, s.latencyMs, (long long)s.uptimeSec, s.started ? "true" : "false",
                  s.nearLive ? "true" : "false", s.chewing ? "true" : "false",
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
        sendResponse(fd, "200 OK", "text/html; charset=utf-8", kIndexHtml);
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
