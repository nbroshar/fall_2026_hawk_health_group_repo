"""
HawkHealth DISPLAY - Flask web page (Christian Sivongxay)

Reads the board's UART, picks out the [DISPLAY] lines,
and serves a live dashboard at http://localhost:5000 (opens it in your browser).

The page itself lives in templates/index.html, static/style.css and static/dashboard.js.

  python app.py                 # Renode: connect to its UART socket on localhost:3456
  python app.py --serial COM5   # real board: read the ST-LINK virtual COM port
  python app.py --demo          # no board at all, fake data (for working on the page)
"""
import argparse
import re
import socket
import threading
import time
import random
from collections import deque

from flask import Flask, jsonify, render_template, request

HOST, PORT = "localhost", 3456
HISTORY_S = 300          # keep 5 minutes for the trend graphs
STALE_S = 1.0            # no new reading for 1 s -> page shows LINK LOST
RATE_WINDOW_S = 5.0      # measure the refresh rate over the last 5 s

LINE_RE = re.compile(
    r"\[DISPLAY(?: STUB)?\] temp=(-?[\d.]+) C (\w+) \| "
    r"spo2=(-?[\d.]+)% (\w+) \| hr=(\d+) bpm (\w+)"
)

app = Flask(__name__)
lock = threading.Lock()
state = {"vitals": None, "last_rx": 0.0, "connected": False, "source": "Renode",
         "mode": None, "scenario": None}
MODE_RE = re.compile(r"\[DISPLAY\] mode: (demo|alert)")
STEP_RE = re.compile(r"\[DISPLAY\] stub scenario: (.+)")
link = {"send": None}      # writes to the board: socket or serial, set while connected
history = {k: deque() for k in ("temp", "hr", "spo2")}
rx_times = deque()       # arrival time of each [DISPLAY] reading, for the live Hz


def handle_line(line):
    mm = MODE_RE.search(line)
    if mm:
        with lock:
            state["mode"] = mm.group(1)
            state["scenario"] = "starting" if mm.group(1) == "demo" else None
        return
    sm = STEP_RE.search(line)
    if sm:
        with lock:
            state["scenario"] = sm.group(1).strip()
        return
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
        rx_times.append(now)
        while rx_times and now - rx_times[0] > RATE_WINDOW_S:
            rx_times.popleft()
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
                    link["send"] = s.sendall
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
            link["send"] = None
        print("[flask] waiting for Renode...")
        time.sleep(1)


def serial_reader(port, baud):
    """Read the real board over USB serial; reopen it if it's unplugged."""
    import serial   # pip install pyserial
    while True:
        try:
            with serial.Serial(port, baud, timeout=1) as ser:
                with lock:
                    state["connected"] = True
                    link["send"] = ser.write
                print(f"[flask] connected to board on {port} @ {baud}")
                while True:
                    raw = ser.readline()          # b"" on timeout, keep looping
                    if raw:
                        handle_line(raw.decode(errors="ignore"))
        except (serial.SerialException, OSError) as e:
            print(f"[flask] {port}: {e}")
        with lock:
            state["connected"] = False
            link["send"] = None
        print(f"[flask] waiting for board on {port}...")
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


def measured_rate():
    """Readings per second over the last RATE_WINDOW_S seconds (call with lock held)."""
    now = time.time()
    while rx_times and now - rx_times[0] > RATE_WINDOW_S:
        rx_times.popleft()
    if len(rx_times) < 2:
        return 0.0
    span = rx_times[-1] - rx_times[0]
    return round((len(rx_times) - 1) / span, 1) if span > 0 else 0.0


@app.route("/state")
def get_state():
    with lock:
        stale = (time.time() - state["last_rx"]) > STALE_S
        return jsonify({
            "vitals": state["vitals"],
            "stale": stale,
            "connected": state["connected"],
            "source": state["source"],
            "mode": state["mode"],
            "scenario": state["scenario"],
            "can_switch": link["send"] is not None,
            "history": {k: [v for _, v in h] for k, h in history.items()},
            "rate_hz": measured_rate(),
        })


@app.route("/mode", methods=["POST"])
def set_mode():
    """Dashboard switch: tell DisplayTask to play the test scenario or read ALERT."""
    mode = (request.get_json(silent=True) or {}).get("mode")
    if mode not in ("demo", "alert"):
        return jsonify({"ok": False, "error": "mode must be demo or alert"}), 400
    with lock:
        send = link["send"]
    if send is None:
        return jsonify({"ok": False, "error": "board not connected"}), 503
    try:
        send(b"D" if mode == "demo" else b"A")
    except OSError as e:
        return jsonify({"ok": False, "error": str(e)}), 503
    return jsonify({"ok": True})


@app.route("/")
def index():
    return render_template("index.html")



if __name__ == "__main__":
    import logging
    import webbrowser

    ap = argparse.ArgumentParser(description="HawkHealth DISPLAY web page")
    src = ap.add_mutually_exclusive_group()
    src.add_argument("--demo", action="store_true", help="fake data, no board")
    src.add_argument("--serial", metavar="PORT", help="real board, e.g. COM5")
    ap.add_argument("--baud", type=int, default=115200, help="serial baud rate")
    ap.add_argument("--no-browser", action="store_true", help="don't open the page")
    args = ap.parse_args()

    if args.demo:
        state["source"] = "Demo"
        reader, reader_args = demo_reader, ()
    elif args.serial:
        state["source"] = args.serial
        reader, reader_args = serial_reader, (args.serial, args.baud)
    else:
        reader, reader_args = renode_reader, ()

    logging.getLogger("werkzeug").setLevel(logging.ERROR)   # hide per-request spam
    threading.Thread(target=reader, args=reader_args, daemon=True).start()
    if not args.no_browser:
        threading.Timer(1.0, webbrowser.open, ["http://localhost:5000"]).start()
    app.run(host="127.0.0.1", port=5000, debug=False)