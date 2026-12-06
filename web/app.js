/* AETHER-CORE – Frontend (Vanilla JS, Canvas). Alle Serverdaten werden per textContent gesetzt. */
(() => {
  'use strict';

  const $ = (s) => document.querySelector(s);
  const $$ = (s) => Array.from(document.querySelectorAll(s));
  const nf = new Intl.NumberFormat('de-DE');
  const enc = new TextEncoder();
  const dec = new TextDecoder('utf-8', { fatal: false });

  let ws = null;
  let backoff = 500;
  let hello = null;
  let tab = 'chaos';

  // ======================================================================
  // Verbindung
  // ======================================================================
  function connect() {
    const proto = location.protocol === 'https:' ? 'wss:' : 'ws:';
    ws = new WebSocket(`${proto}//${location.host}/ws`);
    ws.onopen = () => {
      backoff = 500;
      $('#stConn').classList.replace('off', 'on');
      send(`TAB ${tab}`);
    };
    ws.onclose = () => {
      $('#stConn').classList.replace('on', 'off');
      inflight = false;
      stopPlay();
      vmLoaded = false;
      setTimeout(connect, backoff);
      backoff = Math.min(8000, backoff * 2);
    };
    ws.onmessage = (ev) => {
      let m;
      try {
        m = JSON.parse(ev.data);
      } catch (e) {
        return;
      }
      const h = handlers[m.t];
      if (h) h(m);
    };
  }
  function send(s) {
    if (ws && ws.readyState === WebSocket.OPEN) ws.send(s);
  }

  // ======================================================================
  // Tabs
  // ======================================================================
  $$('.tab-btn').forEach((b) =>
    b.addEventListener('click', () => {
      tab = b.dataset.tab;
      $$('.tab-btn').forEach((x) => x.classList.toggle('active', x === b));
      $$('.tab').forEach((t) => t.classList.toggle('active', t.id === `tab-${tab}`));
      if (tab === 'chaos') stopPlay();
      send(`TAB ${tab}`);
      if (tab === 'vm') refreshEditorOverlay();
    })
  );

  const fmtRate = (bps) => (bps >= 1024 ? `${(bps / 1024).toFixed(1).replace('.', ',')} KB/s` : `${Math.round(bps)} B/s`);
  const fmtBytes = (n) => (n >= 1048576 ? `${(n / 1048576).toFixed(2).replace('.', ',')} MB` : n >= 1024 ? `${(n / 1024).toFixed(1).replace('.', ',')} KB` : `${n} B`);
  const fmtBits = (n) => (n >= 1e9 ? `${(n / 1e9).toFixed(2).replace('.', ',')} Gbit` : n >= 1e6 ? `${(n / 1e6).toFixed(2).replace('.', ',')} Mbit` : `${nf.format(n)} bit`);

  // ======================================================================
  // Handler
  // ======================================================================
  const handlers = {
    hello(m) {
      const reconnect = hello !== null;
      hello = m;
      renderHello(m);
      if (!$('#src').value.trim()) loadExample(m.examples[1] || m.examples[0]);
      else if (reconnect) assemble();
      fusionActive = false;
      renderFusionIdle();
    },
    chaos: onChaos,
    stat(m) {
      $('#stRate').textContent = fmtRate(m.rate);
    },
    vm: onVm,
    asm: onAsm,
    fusion: onFusion,
    rng(m) {
      if (!m.ok) {
        $('#rngOut').textContent = `Fehler: ${m.error}`;
        return;
      }
      $('#rngOut').textContent = m.hex.match(/.{1,64}/g).join('\n');
      $('#rngMeta').textContent = `${m.n} Byte echte Entropie in ${m.ms.toFixed(2).replace('.', ',')} ms`;
    },
    venc(m) {
      const out = $('#vaultOut');
      out.classList.toggle('err', !m.ok);
      if (!m.ok) {
        out.textContent = `✗ ${m.error}`;
        return;
      }
      $('#vaultCipher').value = m.data;
      out.textContent = `✓ verschlüsselt – nur diese CPU-Installation kann den Block wieder öffnen.`;
    },
    vdec(m) {
      const out = $('#vaultOut');
      out.classList.toggle('err', !m.ok);
      out.textContent = m.ok ? `✓ entschlüsselt:\n${m.text}` : `✗ ${m.error}`;
    },
  };

  function renderHello(m) {
    const st = m.selftest;
    const badge = $('#stSelftest');
    badge.textContent = st.ok ? `SELFTEST ✓ ${nf.format(st.cycles)} ⇄` : 'SELFTEST ✗';
    badge.className = `badge ${st.ok ? 'ok' : 'bad'}`;
    badge.title = `${st.message}\nStart ${st.h0}\nMitte ${st.h1}\nEnde  ${st.h2}`;
    $('#footSelftest').textContent = `Chronos-Selbsttest: ${nf.format(st.cycles)} Takte vor + zurück in ${st.ms.toFixed(1).replace('.', ',')} ms · SHA-256 ${st.h0.slice(0, 16)}… = ${st.h2.slice(0, 16)}…`;

    const fp = m.fp;
    $('#fpBrand').textContent = fp.brand || fp.vendor;
    $('#fpSig').textContent = fp.signature;
    $('#fpId').textContent = fp.silicon_id;
    $('#fpTiming').textContent = fp.timing_sig;
    $('#fpStab').textContent = `${Math.round(fp.stability * 100)} % der Merkmale stabil über ${fp.runs} Messläufe`;
    $('#fpTable').replaceChildren(
      ...fp.timing.map((t) => {
        const tr = document.createElement('tr');
        const a = document.createElement('td');
        const b = document.createElement('td');
        a.textContent = t.name;
        b.textContent = t.ticks > 0 ? `${t.ticks.toFixed(1).replace('.', ',')} Ticks` : 'n/a';
        tr.append(a, b);
        return tr;
      })
    );
    $('#fpDetails').replaceChildren(
      ...fp.details.map((d) => {
        const li = document.createElement('li');
        li.textContent = d;
        return li;
      })
    );
    $('#vaultKey').textContent = m.vault_key_id;
    $('#coreALabel').textContent = `CPU ${m.pin.cores[0]}`;
    $('#coreBLabel').textContent = `CPU ${m.pin.cores[1]}`;
    $('#pinNote').textContent = m.pin.pinned
      ? `Racer hart gepinnt (sched_setaffinity) auf CPU ${m.pin.cores[0]} und CPU ${m.pin.cores[1]}.`
      : `Fallback: ${m.pin.note || 'ungepinnt'}`;
    $('#scopeInfo').textContent = `Zeitstempelzähler ≈ ${m.tsc_ghz.toFixed(3).replace('.', ',')} GHz`;
    $('#exampleBtns').replaceChildren(
      ...m.examples.map((ex) => {
        const b = document.createElement('button');
        b.className = 'btn small';
        b.textContent = ex.title;
        b.addEventListener('click', () => loadExample(ex));
        return b;
      })
    );
  }

  // ======================================================================
  // Tab 1 – Silicon-Chaos
  // ======================================================================
  const JN = 1500;
  const jit = new Float64Array(JN);
  let jHead = 0;
  let jCount = 0;
  let jRateCount = 0;
  let jRateStart = performance.now();
  let lastWins = null;
  let raceLive = 0.5;
  const raceHist = [];

  function onChaos(m) {
    for (const v of m.jit) {
      jit[jHead] = v;
      jHead = (jHead + 1) % JN;
      if (jCount < JN) jCount++;
    }
    jRateCount += m.jit.length;
    const now = performance.now();
    if (now - jRateStart > 1000) {
      $('#jRate').textContent = nf.format(Math.round((jRateCount * 1000) / (now - jRateStart)));
      jRateCount = 0;
      jRateStart = now;
    }

    if (lastWins) {
      const da = m.wins[0] - lastWins[0];
      const db = m.wins[1] - lastWins[1];
      if (da + db > 0) raceLive = 0.85 * raceLive + 0.15 * (da / (da + db));
    }
    lastWins = m.wins;
    raceHist.push(raceLive);
    if (raceHist.length > 300) raceHist.shift();
    const total = m.wins[0] + m.wins[1];
    const pa = total ? (m.wins[0] / total) * 100 : 50;
    $('#raceA').style.width = `${raceLive * 100}%`;
    $('#raceB').style.width = `${(1 - raceLive) * 100}%`;
    $('#racePctA').textContent = `${(raceLive * 100).toFixed(1)}%`;
    $('#racePctB').textContent = `${((1 - raceLive) * 100).toFixed(1)}%`;
    $('#raceA').title = `gesamt ${pa.toFixed(2)} %`;

    const setMeter = (bar, val, v) => {
      $(bar).style.width = `${Math.max(0, Math.min(1, v)) * 100}%`;
      $(val).textContent = `${v.toFixed(4).replace('.', ',')} bit/bit`;
    };
    setMeter('#mRaw', '#vRaw', m.h_raw);
    setMeter('#mVn', '#vVn', m.h_vn);
    setMeter('#mOut', '#vOut', m.h_out);
    $('#eRate').textContent = fmtRate(m.rate);
    $('#eRaw').textContent = fmtBits(m.raw);
    $('#eVn').textContent = fmtBits(m.vn);
    $('#eOut').textContent = fmtBytes(m.out);
    $('#ePool').textContent = `${fmtBytes(m.pool)}${m.active ? ' · aktiv' : ' · Leerlauf'}`;
    $('#stRate').textContent = fmtRate(m.rate);
  }

  function fitCanvas(c) {
    const dpr = window.devicePixelRatio || 1;
    const w = Math.round(c.clientWidth * dpr);
    const h = Math.round(c.clientHeight * dpr);
    if (c.width !== w || c.height !== h) {
      c.width = w;
      c.height = h;
    }
    return dpr;
  }

  function drawGrid(ctx, w, h, cols, rows) {
    ctx.strokeStyle = 'rgba(58,215,255,0.08)';
    ctx.lineWidth = 1;
    ctx.beginPath();
    for (let i = 1; i < cols; i++) {
      const x = Math.round((w * i) / cols) + 0.5;
      ctx.moveTo(x, 0);
      ctx.lineTo(x, h);
    }
    for (let i = 1; i < rows; i++) {
      const y = Math.round((h * i) / rows) + 0.5;
      ctx.moveTo(0, y);
      ctx.lineTo(w, y);
    }
    ctx.stroke();
  }

  function drawScope() {
    const c = $('#scope');
    const dpr = fitCanvas(c);
    const ctx = c.getContext('2d');
    const w = c.width;
    const h = c.height;
    ctx.fillStyle = '#020507';
    ctx.fillRect(0, 0, w, h);
    drawGrid(ctx, w, h, 12, 6);
    if (jCount < 2) return;
    const vals = new Float64Array(jCount);
    for (let i = 0; i < jCount; i++) vals[i] = jit[(jHead - jCount + i + JN) % JN];
    const sorted = Float64Array.from(vals).sort();
    const p = (q) => sorted[Math.min(sorted.length - 1, Math.floor(q * sorted.length))];
    const lo = p(0.02);
    const hi = p(0.98);
    const med = p(0.5);
    const span = Math.max(1, hi - lo);
    const top = hi + span * 0.15;
    const bot = Math.max(0, lo - span * 0.15);
    const y = (v) => h - ((Math.min(Math.max(v, bot), top) - bot) / (top - bot)) * (h - 10 * dpr) - 5 * dpr;

    // Median-Linie
    ctx.strokeStyle = 'rgba(255,176,0,0.45)';
    ctx.setLineDash([6 * dpr, 6 * dpr]);
    ctx.beginPath();
    ctx.moveTo(0, y(med));
    ctx.lineTo(w, y(med));
    ctx.stroke();
    ctx.setLineDash([]);

    // Spur
    ctx.strokeStyle = '#39ff88';
    ctx.lineWidth = 1.4 * dpr;
    ctx.shadowColor = 'rgba(57,255,136,0.8)';
    ctx.shadowBlur = 8 * dpr;
    ctx.beginPath();
    for (let i = 0; i < vals.length; i++) {
      const x = (i / (JN - 1)) * w;
      if (i === 0) ctx.moveTo(x, y(vals[i]));
      else ctx.lineTo(x, y(vals[i]));
    }
    ctx.stroke();
    ctx.shadowBlur = 0;

    ctx.fillStyle = 'rgba(201,232,224,0.6)';
    ctx.font = `${11 * dpr}px monospace`;
    ctx.fillText(`${Math.round(top)} Ticks`, 6 * dpr, 14 * dpr);
    ctx.fillText(`${Math.round(bot)} Ticks`, 6 * dpr, h - 6 * dpr);

    const ghz = hello ? hello.tsc_ghz : 1;
    $('#jMed').textContent = `${nf.format(Math.round(med))} Ticks`;
    $('#jRange').textContent = `${nf.format(Math.round(lo))} … ${nf.format(Math.round(hi))}`;
    $('#jNs').textContent = `${(med / ghz).toFixed(1).replace('.', ',')} ns`;
  }

  function drawRace() {
    const c = $('#raceHist');
    const dpr = fitCanvas(c);
    const ctx = c.getContext('2d');
    const w = c.width;
    const h = c.height;
    ctx.fillStyle = '#020507';
    ctx.fillRect(0, 0, w, h);
    drawGrid(ctx, w, h, 10, 4);
    if (raceHist.length < 2) return;
    ctx.beginPath();
    ctx.moveTo(0, h);
    raceHist.forEach((v, i) => ctx.lineTo((i / 299) * w, h - v * h));
    ctx.lineTo(((raceHist.length - 1) / 299) * w, h);
    ctx.closePath();
    ctx.fillStyle = 'rgba(58,215,255,0.25)';
    ctx.fill();
    ctx.strokeStyle = '#3ad7ff';
    ctx.lineWidth = 1.2 * dpr;
    ctx.beginPath();
    raceHist.forEach((v, i) => (i ? ctx.lineTo((i / 299) * w, h - v * h) : ctx.moveTo(0, h - v * h)));
    ctx.stroke();
    ctx.strokeStyle = 'rgba(255,176,0,0.5)';
    ctx.setLineDash([4 * dpr, 4 * dpr]);
    ctx.beginPath();
    ctx.moveTo(0, h / 2);
    ctx.lineTo(w, h / 2);
    ctx.stroke();
    ctx.setLineDash([]);
  }

  $$('[data-rng]').forEach((b) => b.addEventListener('click', () => send(`RNG ${b.dataset.rng}`)));
  $('#rngCopy').addEventListener('click', () => copy($('#rngOut').textContent.replace(/\s/g, ''), $('#rngCopy')));
  $('#vaultEnc').addEventListener('click', () => {
    const t = $('#vaultPlain').value;
    if (t) send(`VENC\n${t}`);
  });
  $('#vaultDec').addEventListener('click', () => {
    const t = $('#vaultCipher').value.trim();
    if (t) send(`VDEC\n${t}`);
  });
  $('#vaultCopy').addEventListener('click', () => copy($('#vaultCipher').value, $('#vaultCopy')));

  async function copy(text, btn) {
    try {
      await navigator.clipboard.writeText(text);
      const o = btn.textContent;
      btn.textContent = 'Kopiert ✓';
      setTimeout(() => (btn.textContent = o), 1200);
    } catch (e) {
      /* Zwischenablage nicht verfügbar */
    }
  }

  // ======================================================================
  // Tab 2 – Chronos-VM
  // ======================================================================
  const src = $('#src');
  const gutter = $('#gutter');
  const LH = 18;
  const PAD = 8;
  let vmLoaded = false;
  let vm = null;
  let prevRegs = null;
  let errLine = 0;

  const REG_NAMES = [...Array.from({ length: 16 }, (_, i) => `R${i}`), 'R_SILICON'];
  function buildRegs(container, indices) {
    container.replaceChildren(
      ...indices.map((i) => {
        const d = document.createElement('div');
        d.className = `reg${i === 16 ? ' rs' : ''}`;
        const l = document.createElement('label');
        l.textContent = REG_NAMES[i];
        const b = document.createElement('b');
        b.textContent = '0000000000000000';
        d.append(l, b);
        d.dataset.idx = String(i);
        return d;
      })
    );
  }
  buildRegs($('#regs'), [...Array(17).keys()]);
  buildRegs($('#fRegs'), [1, 2, 13, 14, 11, 12, 16]);

  function updateGutter() {
    const n = src.value.split('\n').length;
    let s = '';
    for (let i = 1; i <= n; i++) s += `${i}\n`;
    gutter.textContent = s;
    gutter.scrollTop = src.scrollTop;
  }
  function placeLine(el, line) {
    if (!line) {
      el.style.display = 'none';
      return;
    }
    el.style.display = 'block';
    el.style.top = `${PAD + (line - 1) * LH - src.scrollTop}px`;
  }
  function refreshEditorOverlay() {
    updateGutter();
    placeLine($('#pcLine'), vmLoaded && vm ? vm.line : 0);
    placeLine($('#errLine'), errLine);
  }
  src.addEventListener('input', () => {
    errLine = 0;
    refreshEditorOverlay();
  });
  src.addEventListener('scroll', refreshEditorOverlay);
  src.addEventListener('keydown', (e) => {
    if (e.key === 'Tab') {
      e.preventDefault();
      const s = src.selectionStart;
      src.setRangeText('        ', s, src.selectionEnd, 'end');
      updateGutter();
    }
  });

  function loadExample(ex) {
    src.value = ex.src;
    src.scrollTop = 0;
    errLine = 0;
    refreshEditorOverlay();
    assemble();
  }
  function assemble() {
    stopPlay();
    $('#asmStatus').textContent = 'assembliere …';
    send(`ASM\n${src.value}`);
  }
  $('#btnAsm').addEventListener('click', assemble);

  function onAsm(m) {
    const st = $('#asmStatus');
    if (!m.ok) {
      st.textContent = `✗ ${m.error}`;
      st.style.color = 'var(--red)';
      errLine = m.line || 0;
      refreshEditorOverlay();
      return;
    }
    fusionActive = false;
    renderFusionIdle();
    errLine = 0;
    vmLoaded = true;
    prevRegs = null;
    st.style.color = 'var(--green)';
    st.textContent = `✓ ${m.instr} Befehle · ${nf.format(m.max)} Takte bis HALT${m.capped ? ' (gekappt)' : ''}`;
    $('#asmInfo').textContent = `R_SILICON-Seed 0x${m.seed}`;
    refreshEditorOverlay();
  }

  function onVm(m) {
    inflight = false;
    vm = m;
    if (!m.loaded) return;
    vmLoaded = true;
    // Takt-Anzeige
    $('#vmCycle').textContent = nf.format(m.cycle);
    $('#vmMax').textContent = nf.format(m.max);
    $('#vmPc').textContent = m.pc;
    $('#vmLine').textContent = m.line;
    $('#vmState').textContent = m.fault ? 'FEHLER' : m.halted ? 'HALT' : m.cycle === 0 ? 'START' : 'LÄUFT';
    $('#vmFault').textContent = m.fault || '';
    const scrub = $('#vmScrub');
    scrub.max = String(m.max);
    if (!scrubbing) scrub.value = String(m.cycle);

    // Register
    const regEls = $$('#regs .reg');
    regEls.forEach((el, i) => {
      el.querySelector('b').textContent = m.regs[i];
      el.classList.toggle('changed', !!prevRegs && prevRegs[i] !== m.regs[i]);
    });
    $$('#fRegs .reg').forEach((el) => {
      const i = Number(el.dataset.idx);
      el.querySelector('b').textContent = m.regs[i];
      el.classList.toggle('changed', !!prevRegs && prevRegs[i] !== m.regs[i]);
    });
    prevRegs = m.regs;

    const mem = b64bytes(m.mem);
    drawHeat(b64bytes(m.heat));
    renderHexdump(mem);

    // PC-Zeile im Editor
    if (tab === 'vm') {
      const lineTop = PAD + (m.line - 1) * LH;
      if (playing && document.activeElement !== src && (lineTop < src.scrollTop || lineTop > src.scrollTop + src.clientHeight - 2 * LH)) {
        src.scrollTop = Math.max(0, lineTop - src.clientHeight / 2);
      }
      refreshEditorOverlay();
    }
    if (fusionActive) renderFusion(m, mem);

    if (playing && ((playDir > 0 && (m.halted || m.cycle >= m.max)) || (playDir < 0 && m.cycle === 0) || m.fault)) stopPlay();
  }

  function b64bytes(s) {
    const bin = atob(s);
    const out = new Uint8Array(bin.length);
    for (let i = 0; i < bin.length; i++) out[i] = bin.charCodeAt(i);
    return out;
  }

  const heatCanvas = $('#heat');
  heatCanvas.width = 32;
  heatCanvas.height = 32;
  function ramp(v) {
    // schwarz → tiefblau → cyan → grün → gelb
    const t = v / 255;
    const stops = [
      [0, 2, 6, 10],
      [0.25, 10, 40, 120],
      [0.5, 20, 190, 230],
      [0.75, 60, 255, 140],
      [1, 255, 220, 60],
    ];
    for (let i = 1; i < stops.length; i++) {
      if (t <= stops[i][0]) {
        const a = stops[i - 1];
        const b = stops[i];
        const f = (t - a[0]) / (b[0] - a[0]);
        return [a[1] + (b[1] - a[1]) * f, a[2] + (b[2] - a[2]) * f, a[3] + (b[3] - a[3]) * f];
      }
    }
    return [255, 220, 60];
  }
  function drawHeat(heat) {
    const ctx = heatCanvas.getContext('2d');
    const img = ctx.createImageData(32, 32);
    for (let i = 0; i < 1024; i++) {
      const v = heat[i] ? Math.min(255, 40 + heat[i] * 0.85) : 0;
      const [r, g, b] = ramp(v);
      img.data[i * 4] = r;
      img.data[i * 4 + 1] = g;
      img.data[i * 4 + 2] = b;
      img.data[i * 4 + 3] = 255;
    }
    ctx.putImageData(img, 0, 0);
  }

  function renderHexdump(mem) {
    const lines = [];
    for (let row = 0; row < 16; row++) {
      let hex = '';
      let asc = '';
      for (let k = 0; k < 16; k++) {
        const b = mem[row * 16 + k];
        hex += b.toString(16).padStart(2, '0') + (k === 7 ? '  ' : ' ');
        asc += b >= 0x20 && b < 0x7f ? String.fromCharCode(b) : '·';
      }
      lines.push(`${(row * 16).toString(16).padStart(4, '0')}  ${hex} |${asc}|`);
    }
    $('#hexdump').textContent = lines.join('\n');
  }

  // ---- Takt-Steuerung & Wiedergabe -------------------------------------
  let inflight = false;
  let inflightAt = 0;
  let playing = false;
  let playDir = 0;
  let playSpeed = 3000;
  let playCarry = 0;
  let lastFrame = performance.now();
  let scrubbing = false;
  let pendingSeek = null;

  $$('[data-step]').forEach((b) =>
    b.addEventListener('click', () => {
      stopPlay();
      send(`STEP ${b.dataset.step}`);
    })
  );
  $('#vmPlay').addEventListener('click', () => startPlay(1, Number($('#vmSpeed').value)));
  $('#vmRew').addEventListener('click', () => startPlay(-1, Number($('#vmSpeed').value)));
  $('#vmPause').addEventListener('click', stopPlay);
  $('#vmSpeed').addEventListener('change', () => {
    if (playing) playSpeed = Number($('#vmSpeed').value);
  });

  function bindScrub(el) {
    el.addEventListener('pointerdown', () => {
      scrubbing = true;
      stopPlay();
    });
    el.addEventListener('pointerup', () => (scrubbing = false));
    el.addEventListener('change', () => (scrubbing = false));
    el.addEventListener('input', () => requestSeek(Number(el.value)));
  }
  bindScrub($('#vmScrub'));
  bindScrub($('#fScrub'));

  function requestSeek(t) {
    if (inflight) {
      pendingSeek = t;
      return;
    }
    send(`SEEK ${t}`);
    inflight = true;
    inflightAt = performance.now();
  }

  function startPlay(dir, speed) {
    if (!vmLoaded) return;
    playing = true;
    playDir = dir;
    playSpeed = speed;
    playCarry = 0;
    lastFrame = performance.now();
    $('#vmPlay').classList.toggle('on', dir > 0);
    $('#vmRew').classList.toggle('on', dir < 0);
    $('#fPlay').classList.toggle('on', dir > 0);
    $('#fRew').classList.toggle('on', dir < 0);
  }
  function stopPlay() {
    playing = false;
    playDir = 0;
    ['#vmPlay', '#vmRew', '#fPlay', '#fRew'].forEach((s) => $(s).classList.remove('on'));
  }

  function tickPlay(now) {
    const dt = Math.min(0.1, (now - lastFrame) / 1000);
    lastFrame = now;
    if (inflight && now - inflightAt > 800) inflight = false;  // Sicherheitsnetz
    if (!inflight && pendingSeek !== null) {
      const t = pendingSeek;
      pendingSeek = null;
      requestSeek(t);
      return;
    }
    if (!playing || !vm) return;
    playCarry += playDir * playSpeed * dt;
    const whole = Math.trunc(playCarry);
    if (whole === 0 || inflight) return;
    playCarry -= whole;
    const target = Math.max(0, Math.min(vm.max, vm.cycle + whole));
    requestSeek(target);
  }

  // ======================================================================
  // Tab 3 – Fusion
  // ======================================================================
  let fusionActive = false;
  let fusionPlain = new Uint8Array(0);
  let fusionLen = 0;
  let fusionMax = 0;

  const fusionText = $('#fusionText');
  function updateFusionBytes() {
    const n = enc.encode(fusionText.value).length;
    const limit = hello ? hello.limits.fusion_text : 256;
    $('#fusionBytes').textContent = `${n} / ${limit} Byte`;
    $('#fusionBytes').style.color = n > limit ? 'var(--red)' : '';
    $('#fusionGo').disabled = n === 0 || n > limit;
  }
  fusionText.addEventListener('input', updateFusionBytes);
  updateFusionBytes();

  $('#fusionGo').addEventListener('click', () => {
    stopPlay();
    fusionPlain = enc.encode(fusionText.value);
    $('#fPhase').textContent = 'lade Silizium-Schlüssel …';
    send(`FUSION\n${fusionText.value}`);
  });
  $('#fPlay').addEventListener('click', () => startPlay(1, Math.max(1000, fusionMax / 3)));
  $('#fRew').addEventListener('click', () => startPlay(-1, Math.max(1000, fusionMax / 3)));
  $('#fPause').addEventListener('click', stopPlay);

  function onFusion(m) {
    if (!m.ok) {
      $('#fPhase').textContent = `✗ ${m.error}`;
      return;
    }
    fusionActive = true;
    vmLoaded = true;
    prevRegs = null;
    fusionLen = m.len;
    fusionMax = m.max;
    $('#fSeed').textContent = `0x${m.seed}`;
    $('#fShape').textContent = `${m.blocks} × ${nf.format(m.rounds)} Feistel-Runden`;
    $('#fLen').textContent = `${nf.format(m.max)} Takte`;
    $('#fSrc').textContent = m.src;
    ['#fScrub', '#fRew', '#fPause', '#fPlay'].forEach((s) => ($(s).disabled = false));
    // Das Fusion-Programm ist ein ganz normales Chronos-Programm – auch im VM-Lab sichtbar
    src.value = m.src;
    errLine = 0;
    $('#asmStatus').textContent = `✓ Fusion-Programm geladen · ${nf.format(m.max)} Takte`;
    $('#asmStatus').style.color = 'var(--green)';
    $('#asmInfo').textContent = `R_SILICON-Seed 0x${m.seed}`;
    buildCells(m.blocks * 16);
    // automatisch vorwärts verschlüsseln (~3 s)
    setTimeout(() => startPlay(1, Math.max(1000, m.max / 3)), 400);
  }

  function renderFusionIdle() {
    $('#fPhase').textContent = 'Noch kein Fusion-Lauf – Text eingeben und starten.';
    ['#fScrub', '#fRew', '#fPause', '#fPlay'].forEach((s) => ($(s).disabled = true));
    $('#fCells').replaceChildren();
    $('#fText').textContent = '';
    $('#fMatch').textContent = '–';
    $('#fCycle').textContent = '0';
    $('#fMax').textContent = '0';
  }

  function buildCells(n) {
    const cells = [];
    for (let i = 0; i < n; i++) {
      const d = document.createElement('div');
      d.className = `cell${i >= fusionLen ? ' pad' : ''}`;
      cells.push(d);
    }
    $('#fCells').replaceChildren(...cells);
  }

  function renderFusion(m, mem) {
    $('#fCycle').textContent = nf.format(m.cycle);
    $('#fMax').textContent = nf.format(m.max);
    const scrub = $('#fScrub');
    scrub.max = String(m.max);
    if (!scrubbing) scrub.value = String(m.cycle);

    const cells = $('#fCells').children;
    let same = 0;
    for (let i = 0; i < cells.length; i++) {
      const b = mem[i];
      const orig = i < fusionPlain.length ? fusionPlain[i] : 0;
      const ok = b === orig;
      if (ok && i < fusionLen) same++;
      const el = cells[i];
      el.textContent = b >= 0x21 && b < 0x7f ? String.fromCharCode(b) : b === 0x20 ? '␣' : '·';
      el.classList.toggle('same', ok);
    }
    const pct = fusionLen ? (same / fusionLen) * 100 : 0;
    $('#fMatch').textContent = `${pct.toFixed(1).replace('.', ',')} %`;
    const txt = dec.decode(mem.subarray(0, fusionLen)).replace(/[\u0000-\u001f\u007f]/g, '·');
    const ft = $('#fText');
    ft.textContent = txt;
    ft.classList.toggle('plain', same === fusionLen);
    $('#fPhase').textContent =
      m.cycle === 0
        ? 'Klartext – Ausgangszustand (Takt 0)'
        : m.halted
        ? 'Chiffrat – vollständig verschlüsselt. Jetzt zurückspulen!'
        : playDir < 0
        ? 'Rückwärts: die VM rechnet jede Operation bitgenau zurück …'
        : 'Feistel-Runden laufen …';
  }

  // ======================================================================
  // Render-Schleife
  // ======================================================================
  function frame(now) {
    if (tab === 'chaos') {
      drawScope();
      drawRace();
    }
    tickPlay(now);
    requestAnimationFrame(frame);
  }
  requestAnimationFrame(frame);
  window.addEventListener('resize', refreshEditorOverlay);
  connect();
})();
