"""
HawkHealth DISPLAY - Flask web page (Christian Sivongxay)

Reads the Renode UART over a TCP socket, picks out the [DISPLAY] lines,
and serves a live dashboard at http://localhost:5000

  python app.py          # connect to Renode on localhost:3456
  python app.py --demo   # no Renode, fake data (for working on the page)
"""
import re
import socket
import sys
import threading
import time
import random
from collections import deque

from flask import Flask, jsonify, render_template_string

HOST, PORT = "localhost", 3456
HISTORY_S = 300          # keep 5 minutes for the trend graphs
STALE_S = 1.0            # no new reading for 1 s -> page shows LINK LOST

LINE_RE = re.compile(
    r"\[DISPLAY(?: STUB)?\] temp=(-?[\d.]+) C (\w+) \| "
    r"spo2=(-?[\d.]+)% (\w+) \| hr=(\d+) bpm (\w+)"
)

app = Flask(__name__)
lock = threading.Lock()
state = {"vitals": None, "last_rx": 0.0, "connected": False}
history = {k: deque() for k in ("temp", "hr", "spo2")}


def handle_line(line):
    m = LINE_RE.search(line)
    if not m:
        return
    t_val, t_lvl, s_val, s_lvl, h_val, h_lvl = m.groups()
    now = time.time()
    vitals = {
        "temp": {"value": float(t_val), "level": t_lvl},
        "spo2": {"value": float(s_val), "level": s_lvl},
        "hr":   {"value": int(h_val),   "level": h_lvl},
    }
    with lock:
        state["vitals"] = vitals
        state["last_rx"] = now
        for k, v in vitals.items():
            h = history[k]
            if v["level"] != "BAD":            # don't graph garbage
                h.append((now, v["value"]))
            while h and now - h[0][0] > HISTORY_S:
                h.popleft()


def renode_reader():
    """Connect to Renode's UART socket; reconnect if it drops."""
    while True:
        try:
            with socket.create_connection((HOST, PORT), timeout=5) as s:
                s.settimeout(None)
                with lock:
                    state["connected"] = True
                print(f"[flask] connected to Renode on {HOST}:{PORT}")
                buf = b""
                while True:
                    chunk = s.recv(1024)
                    if not chunk:
                        break
                    buf += chunk
                    while b"\n" in buf:
                        raw, buf = buf.split(b"\n", 1)
                        handle_line(raw.decode(errors="ignore"))
        except OSError:
            pass
        with lock:
            state["connected"] = False
        print("[flask] waiting for Renode...")
        time.sleep(1)


def demo_reader():
    """Fake lines in the same format as hh_display.c, for testing the page."""
    with lock:
        state["connected"] = True
    t, hr, sp = 37.0, 80, 97.0
    while True:
        t += random.uniform(-0.15, 0.2); t = min(max(t, 35.0), 40.0)
        hr += random.randint(-4, 4);     hr = min(max(hr, 45), 150)
        sp += random.uniform(-0.6, 0.5); sp = min(max(sp, 85.0), 100.0)
        tl = "CRITICAL_HIGH" if t >= 39 else "HIGH" if t >= 38 else "LOW" if t < 36 else "NONE"
        hl = "CRITICAL_HIGH" if hr >= 130 else "HIGH" if hr >= 110 else "LOW" if hr < 55 else "NONE"
        sl = "CRITICAL_LOW" if sp <= 90 else "LOW" if sp <= 94 else "NONE"
        line = f"[DISPLAY] temp={t:.1f} C {tl} | spo2={sp:.1f}% {sl} | hr={hr} bpm {hl}"
        if random.random() < 0.05:
            line = "[DISPLAY] temp=0.0 C BAD | spo2=0.0% BAD | hr=0 bpm BAD | Outlier"
        handle_line(line)
        time.sleep(0.25)


@app.route("/state")
def get_state():
    with lock:
        stale = (time.time() - state["last_rx"]) > STALE_S
        return jsonify({
            "vitals": state["vitals"],
            "stale": stale,
            "connected": state["connected"],
            "history": {k: [v for _, v in h] for k, h in history.items()},
        })


@app.route("/")
def index():
    return render_template_string(PAGE)


PAGE = r"""
<!doctype html>
<html lang="en">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width, initial-scale=1">
<title>HawkHealth Display</title>
<style>
  :root {
    --bg: #eef2f7; --panel: #ffffff; --ink: #1c2633; --muted: #6b7686; --line: #d5dce6;
    --ok: #2e8b57;  --ok-bg: #e6f4ec;
    --warn: #c98a00; --warn-bg: #fff4d6;
    --crit: #c62828; --crit-bg: #fde4e4;
    --off: #7a8494; --off-bg: #eceff3;
  }
  * { box-sizing: border-box; }
  body { margin: 0; background: var(--bg); color: var(--ink);
         font-family: "Segoe UI", system-ui, sans-serif; }
  .wrap { max-width: 1200px; margin: 0 auto; padding: 16px; }

  header { display: flex; align-items: center; gap: 16px; flex-wrap: wrap;
           background: var(--panel); border: 1px solid var(--line); border-radius: 10px;
           padding: 12px 18px; }
  .brand { font-size: 24px; font-weight: 700; color: #1f4e8c; }
  .meta { color: var(--muted); font-size: 15px; }
  .meta b { color: var(--ink); font-weight: 600; }
  #overall { margin-left: auto; padding: 8px 18px; border-radius: 8px; font-weight: 700;
             letter-spacing: .5px; border: 2px solid; }

  .main { display: grid; grid-template-columns: 1fr 300px; gap: 16px; margin-top: 16px; }
  @media (max-width: 900px) { .main { grid-template-columns: 1fr; } }

  .cards { display: grid; grid-template-columns: repeat(3, 1fr); gap: 16px; align-items: start; }
  @media (max-width: 700px) { .cards { grid-template-columns: 1fr; } }

  .card { background: var(--panel); border: 2px solid var(--line); border-radius: 10px;
          overflow: hidden; display: flex; flex-direction: column; }
  .card h2 { margin: 0; padding: 10px 14px; font-size: 18px; }
  .val { font-size: 52px; font-weight: 700; text-align: center; padding: 14px 0 4px;
         font-variant-numeric: tabular-nums; }
  .val small { font-size: 22px; font-weight: 600; margin-left: 4px; }
  .badge { margin: 4px 16px 10px; padding: 6px; text-align: center; border-radius: 6px;
           font-weight: 700; border: 1px solid; }
  canvas { width: 100%; height: 90px; display: block; padding: 0 10px 10px; }
  .axis { display: flex; justify-content: space-between; color: var(--muted);
          font-size: 12px; padding: 0 12px 10px; }

  .side { display: flex; flex-direction: column; gap: 16px; }
  .panel { background: var(--panel); border: 1px solid var(--line); border-radius: 10px; }
  .panel h3 { margin: 0; padding: 10px 14px; font-size: 16px; border-bottom: 1px solid var(--line);
              background: #f5f8fc; border-radius: 10px 10px 0 0; }
  .panel ul { list-style: none; margin: 0; padding: 8px 14px; }
  .panel li { display: flex; align-items: center; gap: 8px; padding: 5px 0; font-size: 14px; }
  .panel li span:last-child { margin-left: auto; color: var(--muted); }
  .dot { width: 10px; height: 10px; border-radius: 50%; flex: none; }
  .empty { color: var(--muted); font-style: italic; }

  /* level colors */
  .ok   { color: var(--ok);   background: var(--ok-bg);   border-color: var(--ok); }
  .warn { color: var(--warn); background: var(--warn-bg); border-color: var(--warn); }
  .crit { color: var(--crit); background: var(--crit-bg); border-color: var(--crit); }
  .off  { color: var(--off);  background: var(--off-bg);  border-color: var(--off); }
  .card.ok h2 { background: var(--ok-bg); }   .card.ok { border-color: var(--ok); }
  .card.warn h2 { background: var(--warn-bg); } .card.warn { border-color: var(--warn); }
  .card.crit h2 { background: var(--crit-bg); } .card.crit { border-color: var(--crit); }
  .card.off h2 { background: var(--off-bg); }   .card.off { border-color: var(--off); }
  .card .val { background: var(--panel); }
  .card.ok, .card.warn, .card.crit, .card.off { background: var(--panel); }
  .card.ok .val { color: var(--ok); } .card.warn .val { color: var(--warn); }
  .card.crit .val { color: var(--crit); } .card.off .val { color: var(--off); }
  .card h2 { color: var(--ink); }

  .blink { animation: blink 1s steps(2, start) infinite; }
  @keyframes blink { to { visibility: hidden; } }
  body.stale .card, body.stale .side { opacity: .45; }
</style>
</head>
<body>
<div class="wrap">
  <header>
    <div class="brand">HawkHealth</div>
    <div class="meta">Patient ID: <b>PAT-001</b></div>
    <div class="meta" id="clock"></div>
    <div id="overall" class="off">OVERALL: --</div>
  </header>

  <div class="main">
    <div class="cards">
      <div class="card off" id="card-temp">
        <h2>Temperature</h2>
        <div class="val"><span>--</span><small>°C</small></div>
        <div class="badge off">--</div>
        <canvas></canvas>
        <div class="axis"><span>-5m</span><span>Now</span></div>
      </div>
      <div class="card off" id="card-hr">
        <h2>Heart Rate</h2>
        <div class="val"><span>--</span><small>bpm</small></div>
        <div class="badge off">--</div>
        <canvas></canvas>
        <div class="axis"><span>-5m</span><span>Now</span></div>
      </div>
      <div class="card off" id="card-spo2">
        <h2>SpO₂</h2>
        <div class="val"><span>--</span><small>%</small></div>
        <div class="badge off">--</div>
        <canvas></canvas>
        <div class="axis"><span>-5m</span><span>Now</span></div>
      </div>
    </div>

    <div class="side">
      <div class="panel"><h3 id="alerts-title">Active Alerts (0)</h3><ul id="alerts"></ul></div>
      <div class="panel"><h3>Sensor Status</h3><ul id="sensors"></ul></div>
      <div class="panel"><h3>System Health</h3><ul id="health"></ul></div>
    </div>
  </div>
</div>

<script>
const NAMES = { temp: "Temp", hr: "HR", spo2: "SpO₂" };
const UNITS = { temp: "°C", hr: "bpm", spo2: "%" };
const SENSOR_NAMES = { temp: "Temp sensor", hr: "Heart rate sensor", spo2: "Pulse-ox sensor" };

function cls(level) {
  if (level === "BAD") return "off";
  if (level.startsWith("CRITICAL")) return "crit";
  if (level === "LOW" || level === "HIGH") return "warn";
  return "ok";
}
function label(level) {
  return level === "BAD" ? "UNAVAILABLE" : level.replace("_", " ");
}
function color(c) {
  return getComputedStyle(document.documentElement).getPropertyValue("--" + c).trim();
}
function fmt(k, v) { return k === "hr" ? String(v) : Number(v).toFixed(1); }

function drawTrend(canvas, data, c) {
  const dpr = window.devicePixelRatio || 1;
  const w = canvas.clientWidth, h = canvas.clientHeight;
  canvas.width = w * dpr; canvas.height = h * dpr;
  const g = canvas.getContext("2d");
  g.scale(dpr, dpr);
  g.clearRect(0, 0, w, h);
  g.strokeStyle = "#e1e6ee"; g.lineWidth = 1;
  g.beginPath(); g.moveTo(0, h - 1); g.lineTo(w, h - 1); g.stroke();
  if (data.length < 2) return;
  let lo = Math.min(...data), hi = Math.max(...data);
  if (hi - lo < 1) { hi += 0.5; lo -= 0.5; }
  const pad = 6;
  g.strokeStyle = color(c === "off" ? "off" : c); g.lineWidth = 2;
  g.beginPath();
  data.forEach((v, i) => {
    const x = (i / (data.length - 1)) * w;
    const y = pad + (1 - (v - lo) / (hi - lo)) * (h - 2 * pad);
    i ? g.lineTo(x, y) : g.moveTo(x, y);
  });
  g.stroke();
  g.fillStyle = "#6b7686"; g.font = "11px Segoe UI, sans-serif";
  g.fillText(hi.toFixed(0), 2, 12); g.fillText(lo.toFixed(0), 2, h - 4);
}

function li(dotClass, left, right) {
  return `<li><span class="dot" style="background:${color(dotClass)}"></span>
          <span>${left}</span><span>${right}</span></li>`;
}

async function tick() {
  document.getElementById("clock").textContent = new Date().toLocaleString();
  let d;
  try { d = await (await fetch("/state")).json(); } catch { d = { stale: true, vitals: null }; }
  document.body.classList.toggle("stale", d.stale);

  const overall = document.getElementById("overall");
  const alerts = [], sensors = [];
  let worst = "ok", sensorDown = false;

  for (const k of ["temp", "hr", "spo2"]) {
    const card = document.getElementById("card-" + k);
    const v = d.vitals ? d.vitals[k] : null;
    const lvl = v ? v.level : "BAD";
    const c = cls(lvl);
    card.className = "card " + c;
    card.querySelector(".val span").textContent = (v && lvl !== "BAD") ? fmt(k, v.value) : "--";
    const b = card.querySelector(".badge");
    b.className = "badge " + c + (c === "crit" ? " blink" : "");
    b.textContent = v ? label(lvl) : "--";
    drawTrend(card.querySelector("canvas"), (d.history || {})[k] || [], c);

    if (v && (c === "crit" || c === "warn"))
      alerts.push(li(c, `${NAMES[k]} ${label(lvl)}`, `${fmt(k, v.value)} ${UNITS[k]}`));
    sensors.push(li(lvl === "BAD" ? "off" : "ok", SENSOR_NAMES[k], lvl === "BAD" ? "UNAVAILABLE" : "OK"));
    if (lvl === "BAD") sensorDown = true;
    if (c === "crit") worst = "crit";
    else if (c === "warn" && worst !== "crit") worst = "warn";
  }

  if (d.stale) {
    overall.className = "off";
    overall.textContent = "OVERALL: LINK LOST";
  } else if (worst === "ok" && sensorDown) {
    overall.className = "off";
    overall.textContent = "OVERALL: SENSOR FAULT";
  } else {
    overall.className = worst;
    overall.textContent = "OVERALL: " + { ok: "NORMAL", warn: "WARNING", crit: "CRITICAL" }[worst];
  }

  document.getElementById("alerts-title").textContent = `Active Alerts (${alerts.length})`;
  document.getElementById("alerts").innerHTML =
    alerts.join("") || `<li class="empty">No active alerts</li>`;
  document.getElementById("sensors").innerHTML = sensors.join("");
  document.getElementById("health").innerHTML =
    li(d.connected ? "ok" : "off", "Renode link", d.connected ? "connected" : "disconnected") +
    li(d.stale ? "crit" : "ok", "Display data", d.stale ? "STALE" : "live (4 Hz)");
}
setInterval(tick, 250);
tick();
</script>
</body>
</html>
"""

if __name__ == "__main__":
    import logging
    logging.getLogger("werkzeug").setLevel(logging.ERROR)   # hide per-request spam
    reader = demo_reader if "--demo" in sys.argv else renode_reader
    threading.Thread(target=reader, daemon=True).start()
    app.run(host="127.0.0.1", port=5000, debug=False)