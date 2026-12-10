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