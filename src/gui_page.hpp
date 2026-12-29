#pragma once

// The whole web GUI in one inline page (no external assets: the binary
// stays self-contained). Served at GET / by GuiServer. The preview is a
// native MJPEG stream (<img src="/stream.mjpg">); only stats/params use
// fetch polling.
inline const char* kGuiIndexHtml = R"HTML(<!DOCTYPE html>
<html lang="ru"><head><meta charset="utf-8">
<meta name="viewport" content="width=device-width, initial-scale=1">
<title>RnGlitch — панель управления</title>
<style>
:root{
  --bg:#08080d; --panel:#12121b; --panel2:#171724; --line:#26263a; --line2:#33334d;
  --txt:#e8f4ec; --dim:#8b93a7; --mag:#ff2e88; --cyn:#2ee6ff; --amb:#ffb347; --grn:#3dff7a; --red:#ff4d5e;
}
*{box-sizing:border-box}
html,body{margin:0;padding:0}
body{
  background:
    radial-gradient(900px 420px at 15% -10%, rgba(255,46,136,.14), transparent 60%),
    radial-gradient(900px 420px at 90% -10%, rgba(46,230,255,.10), transparent 60%),
    var(--bg);
  color:var(--txt);
  font:14px/1.5 system-ui,-apple-system,"Segoe UI",Roboto,sans-serif;
}
button{font:inherit}
button:focus-visible,input:focus-visible,summary:focus-visible{outline:2px solid var(--cyn);outline-offset:2px}
.wrap{max-width:1440px;margin:0 auto;padding:18px 20px 40px}

/* ---------- header ---------- */
header{display:flex;flex-wrap:wrap;gap:12px;align-items:center;justify-content:space-between;margin-bottom:16px}
.logo h1{
  margin:0;font-size:30px;font-weight:900;letter-spacing:4px;line-height:1;
  text-shadow:2px 0 var(--mag),-2px 0 var(--cyn);
}
.logo .sub{color:var(--dim);font-size:12.5px;margin-top:6px}
.pills{display:flex;gap:8px;flex-wrap:wrap}
.pill{
  display:inline-flex;align-items:center;gap:8px;
  border:1px solid var(--line);background:rgba(18,18,27,.85);border-radius:999px;
  padding:6px 14px;font-size:12.5px;color:var(--dim);
}
.pill .dot{width:9px;height:9px;border-radius:50%;background:var(--dim);flex:none}
.pill.ok{color:#b9f5cd}.pill.ok .dot{background:var(--grn);box-shadow:0 0 8px var(--grn);animation:pulse 1.6s infinite}
.pill.bad{color:#ffc2c8}.pill.bad .dot{background:var(--red);box-shadow:0 0 8px var(--red)}
@keyframes pulse{0%,100%{opacity:1}50%{opacity:.35}}

/* ---------- layout ---------- */
main{display:flex;gap:18px;align-items:flex-start}
.left{width:372px;flex:none;display:flex;flex-direction:column;gap:18px}
.right{flex:1;min-width:0;display:flex;flex-direction:column;gap:18px}
.panel{
  background:linear-gradient(180deg,var(--panel2),var(--panel));
  border:1px solid var(--line);border-radius:16px;padding:18px 20px;
  box-shadow:0 12px 32px rgba(0,0,0,.45);
}
.ptitle{
  display:flex;align-items:center;gap:10px;margin:20px 0 12px;
  color:var(--dim);font-size:11.5px;font-weight:700;letter-spacing:1.6px;text-transform:uppercase;
}
.ptitle:first-child{margin-top:0}
.ptitle::after{content:"";flex:1;height:1px;background:var(--line)}
@media(max-width:980px){
  main{flex-direction:column}
  .left{width:100%}
  .right{width:100%;order:-1}
}

/* ---------- switches & segmented mode ---------- */
.swrow{display:flex;align-items:center;justify-content:space-between;gap:12px;padding:4px 0}
.swrow .lbl{font-weight:600}
.swrow .lbl small{display:block;color:var(--dim);font-weight:400;font-size:12px}
input.switch{
  appearance:none;-webkit-appearance:none;width:48px;height:26px;flex:none;margin:0;
  border-radius:999px;background:#23233a;border:1px solid var(--line2);cursor:pointer;
  position:relative;transition:background .18s,border-color .18s;
}
input.switch::after{
  content:"";position:absolute;top:2px;left:2px;width:20px;height:20px;border-radius:50%;
  background:#cdd5e4;transition:transform .18s,background .18s;
}
input.switch:checked{background:linear-gradient(90deg,#b3125a,var(--mag));border-color:var(--mag)}
input.switch:checked::after{transform:translateX(22px);background:#fff}
.seg{display:flex;background:#0d0d16;border:1px solid var(--line);border-radius:12px;padding:4px;gap:4px;margin-top:12px}
.seg button{
  flex:1;padding:9px 6px;border:0;border-radius:9px;background:transparent;color:var(--dim);
  font-weight:700;font-size:13px;letter-spacing:.4px;cursor:pointer;transition:all .15s;
}
.seg button.active{background:linear-gradient(135deg,#b3125a,var(--mag));color:#fff;box-shadow:0 4px 14px rgba(255,46,136,.35)}
.seg button:not(.active):hover{color:var(--txt);background:#1a1a2b}
.modehint{color:var(--dim);font-size:12.5px;margin-top:10px;min-height:36px}

/* ---------- presets ---------- */
.presets{display:grid;grid-template-columns:1fr 1fr;gap:8px}
.preset{
  padding:10px 8px;border-radius:11px;border:1px solid var(--line);background:#10101a;color:var(--txt);
  cursor:pointer;font-weight:600;font-size:13px;transition:all .15s;text-align:center;
}
.preset:hover{border-color:var(--line2);background:#171728}
.preset.active{border-color:var(--mag);background:rgba(255,46,136,.14);color:#ffd7ea;box-shadow:0 0 0 1px var(--mag) inset}
.preset small{display:block;color:var(--dim);font-weight:400;font-size:11px;margin-top:2px}
.resetbtn{
  width:100%;margin-top:8px;padding:8px;border-radius:11px;background:transparent;
  border:1px dashed var(--line2);color:var(--dim);cursor:pointer;font-size:12.5px;transition:all .15s;
}
.resetbtn:hover{color:var(--cyn);border-color:var(--cyn)}

/* ---------- sliders ---------- */
.ctrl{margin:0 0 13px}
.ctrl label{display:flex;justify-content:space-between;align-items:center;gap:10px;color:var(--dim);font-size:12.5px;margin-bottom:5px}
.ctrl label .val{
  font-family:ui-monospace,Menlo,Consolas,monospace;font-size:12px;color:var(--cyn);
  background:#0a0a14;border:1px solid var(--line);border-radius:999px;padding:1px 10px;min-width:44px;text-align:center;
}
input[type=range]{
  -webkit-appearance:none;appearance:none;width:100%;height:6px;border-radius:999px;
  background:#26263a;cursor:pointer;margin:0;
}
input[type=range]::-webkit-slider-thumb{
  -webkit-appearance:none;width:19px;height:19px;border-radius:50%;
  background:#fff;border:2px solid var(--mag);box-shadow:0 0 10px rgba(255,46,136,.55);cursor:grab;
}
input[type=range]::-moz-range-thumb{width:15px;height:15px;border-radius:50%;background:#fff;border:2px solid var(--mag);cursor:grab}
input[type=range]::-moz-range-track{background:transparent}
input[type=range]:disabled{opacity:.3;cursor:not-allowed}
input[type=range]:disabled::-webkit-slider-thumb{border-color:var(--dim);box-shadow:none}
.groupnote{color:var(--dim);font-size:12px;margin:-4px 0 12px}

/* ---------- action buttons ---------- */
.btns{display:grid;grid-template-columns:1fr 1fr 1fr;gap:9px;margin-top:4px}
.abtn{
  padding:13px 4px;border-radius:12px;border:1px solid var(--line2);background:#1a1a2b;color:var(--txt);
  font-weight:800;font-size:13.5px;letter-spacing:1px;cursor:pointer;transition:all .13s;
  display:flex;flex-direction:column;align-items:center;gap:3px;
}
.abtn small{font-weight:400;font-size:10.5px;color:var(--dim);letter-spacing:0}
.abtn:hover{filter:brightness(1.3)}
.abtn:active{transform:translateY(2px)}
#burstBtn{border-color:var(--mag);color:#ffb3d1;box-shadow:0 0 14px rgba(255,46,136,.18) inset}
#freezeBtn{border-color:var(--cyn);color:#b3f2ff;box-shadow:0 0 14px rgba(46,230,255,.14) inset}
#chewBtn{border-color:var(--amb);color:#ffd9a8;box-shadow:0 0 14px rgba(255,179,71,.16) inset}
#demoBtn{
  width:100%;margin-top:9px;padding:13px;border-radius:12px;border:1px solid var(--cyn);
  background:transparent;color:#b3f2ff;font-weight:800;letter-spacing:1.5px;font-size:14px;cursor:pointer;transition:all .15s;
}
#demoBtn:hover{filter:brightness(1.25)}
#demoBtn.on{background:linear-gradient(135deg,#0e7d99,var(--cyn));color:#04222c;box-shadow:0 6px 20px rgba(46,230,255,.35)}
#audioBtn{
  width:100%;margin-top:9px;padding:13px;border-radius:12px;border:1px solid var(--amb);
  background:transparent;color:#ffd9a8;font-weight:800;letter-spacing:1px;font-size:13.5px;cursor:pointer;transition:all .15s;
}
#audioBtn:hover{filter:brightness(1.25)}
#audioBtn.on{background:linear-gradient(135deg,#b96a00,var(--amb));color:#2a1802;box-shadow:0 6px 20px rgba(255,179,71,.35)}
kbd{
  border:1px solid var(--line2);border-bottom-width:2px;border-radius:5px;padding:0 5px;
  color:var(--cyn);font:11px ui-monospace,monospace;background:#0d0d16;
}
details.howto{margin-top:16px;color:var(--dim);font-size:12.5px}
details.howto summary{cursor:pointer;color:var(--cyn);font-weight:600}
details.howto p{margin:8px 0 0}
details.howto b{color:var(--txt)}

/* ---------- preview ---------- */
.stage{position:relative;border-radius:12px;overflow:hidden;background:#000}
#preview{width:100%;max-height:64vh;object-fit:contain;display:block;background:#000}
#previewWrap:fullscreen{background:#000;display:flex;flex-direction:column}
#previewWrap:fullscreen .stage{flex:1;display:flex;align-items:center;justify-content:center}
#previewWrap:fullscreen #preview{max-height:100%;width:100%;height:100%}
.ov{
  position:absolute;display:flex;gap:8px;align-items:center;pointer-events:none;
  font-size:11.5px;font-weight:700;letter-spacing:1px;
}
.ov span{
  background:rgba(5,5,10,.72);border:1px solid rgba(255,255,255,.16);border-radius:999px;
  padding:4px 12px;backdrop-filter:blur(4px);
}
.ov.tl{top:12px;left:12px}.ov.tr{top:12px;right:12px}.ov.bl{bottom:12px;left:12px}
#ovMode{color:#b3f2ff}
#ovSrc{color:#ffd7ea}
#ovChew{color:#2a1802;background:linear-gradient(135deg,var(--amb),#ff8a3d);border-color:#ffe1b3;animation:pulse .5s infinite}
#ovChew[hidden]{display:none}
#fsBtn{
  position:absolute;bottom:12px;right:12px;width:38px;height:38px;border-radius:50%;
  border:1px solid rgba(255,255,255,.25);background:rgba(5,5,10,.7);color:#fff;font-size:17px;
  cursor:pointer;display:flex;align-items:center;justify-content:center;transition:all .15s;
}
#fsBtn:hover{background:rgba(40,40,70,.9)}

/* ---------- stat tiles ---------- */
.tiles{display:grid;grid-template-columns:repeat(auto-fit,minmax(118px,1fr));gap:10px}
.tile{
  background:#0d0d16;border:1px solid var(--line);border-radius:13px;padding:11px 14px;min-width:0;
}
.tile .k{color:var(--dim);font-size:10.5px;font-weight:700;letter-spacing:1.2px;text-transform:uppercase;white-space:nowrap;overflow:hidden;text-overflow:ellipsis}
.tile .v{font-size:20px;font-weight:800;margin-top:2px;font-variant-numeric:tabular-nums;white-space:nowrap}
.tile .v small{font-size:12px;color:var(--dim);font-weight:600}
.tile.warn{border-color:var(--amb)}
.tile.warn .v{color:var(--amb)}
.tile.fast .v{color:var(--cyn)}
.tile.bad{border-color:var(--red)}
.tile.bad .v{color:var(--red)}
.hint{color:var(--dim);font-size:12.5px}
.hint b{color:var(--txt)}

/* ---------- toast ---------- */
#toast{
  position:fixed;left:50%;bottom:24px;transform:translate(-50%,16px);opacity:0;pointer-events:none;
  background:#1b1b2e;border:1px solid var(--mag);color:#ffd7ea;border-radius:999px;padding:10px 22px;
  font-weight:600;font-size:13.5px;box-shadow:0 10px 30px rgba(0,0,0,.6);transition:all .22s;z-index:50;
  max-width:92vw;text-align:center;
}
#toast.show{opacity:1;transform:translate(-50%,0)}
</style></head><body>
<div class="wrap">
<header>
  <div class="logo">
    <h1>RnGlitch</h1>
    <div class="sub">near-live глитч-машина &middot; чёрное &times; центр &middot; виртуальная камера для звонков</div>
  </div>
  <div class="pills">
    <span class="pill ok" id="connPill"><span class="dot"></span><span id="connTxt">связь с сервером…</span></span>
    <span class="pill">клавиши: <kbd>B</kbd> burst &middot; <kbd>F</kbd> freeze &middot; <kbd>C</kbd> chew &middot; <kbd>D</kbd> demo</span>
  </div>
</header>

<main>
  <div class="left">
    <section class="panel">
      <div class="swrow">
        <span class="lbl">Эффекты включены<small>выкл = чистый сигнал без глитча</small></span>
        <input type="checkbox" class="switch" id="enabled">
      </div>

      <div class="ptitle">Режим движения</div>
      <div class="seg" role="group" aria-label="Режим движения">
        <button id="modeNear" type="button">NEAR-LIVE</button>
        <button id="modeBuf" type="button">БУФЕР</button>
      </div>
      <input type="checkbox" id="nearLive" hidden>
      <div class="modehint" id="modeHint"></div>

      <div class="ptitle">Пресеты</div>
      <div class="presets">
        <button class="preset" data-preset="clean" type="button">Чистый сигнал<small>без глитча и рывков</small></button>
        <button class="preset" data-preset="soft" type="button">Лёгкий глитч<small>деликатные артефакты</small></button>
        <button class="preset" data-preset="hard" type="button">Жёсткий<small>рваный и шумный</small></button>
        <button class="preset" data-preset="chewmax" type="button">Жеванина MAX<small>макс. амплитуда и частота</small></button>
      </div>
      <button class="resetbtn" id="resetBtn" type="button">⟲ Сбросить все настройки по умолчанию</button>

      <div class="ptitle">Глитч-эффекты</div>
      <div id="groupFx"></div>

      <div class="ptitle">Движение, зажёвывание и вывод</div>
      <div id="groupMotion"></div>
      <div class="groupnote" id="chewNote">Зажёвывание работает только в режиме NEAR-LIVE: видео откатывается на короткий старый отрезок и показывает его несколько раз подряд.</div>
      <div class="groupnote"><b style="color:var(--txt)">FPS</b> применяется сразу, но выше темпа источника картинку не ускорит: потолок задаёт камера/демо. <b style="color:var(--txt)">Битрейт</b> — для выходного энкодера (запись в файл / URL-стрим; для виртуальной камеры не используется), применяется при запуске процесса; браузер запоминает значение и подставит при следующем старте. <b style="color:var(--txt)">В аудио-режиме</b> (кнопка ЗВУК вкл и есть сигнал) случайные рывки по jerkiness отключены: видео дёргается только от звука, кнопки BURST/FREEZE/CHEW работают вручную.</div>

      <div class="ptitle">Разовые события</div>
      <div class="btns">
        <button class="abtn" id="burstBtn" type="button">BURST<small>всплеск рывков · <kbd>B</kbd></small></button>
        <button class="abtn" id="freezeBtn" type="button">FREEZE<small>стоп-кадр · <kbd>F</kbd></small></button>
        <button class="abtn" id="chewBtn" type="button">CHEW<small>зажевать сейчас · <kbd>C</kbd></small></button>
      </div>
      <button id="demoBtn" type="button">DEMO: ВЫКЛ</button>
      <button id="audioBtn" type="button">🔊 ЗВУК: ВЫКЛ (слушать вывод ПК)</button>

      <details class="howto">
        <summary>Как это работает</summary>
        <p><b>NEAR-LIVE</b> — задержка ~0.1 сек: картинка почти в реальном времени, а движение
        ломается чередованием замедления и ускорения (slow → fast с ре-синхронизацией к живому краю).
        Иногда видео «зажёвывает»: откатывается на пару старых кадров и показывает их несколько раз —
        размер отката задаёт <b>амплитуда</b>, а как часто это происходит — <b>частота</b> зажёвывания.</p>
        <p><b>БУФЕР</b> — старый режим: картинка отстаёт на заданные секунды, рывки и прыжки
        происходят внутри уже записанного буфера.</p>
        <p><b>DEMO</b> — синтетическая сцена вместо камеры: настройте эффекты и «рваное» движение
        здесь, затем выключите DEMO, чтобы вернуться к камере с тем же пресетом.</p>
        <p><b>ЗВУК</b> — RnGlitch слушает аудиовыход этого ПК (монитор PulseAudio/PipeWire). Сильные
        биты в музыке и резкие всплески громкости в драматичных сценах вызывают зажёвывание,
        burst-всплеск и редкие вертикальные разрывы; общая громкость усиливает глитч. Сила реакции —
        ползунок «Реакция на звук / биты». Если в системе нет аудиосервера, плитка покажет «нет сигнала»,
        а видео продолжит работать как обычно.</p>
      </details>
    </section>
  </div>

  <div class="right">
    <section class="panel" id="previewWrap">
      <div class="stage">
        <img id="preview" alt="preview" src="/stream.mjpg">
        <div class="ov tl"><span id="ovMode">NEAR-LIVE</span></div>
        <div class="ov tr"><span id="ovChew" hidden>⟲ ЗАЖЁВЫВАЕТ…</span></div>
        <div class="ov bl"><span id="ovSrc">LIVE</span></div>
        <button id="fsBtn" type="button" title="Во весь экран">⛶</button>
      </div>
    </section>

    <section class="panel">
      <div class="tiles">
        <div class="tile" id="tileFps"><div class="k">FPS out</div><div class="v" id="stFps">–</div></div>
        <div class="tile" id="tileLat"><div class="k">Задержка</div><div class="v" id="stLat">–</div></div>
        <div class="tile" id="tileSpeed"><div class="k">Скорость</div><div class="v" id="stSpeed">–</div></div>
        <div class="tile" id="tileChews"><div class="k">Зажёвано раз</div><div class="v" id="stChews">–</div></div>
        <div class="tile" id="tileAudio"><div class="k">Звук / BPM</div><div class="v" id="stAudio">–</div></div>
        <div class="tile" id="tileBuf"><div class="k">Буфер</div><div class="v" id="stBuf">–</div></div>
        <div class="tile" id="tileSrc"><div class="k">Источник</div><div class="v" id="stSrc">–</div></div>
        <div class="tile"><div class="k">Кадры in → out</div><div class="v" id="stFrames">–</div></div>
        <div class="tile" id="tileUp"><div class="k">Аптайм</div><div class="v" id="stUp">–</div></div>
      </div>
      <p class="hint" style="margin:14px 0 0">Превью выше — realtime MJPEG-стрим: каждый обработанный кадр уходит
      в браузер сразу, как на виртуальной камере. То, что вы видите здесь, собеседник видит в звонке.
      Плавные изменения слайдеров применяются мгновенно, сервер хранит последние настройки.</p>
    </section>
  </div>
</main>
</div>
<div id="toast" role="status"></div>

<script>
"use strict";
// key, label, min, max, step, group, decimals
const DEFS=[
 ["intensity","Сила глитча (master)",0,2,0.05,"groupFx",2],
 ["pixelate","Пикселизация (блок px, 0 = выкл)",0,32,1,"groupFx",0],
 ["tear","Разрывы полос",0,1,0.05,"groupFx",2],
 ["verticalTear","Вертикальные разрывы (редко)",0,1,0.05,"groupFx",2],
 ["rgbSplit","RGB-сплит (px)",0,24,1,"groupFx",0],
 ["noise","Шум (по чёрному в центре)",0,1,0.05,"groupFx",2],
 ["blackBoost","Упор по чёрным пикселям (степень)",0,5,0.1,"groupFx",1],
 ["centerFocus","Фокус на центр кадра",0,3,0.1,"groupFx",1],
 ["jerkiness","Рывки и замедления (плотность)",0,1,0.05,"groupMotion",2],
 ["chewAmplitude","Амплитуда зажёвывания (размер отката)",0,1,0.05,"groupMotion",2],
 ["chewFrequency","Частота зажёвывания (как часто)",0,1,0.05,"groupMotion",2],
 ["audioReactivity","Реакция на звук / биты музыки",0,1,0.05,"groupMotion",2],
 ["bufferSeconds","Буфер, сек (только в режиме БУФЕР)",0,6,0.1,"groupMotion",1],
 ["fps","FPS вывода (темп обработки)",5,60,1,"groupMotion",0],
 ["bitrateKbps","Битрейт вывода, кбит/с (0 = авто)",0,20000,100,"groupMotion",0]
];
const DEFAULTS={enabled:true,nearLive:true,intensity:0.7,pixelate:8,tear:0.7,rgbSplit:3,noise:0.4,
  blackBoost:2.5,centerFocus:1.2,jerkiness:0.6,chewAmplitude:0.5,chewFrequency:0.5,bufferSeconds:3,
  fps:30,bitrateKbps:0,verticalTear:0.5,audioReactivity:0.7};
const PRESETS={
  clean:{label:"Чистый сигнал",vals:{intensity:0,pixelate:0,tear:0,rgbSplit:0,noise:0,blackBoost:0,centerFocus:0,jerkiness:0,chewAmplitude:0.5,chewFrequency:0.5}},
  soft:{label:"Лёгкий глитч",vals:{intensity:0.35,pixelate:4,tear:0.25,rgbSplit:1,noise:0.15,blackBoost:2,centerFocus:1,jerkiness:0.3,chewAmplitude:0.35,chewFrequency:0.3}},
  hard:{label:"Жёсткий",vals:{intensity:1.2,pixelate:14,tear:0.9,rgbSplit:6,noise:0.7,blackBoost:3.5,centerFocus:1.8,jerkiness:0.85,chewAmplitude:0.7,chewFrequency:0.6}},
  chewmax:{label:"Жеванина MAX",vals:{intensity:0.7,pixelate:8,tear:0.5,rgbSplit:3,noise:0.4,blackBoost:2.5,centerFocus:1.2,jerkiness:0.9,chewAmplitude:1,chewFrequency:1}}
};
const $=id=>document.getElementById(id);
const inputs={}, decs={};
for(const [key,label,min,max,step,group,dec] of DEFS){
  decs[key]=dec;
  const d=document.createElement('div');d.className='ctrl';
  d.innerHTML='<label><span>'+label+'</span><span class="val" id="v_'+key+'">–</span></label>'+
    '<input type="range" id="in_'+key+'" min="'+min+'" max="'+max+'" step="'+step+'" aria-label="'+label+'">';
  $(group).appendChild(d);
  const inp=d.querySelector('input');inputs[key]=inp;
  inp.addEventListener('input',()=>{
    labels();fill(inp);clearPresets();
    clearTimeout(inp._t);inp._t=setTimeout(send,120);
  });
}
function fill(inp){
  const min=parseFloat(inp.min),max=parseFloat(inp.max),v=parseFloat(inp.value);
  const p=max>min?((v-min)/(max-min)*100):0;
  inp.style.background='linear-gradient(90deg,#ff2e88 '+p+'%,#26263a '+p+'%)';
}
function fillAll(){for(const k in inputs)fill(inputs[k]);}
function fmt(key,v){return Number(v).toFixed(decs[key]||2);}
function labels(){for(const k in inputs)$('v_'+k).textContent=fmt(k,inputs[k].value);}
const nearLiveEl=$('nearLive');
function collect(){
  const o={enabled:$('enabled').checked,nearLive:nearLiveEl.checked};
  for(const k in inputs)o[k]=parseFloat(inputs[k].value);
  return o;
}
function send(){
  fetch('/api/params',{method:'POST',headers:{'Content-Type':'application/json'},
    body:JSON.stringify(collect())}).catch(()=>{});
  // Битрейт применится только при старте процесса — запомним его в браузере
  // и подставим обратно при следующей загрузке страницы (см. load()).
  try{localStorage.setItem('rg_bitrate',String(inputs.bitrateKbps.value));}catch(e){}
}
function syncMode(){
  const nl=nearLiveEl.checked;
  $('modeNear').classList.toggle('active',nl);
  $('modeBuf').classList.toggle('active',!nl);
  inputs.bufferSeconds.disabled=nl;
  inputs.chewAmplitude.disabled=!nl;
  inputs.chewFrequency.disabled=!nl;
  $('chewNote').style.opacity=nl?'1':'.45';
  $('modeHint').innerHTML=nl
    ?'Задержка ~0.1 сек, движение ломается чередованием замедления и ускорения. Зажёвывание доступно.'
    :'Картинка отстаёт на «Буфер» секунд; рывки внутри записи. Зажёвывание — только в NEAR-LIVE.';
  $('ovMode').textContent=nl?'NEAR-LIVE':'БУФЕР '+fmt('bufferSeconds',inputs.bufferSeconds.value)+' c';
}
function setMode(nl,quiet){
  nearLiveEl.checked=nl;syncMode();send();
  if(!quiet)toast(nl?'Режим NEAR-LIVE: без задержки':'Режим БУФЕР: с задержкой записи');
}
$('modeNear').onclick=()=>setMode(true);
$('modeBuf').onclick=()=>setMode(false);
$('enabled').addEventListener('change',()=>{send();toast($('enabled').checked?'Эффекты включены':'Эффекты выключены — чистый сигнал');});
let toastTimer=null;
function toast(msg){
  const t=$('toast');t.textContent=msg;t.classList.add('show');
  clearTimeout(toastTimer);toastTimer=setTimeout(()=>t.classList.remove('show'),1900);
}
function clearPresets(){document.querySelectorAll('.preset').forEach(b=>b.classList.remove('active'));}
function applyValues(vals,presetName){
  for(const k in vals)if(inputs[k])inputs[k].value=vals[k];
  labels();fillAll();syncMode();
  clearTimeout(window._sendT);send();
  clearPresets();
  if(presetName){
    const b=document.querySelector('[data-preset="'+presetName+'"]');
    if(b)b.classList.add('active');
    toast('Пресет «'+PRESETS[presetName].label+'» применён');
  }
}
document.querySelectorAll('.preset').forEach(btn=>{
  btn.onclick=()=>{
    const p=PRESETS[btn.dataset.preset];if(!p)return;
    $('enabled').checked=true;
    applyValues(p.vals,btn.dataset.preset);
  };
});
$('resetBtn').onclick=()=>{
  $('enabled').checked=true;nearLiveEl.checked=true;
  applyValues(Object.assign({},DEFAULTS),'');
  toast('Сброшено к настройкам по умолчанию');
};
async function load(){
  try{
    const p=await(await fetch('/api/params')).json();
    if(p.enabled!==undefined)$('enabled').checked=!!p.enabled;
    if(p.nearLive!==undefined)nearLiveEl.checked=!!p.nearLive;
    for(const k in inputs)if(p[k]!==undefined)inputs[k].value=p[k];
    labels();fillAll();syncMode();
    try{
      const saved=localStorage.getItem('rg_bitrate');
      if(saved!==null&&parseFloat(saved)!==parseFloat(inputs.bitrateKbps.value)){
        inputs.bitrateKbps.value=saved;labels();fill(inputs.bitrateKbps);send();
      }
    }catch(e){}
  }catch(e){/* stats poller покажет проблему связи */}
}
async function action(a){
  try{
    await fetch('/api/action',{method:'POST',headers:{'Content-Type':'application/json'},
      body:JSON.stringify({action:a})});
    return true;
  }catch(e){return false;}
}
$('burstBtn').onclick=async()=>{if(await action('burst'))toast('BURST: всплеск рывков');};
$('freezeBtn').onclick=async()=>{if(await action('freeze'))toast('FREEZE: стоп-кадр');};
$('chewBtn').onclick=async()=>{
  if(!nearLiveEl.checked){toast('Зажёвывание работает только в NEAR-LIVE');return;}
  if(parseFloat(inputs.chewAmplitude.value)<=0.001){toast('Амплитуда зажёвывания = 0: жевать нечего');return;}
  if(await action('chew'))toast('CHEW: зажёвываю…');
};
$('demoBtn').onclick=async()=>{
  await action('toggle_demo');
  setTimeout(pollStats,200);
};
$('audioBtn').onclick=async()=>{
  await action('toggle_audio');
  toast('Аудиомонитор: переключаю… (статус — в плитке «Звук / BPM»)');
  setTimeout(pollStats,400);
};
$('fsBtn').onclick=()=>{
  const w=$('previewWrap');
  if(document.fullscreenElement)document.exitFullscreen().catch(()=>{});
  else if(w.requestFullscreen)w.requestFullscreen().catch(()=>{});
};
window.addEventListener('keydown',e=>{
  if(e.metaKey||e.ctrlKey||e.altKey)return;
  const t=e.target;
  if(t&&(t.tagName==='INPUT'||t.tagName==='TEXTAREA'||t.tagName==='SELECT'))return;
  const k=e.key.toLowerCase();
  if(k==='b')$('burstBtn').click();
  else if(k==='f')$('freezeBtn').click();
  else if(k==='c')$('chewBtn').click();
  else if(k==='d')$('demoBtn').click();
  else if(k==='e'){$('enabled').click();}
});
// Превью — настоящий MJPEG-стрим: браузер сам обновляет <img> по мере прихода кадров.
function paintStats(s){
  $('connPill').className='pill ok';$('connTxt').textContent='связь с сервером';
  $('stFps').innerHTML=s.fpsOut.toFixed(1)+' <small>/ '+s.fpsTarget+' fps</small>';
  const lat=Math.round(s.latencyMs);
  $('stLat').innerHTML=lat+' <small>ms</small>';
  $('tileLat').className='tile'+(lat>350?' warn':'')+(lat>1200?' bad':'');
  const sp=s.speed||1;
  $('stSpeed').textContent=sp.toFixed(2)+'x'+(s.chewing?' ⟲':'');
  $('tileSpeed').className='tile'+(s.chewing?' warn':(sp>1.45?' fast':''));
  $('stChews').textContent=s.chews||0;
  $('tileChews').className='tile'+(s.chewing?' warn':'');
  $('stBuf').textContent=Math.round(s.buffered)+' <small>f</small>';
  const src=s.demoMode?'DEMO':(s.demoRequested?'LIVE…':'LIVE');
  $('stSrc').textContent=src;
  $('tileSrc').className='tile'+(s.demoMode?' fast':'');
  $('stFrames').textContent=s.framesOut+' / '+s.framesIn;
  $('stUp').innerHTML=s.uptimeSec+' <small>s</small>';
  $('ovChew').hidden=!s.chewing;
  $('ovSrc').textContent=src;
  const db=$('demoBtn');
  db.textContent=s.demoRequested?'DEMO: ВКЛ (синтетика вместо камеры)':'DEMO: ВЫКЛ (камера)';
  db.classList.toggle('on',!!s.demoRequested);
  const ab=$('audioBtn');
  ab.textContent=s.audioOn?'🔊 ЗВУК: ВКЛ (слушаем вывод ПК)':'🔊 ЗВУК: ВЫКЛ (слушать вывод ПК)';
  ab.classList.toggle('on',!!s.audioOn);
  if(!s.audioOn)$('stAudio').textContent='выкл';
  else if(!s.audioAvailable)$('stAudio').innerHTML='<small>нет сигнала</small>';
  else $('stAudio').innerHTML=Math.round((s.audioLevel||0)*100)+'%'+(s.bpm>1?' <small>· '+Math.round(s.bpm)+' BPM</small>':'');
  $('tileAudio').className='tile'+((s.audioBeat||0)>0.4?' warn':(s.audioAvailable?' fast':''));
}
async function pollStats(){
  try{
    const s=await(await fetch('/api/stats')).json();
    paintStats(s);
  }catch(e){
    $('connPill').className='pill bad';
    $('connTxt').textContent='нет связи с сервером';
  }
}
setInterval(pollStats,500);
load();pollStats();fillAll();
</script></body></html>
)HTML";
