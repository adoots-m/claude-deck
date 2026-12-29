"""
Claude Deck helper  (Windows)
https://github.com/adoots-m/claude-deck

Runs in the system tray and connects a Claude Deck (Waveshare ESP32-S3-Touch-LCD-5
running the Claude Deck firmware) to your PC:
  - Finds the deck on USB by itself and sends it your panels (panels.json).
  - Follows the app in front: the deck switches to that app's panel.
  - Tapping a tile on the deck's Home screen opens (or brings forward) that app.
  - Meeting buttons: brings Teams/Zoom forward, presses the shortcut, returns you.
  - Keeps the deck's clock and "app is running" dots up to date.
  - Spotify: song, artist, progress, album art, shuffle/repeat (Windows media controls).
  - Claude Code: status chip, Approve/Deny and answer buttons on the deck (via hooks).
  - Teams: incoming call screen on the deck (Accept with video / audio, Decline).

Command line (all optional):
  ClaudeDeck.exe                 tray app (normal use)
  --console                      no tray icon, log in this window (python claude_deck.py --console)
  --install-hooks / --uninstall-hooks    connect / disconnect Claude Code
  --test-call "Name"             show the call screen (the app must be running)
  --watch-teams                  list Teams windows, to tune call detection
  --hook                         used by Claude Code itself
  --selftest                     check that everything the app needs is included
"""

import os
import sys

APP_NAME = "Claude Deck"
HELPER_VERSION = "v1.0.0"
FIRMWARE_WANTED = "v0.5"
REPO_URL = "https://github.com/adoots-m/claude-deck"
HOOK_PORT = 47421
HOOK_WAIT_SEC = 45          # a bit longer than the deck's own 30 s timeout


# ===================================================================== Claude Code hook mode
# Claude Code starts "ClaudeDeck.exe --hook" for every hook event. This part runs before the
# heavy imports below so it starts fast. It forwards the event to the running app and prints
# the app's answer. If the app isn't running it prints nothing: Claude Code carries on normally.
def _std_stream(write):
    s = sys.stdout if write else sys.stdin
    if s is not None:
        return s.buffer
    try:                       # windowed .exe: Python has no sys.stdin/stdout, use the raw handles
        import ctypes
        import msvcrt
        h = ctypes.windll.kernel32.GetStdHandle(-11 if write else -10)
        if not h or h == -1:
            return None
        fd = msvcrt.open_osfhandle(h, os.O_WRONLY if write else os.O_RDONLY)
        return os.fdopen(fd, "wb" if write else "rb", closefd=False)
    except Exception:
        return None


def run_hook():
    import json
    import socket
    try:
        src = _std_stream(False)
        raw = src.read().decode("utf-8", "replace") if src else ""
        event = json.loads(raw) if raw.strip() else {}
    except Exception:
        return
    if "--hook-selftest" in sys.argv:     # build check: can this .exe read stdin and write stdout?
        dst = _std_stream(True)
        if dst:
            dst.write(json.dumps({"selftest": "ok", "got": event.get("hook_event_name", "")}).encode("utf-8"))
            dst.flush()
        return
    buf = b""
    try:
        with socket.create_connection(("127.0.0.1", HOOK_PORT), timeout=0.5) as s:
            s.settimeout(HOOK_WAIT_SEC)
            s.sendall((json.dumps({"hook": event}) + "\n").encode("utf-8"))
            while b"\n" not in buf:
                chunk = s.recv(65536)
                if not chunk:
                    break
                buf += chunk
    except Exception:
        return             # app not running / timed out: stay silent
    try:
        out = json.loads(buf.decode("utf-8").strip() or "{}").get("output")
    except Exception:
        return
    if out:
        dst = _std_stream(True)
        if dst:
            dst.write(json.dumps(out).encode("utf-8"))
            dst.flush()


if __name__ == "__main__" and "--hook" in sys.argv:
    try:
        run_hook()
    except Exception:
        pass
    sys.exit(0)


# ===================================================================== everything else
import asyncio
import base64
import io
import json
import socket
import shutil
import subprocess
import threading
import time
from datetime import datetime

import serial
import serial.tools.list_ports

try:
    import psutil
    import win32api
    import win32con
    import win32gui
    import win32process
except ImportError:            # lets the file be imported and tested off Windows
    psutil = win32api = win32con = win32gui = win32process = None

FROZEN = getattr(sys, "frozen", False)
APP_DIR = os.path.dirname(os.path.abspath(sys.executable if FROZEN else __file__))
BUNDLE_DIR = getattr(sys, "_MEIPASS", APP_DIR)
DATA_DIR = os.path.join(os.environ.get("APPDATA") or os.path.expanduser("~"), "ClaudeDeck")
LOG_PATH = os.path.join(DATA_DIR, "helper.log")
DEFAULT_CONFIG = os.path.join(BUNDLE_DIR, "panels.json")


def config_path():
    """Installed app: %APPDATA%\\ClaudeDeck\\panels.json (copied from the default on first run).
    Running from source with a panels.json next to the script: use that one."""
    if not FROZEN and os.path.exists(os.path.join(APP_DIR, "panels.json")) and "--appdata" not in sys.argv:
        return os.path.join(APP_DIR, "panels.json")
    path = os.path.join(DATA_DIR, "panels.json")
    if not os.path.exists(path):
        os.makedirs(DATA_DIR, exist_ok=True)
        shutil.copyfile(DEFAULT_CONFIG, path)
    return path


BAUD = 115200
ESPRESSIF_VID = 0x303A
FOCUS_POLL_SEC = 0.25
RUNNING_POLL_SEC = 5.0
CONFIG_POLL_SEC = 1.5
CLOCK_SEC = 15.0

IGNORED_EXES = {"shellexperiencehost.exe", "searchhost.exe", "startmenuexperiencehost.exe",
                "lockapp.exe", "applicationframehost.exe", "textinputhost.exe"}

_log_lock = threading.Lock()
_log_file = None
STATUS = {"text": "Looking for the deck...", "connected": False}   # shown in the tray menu


def _open_log():
    global _log_file
    try:
        os.makedirs(DATA_DIR, exist_ok=True)
        if os.path.exists(LOG_PATH) and os.path.getsize(LOG_PATH) > 1_000_000:
            os.replace(LOG_PATH, LOG_PATH + ".old")
        _log_file = open(LOG_PATH, "a", encoding="utf-8")
    except OSError:
        _log_file = None


def log(msg):
    line = f"[{datetime.now():%H:%M:%S}] {msg}"
    with _log_lock:
        if sys.stdout is not None:
            try:
                print(line, flush=True)
            except Exception:
                pass
        if _log_file:
            try:
                _log_file.write(f"{datetime.now():%Y-%m-%d} {line}\n")
                _log_file.flush()
            except Exception:
                pass


def set_status(text, connected):
    STATUS["text"], STATUS["connected"] = text, connected
    if TRAY:
        TRAY.refresh()


TRAY = None     # the tray icon (None in --console mode)


# ===================================================================== config
class Config:
    def __init__(self, path):
        self.path = path
        self.mtime = 0
        self.data = {"decks": []}

    def load(self):
        """Reload if the file changed. Returns True if a new valid config was loaded."""
        try:
            m = os.path.getmtime(self.path)
        except OSError:
            return False
        if m == self.mtime:
            return False
        self.mtime = m
        try:
            with open(self.path, encoding="utf-8") as f:
                data = json.load(f)
            if not isinstance(data.get("decks"), list):
                raise ValueError("needs a \"decks\" list")
        except Exception as e:  # keep the old config on a typo
            log(f"panels.json has an error, keeping the previous version: {e}")
            return False
        self.data = data
        log(f"Loaded panels.json ({len(data['decks'])} decks)")
        return True

    def decks(self):
        return self.data.get("decks", [])

    def deck(self, deck_id):
        return next((d for d in self.decks() if d.get("id") == deck_id), None)

    def deck_for(self, exe, title):
        exe = (exe or "").lower()
        for d in self.decks():
            if exe and exe in [m.lower() for m in d.get("match", [])]:
                return d["id"]
        for d in self.decks():
            if title and any(t.lower() in title.lower() for t in d.get("title_match", [])):
                return d["id"]
        return self.data.get("fallback")


# ===================================================================== Windows helpers
def foreground():
    """(hwnd, exe, title) of the window in front, or (None, None, None)."""
    hwnd = win32gui.GetForegroundWindow()
    if not hwnd:
        return None, None, None
    title = win32gui.GetWindowText(hwnd)
    try:
        _, pid = win32process.GetWindowThreadProcessId(hwnd)
        exe = psutil.Process(pid).name()
    except (psutil.NoSuchProcess, psutil.AccessDenied, ValueError):
        exe = None
    if exe and exe.lower() in IGNORED_EXES:
        return None, None, None
    return hwnd, exe, title


def windows_of(exes, untitled=False):
    """Visible top-level windows belonging to any of the given program names."""
    want = {e.lower() for e in exes}
    found = []

    def cb(hwnd, _):
        if not win32gui.IsWindowVisible(hwnd) or not (untitled or win32gui.GetWindowText(hwnd)):
            return True
        try:
            _, pid = win32process.GetWindowThreadProcessId(hwnd)
            if psutil.Process(pid).name().lower() in want:
                found.append(hwnd)
        except (psutil.NoSuchProcess, psutil.AccessDenied):
            pass
        return True

    win32gui.EnumWindows(cb, None)
    return found


def bring_forward(hwnd):
    """Windows only lets the active app change focus; a tap of Alt unlocks it."""
    try:
        if win32gui.IsIconic(hwnd):
            win32gui.ShowWindow(hwnd, win32con.SW_RESTORE)
        win32api.keybd_event(win32con.VK_MENU, 0, 0, 0)
        win32api.keybd_event(win32con.VK_MENU, 0, win32con.KEYEVENTF_KEYUP, 0)
        win32gui.SetForegroundWindow(hwnd)
        return True
    except Exception as e:
        log(f"Could not bring window forward: {e}")
        return False


VK = {"CTRL": 0x11, "CONTROL": 0x11, "SHIFT": 0x10, "ALT": 0x12, "GUI": 0x5B, "WIN": 0x5B,
      "ESC": 0x1B, "ENTER": 0x0D, "RETURN": 0x0D, "TAB": 0x09, "SPACE": 0x20, "BACKSPACE": 0x08,
      "DELETE": 0x2E, "DEL": 0x2E, "UP": 0x26, "DOWN": 0x28, "LEFT": 0x25, "RIGHT": 0x27,
      "HOME": 0x24, "END": 0x23, "PGUP": 0x21, "PGDN": 0x22,
      **{f"F{i}": 0x6F + i for i in range(1, 13)}}


def vk_of(token):
    t = token.upper()
    if t in VK:
        return VK[t]
    if len(token) == 1:
        if token.isalnum():
            return ord(t)
        code = win32api.VkKeyScan(token)   # punctuation on the current keyboard layout
        if code != -1:
            return code & 0xFF
    return None


def press_combo(spec):
    """Same format as the deck: 'CTRL+SHIFT+M', combos separated by commas."""
    for combo in spec.split(","):
        parts = [p for p in combo.split("+") if p] or ([] if combo != "+" else ["+"])
        codes = [vk_of(p) for p in parts]
        if None in codes:
            log(f"Unknown key in '{spec}'")
            return False
        for c in codes:
            win32api.keybd_event(c, 0, 0, 0)
        time.sleep(0.03)
        for c in reversed(codes):
            win32api.keybd_event(c, 0, win32con.KEYEVENTF_KEYUP, 0)
        time.sleep(0.05)
    return True


def launch(target):
    """Open an app, URL or URI like 'spotify:' or 'https://chatgpt.com'."""
    try:
        if "://" in target or target.endswith(":"):
            os.startfile(target)
        elif shutil.which(target):
            subprocess.Popen([shutil.which(target)], close_fds=True)
        else:
            subprocess.Popen(f'start "" "{target}"', shell=True)
        return True
    except Exception as e:
        log(f"Could not open {target}: {e}")
        return False


def running_exes():
    names = set()
    for p in psutil.process_iter(["name"]):
        n = p.info.get("name")
        if n:
            names.add(n.lower())
    return names


# ===================================================================== Teams incoming calls
CALL_POLL_SEC = 0.5
DEFAULT_TEAMS_CALL = {
    "exes": ["ms-teams.exe", "ms-teams_modulehost.exe", "teams.exe"],
    "title_patterns": ["incoming call", "is calling", "calling you"],
    "accept_video": "CTRL+SHIFT+A", "accept_audio": "CTRL+SHIFT+S", "decline": "CTRL+SHIFT+D",
    "ring_seconds": 60,
    # New Teams rings in a small always-on-top window titled just "Microsoft Teams"
    "popup": {"title": "Microsoft Teams", "topmost": True, "max_width": 600, "max_height": 450},
}


def is_call_popup(hwnd, title, popup):
    """The small always-on-top window Teams shows while a call rings."""
    if not popup or title.strip().lower() != str(popup.get("title", "")).strip().lower():
        return False
    try:
        if popup.get("topmost", True):
            ex = win32gui.GetWindowLong(hwnd, win32con.GWL_EXSTYLE)
            if not ex & win32con.WS_EX_TOPMOST:
                return False
        l, t, r, b = win32gui.GetWindowRect(hwnd)
    except Exception:
        return False
    w, h = r - l, b - t
    return 0 < w <= int(popup.get("max_width", 600)) and 0 < h <= int(popup.get("max_height", 450))


def find_call_window(c):
    """(hwnd, title) of a ringing Teams call window, else (None, None)."""
    pats = [p.lower() for p in c.get("title_patterns", []) if p]
    popup = c.get("popup")
    for hwnd in windows_of(c.get("exes", [])):
        title = win32gui.GetWindowText(hwnd)
        if any(p in title.lower() for p in pats) or is_call_popup(hwnd, title, popup):
            return hwnd, title
    return None, None


def read_caller(hwnd):
    """Read 'Name is calling you' from inside the call window (needs: pip install uiautomation)."""
    try:
        import uiautomation as auto
    except ImportError:
        return ""
    texts = []
    try:
        with auto.UIAutomationInitializerInThread():
            root = auto.ControlFromHandle(hwnd)
            for ctl, _ in auto.WalkControl(root, maxDepth=30):
                name = (ctl.Name or "").strip()
                if name and name not in texts:
                    texts.append(name)
                if len(texts) > 300:
                    break
    except Exception:
        return ""
    return caller_from_texts(texts)


CALL_BUTTON_WORDS = {   # words in the pop-up's button names, checked in order
    "video": [["video"]],
    "audio": [["audio"], ["voice"], ["accept"], ["answer"]],
    "decline": [["decline"], ["reject"], ["dismiss"]],
}


def pick_call_button(names, action):
    """Index of the pop-up button to press for an action, or None."""
    low = [n.lower() for n in names]
    for words in CALL_BUTTON_WORDS.get(action, []):
        for i, n in enumerate(low):
            if all(w in n for w in words):
                if action == "audio" and "video" in n:
                    continue
                if action != "decline" and any(w in n for w in ("decline", "reject")):
                    continue
                return i
    return None


def click_call_button(hwnd, action):
    """Press Accept/Decline inside the Teams pop-up (needs: pip install uiautomation).
    Returns the button name pressed, or None."""
    try:
        import uiautomation as auto
    except ImportError:
        return None
    try:
        with auto.UIAutomationInitializerInThread():
            root = auto.ControlFromHandle(hwnd)
            buttons = [c for c, _ in auto.WalkControl(root, maxDepth=30)
                       if c.ControlTypeName == "ButtonControl"]
            names = [(b.Name or "").strip() for b in buttons]
            log(f"  Teams pop-up buttons: {names}")
            i = pick_call_button(names, action)
            if i is None:
                return None
            btn = buttons[i]
            try:
                btn.GetInvokePattern().Invoke()
            except Exception:
                btn.Click(simulateMove=False)
            return names[i]
    except Exception as e:
        log(f"  Couldn't press the pop-up button: {e}")
        return None


def caller_from_texts(texts):
    for i, t in enumerate(texts):
        low = t.lower()
        if "is calling" in low:
            before = t[:low.index("is calling")].strip(" ,.:-")
            if before:
                return before[:60]
            if i > 0 and len(texts[i - 1]) <= 60:
                return texts[i - 1]
    return ""


def caller_name(title):
    """Best guess at the caller's name from a call window title."""
    import re
    t = re.sub(r"\s*[|\-]\s*Microsoft Teams.*$", "", title or "", flags=re.I).strip()
    for rx in (r"^(.+?)\s+is calling", r"^(.+?)\s+calling you", r"incoming (?:video |audio )?call from\s+(.+)$",
               r"^incoming (?:video |audio )?call[:\s-]+(.+)$", r"^(.+?)\s*[-:]\s*incoming"):
        m = re.search(rx, t, flags=re.I)
        if m:
            return m.group(1).strip(" .:-")
    return ""


def pretty_keys(spec):
    return "+".join(p.capitalize() if len(p) > 1 else p.upper() for p in (spec or "").split("+"))


def watch_teams():
    """Print every visible Teams window when the list changes (to tune title_patterns)."""
    cfg = Config(config_path())
    cfg.load()
    c = dict(DEFAULT_TEAMS_CALL)
    c.update((cfg.data.get("calls") or {}).get("teams") or {})
    log("Watching Teams windows. Have someone call you, then copy what appears here. Ctrl+C to stop.")
    last = None
    while True:
        rows = []
        for hwnd in windows_of(c["exes"], untitled=True):
            try:
                l, t, r, b = win32gui.GetWindowRect(hwnd)
                ex = win32gui.GetWindowLong(hwnd, win32con.GWL_EXSTYLE)
                top = "topmost" if ex & win32con.WS_EX_TOPMOST else "normal"
                rows.append(f"  '{win32gui.GetWindowText(hwnd)}'  class={win32gui.GetClassName(hwnd)}  "
                            f"size={r - l}x{b - t}  {top}")
            except Exception:
                pass
        rows.sort()
        if rows != last:
            log(f"{len(rows)} Teams window(s):")
            for r_ in rows:
                print(r_, flush=True)
            hwnd, title = find_call_window(c)
            print(f"  -> call detected: '{title}'" if hwnd else "  -> no call detected", flush=True)
            last = rows
        time.sleep(1)


def send_test_call(name):
    try:
        with socket.create_connection(("127.0.0.1", HOOK_PORT), timeout=1) as s:
            s.sendall((json.dumps({"test_call": name or "Test Caller"}) + "\n").encode("utf-8"))
            print(s.recv(1024).decode("utf-8", "replace").strip() or "sent")
    except OSError:
        print("Claude Deck isn't running. Start it first, then run this again.")


# ===================================================================== deck link
class Deck:
    def __init__(self, ser):
        self.ser = ser
        self.lock = threading.Lock()
        self.alive = True
        self.fw = "?"

    def send(self, obj):
        data = (json.dumps(obj, ensure_ascii=False, separators=(",", ":")) + "\n").encode("utf-8")
        with self.lock:
            # pace big messages (the config) so the deck's USB buffer never overflows
            for i in range(0, len(data), 2048):
                self.ser.write(data[i:i + 2048])
                if len(data) > 2048:
                    time.sleep(0.02)


def probe(port_name):
    """Open a port and ask 'PING'. Returns (serial, firmware version) or None."""
    try:
        ser = serial.Serial(port_name, BAUD, timeout=0.3, write_timeout=2)
    except (serial.SerialException, OSError):
        return None
    try:
        try:
            ser.dtr = True
        except (serial.SerialException, OSError):
            pass
        time.sleep(0.2)
        ser.reset_input_buffer()
        ser.write(b"PING\n")
        deadline = time.time() + 1.5
        while time.time() < deadline:
            line = ser.readline().decode("utf-8", "replace").strip()
            if line.startswith("PONG"):
                parts = line.split(maxsplit=1)
                return ser, (parts[1] if len(parts) > 1 else "?")
        ser.close()
    except (serial.SerialException, OSError):
        try:
            ser.close()
        except Exception:
            pass
    return None


def find_deck():
    ports = list(serial.tools.list_ports.comports())
    esp = [p for p in ports if p.vid == ESPRESSIF_VID]
    for p in esp or ports:
        found = probe(p.device)
        if found:
            ser, fw = found
            log(f"Connected to Claude Deck {fw} on {p.device}")
            set_status(f"Connected to the deck ({fw}, {p.device})", True)
            if not fw.startswith(FIRMWARE_WANTED) and fw != "?":
                log(f"This helper is made for deck firmware {FIRMWARE_WANTED}. Please flash the new firmware.")
            d = Deck(ser)
            d.fw = fw
            return d
    return None


# ===================================================================== the session
class Session:
    def __init__(self, deck, cfg):
        self.deck = deck
        self.cfg = cfg
        self.last_deck = None
        self.last_running = None
        self.last_clock = None
        self.call = None             # {"id", "hwnd", "title", "test", "until"} while a call rings
        self.next_call_id = 1
        self.next_call_check = 0.0
        self.ignore_hwnd = None      # a call window we already handled (it can linger a moment)

    # ---- PC -> deck
    def push_all(self):
        self.deck.send({"t": "config", "data": self.cfg.data})
        self.deck.send({"t": "info", "helper": HELPER_VERSION})
        self.last_deck = self.last_running = self.last_clock = None
        self.tick_clock(force=True)
        self.push_live()

    def tick_clock(self, force=False):
        hm = datetime.now().strftime("%H:%M")
        if force or hm != self.last_clock:
            self.deck.send({"t": "time", "hm": hm})
            self.last_clock = hm

    def tick_focus(self):
        hwnd, exe, title = foreground()
        if not hwnd:
            return
        deck_id = self.cfg.deck_for(exe, title)
        if deck_id and deck_id != self.last_deck:
            self.deck.send({"t": "show", "deck": deck_id})
            log(f"Active app: {exe or title} -> {deck_id} panel")
            self.last_deck = deck_id

    def tick_running(self):
        names = running_exes()
        ids = sorted(d["id"] for d in self.cfg.decks()
                     if any(m.lower() in names for m in d.get("match", [])))
        if ids != self.last_running:
            self.deck.send({"t": "running", "ids": ids})
            self.last_running = ids

    def toast(self, text):
        self.deck.send({"t": "toast", "text": text})

    def push_live(self):
        """Things the deck forgets when it restarts."""
        if CLAUDE.state is not None:
            self.deck.send({"t": "claude", "state": CLAUDE.state})
        SPOTIFY.resend(self)

    # ---- deck -> PC
    def handle(self, msg):
        t = msg.get("t")
        if t == "hello":                       # deck (re)started: send everything again
            log(f"Deck says hello (firmware {msg.get('fw')})")
            self.push_all()
        elif t == "btn":
            log(f"Button: {msg.get('deck')} / {msg.get('label')}")
        elif t == "open":
            self.open_deck_app(msg.get("deck"))
        elif t == "act":
            self.run_helper_action(msg.get("deck"), msg.get("btn"))
        elif t == "media":
            SPOTIFY.command(msg.get("cmd"))
        elif t == "answer":
            CLAUDE.answer(msg.get("id"), msg.get("choice"))
        elif t == "call_action":
            self.call_action(msg.get("id"), msg.get("action"))

    def open_deck_app(self, deck_id):
        d = self.cfg.deck(deck_id)
        if not d:
            return
        wins = windows_of(d.get("match", []))
        if wins:
            bring_forward(wins[0])
            log(f"Brought {d.get('name')} forward")
        elif d.get("open"):
            if launch(d["open"]):
                log(f"Opened {d.get('name')}")
        else:
            self.toast(f"{d.get('name')} isn't running")

    def run_helper_action(self, deck_id, btn):
        d = self.cfg.deck(deck_id)
        try:
            b = d["buttons"][int(btn)]
        except (TypeError, KeyError, IndexError, ValueError):
            log(f"Unknown button {deck_id}/{btn}")
            return
        act = b.get("helper") or {}
        if "keys" in act:
            prev, _, _ = foreground()
            targets = windows_of(act.get("focus", [])) if act.get("focus") else []
            if act.get("focus") and not targets:
                self.toast(f"No {d.get('name', 'app')} window open")
                return
            if targets:
                bring_forward(targets[0])
                time.sleep(0.15)
            press_combo(act["keys"])
            log(f"{d.get('name')}: {b.get('label')} ({act['keys']})")
            if prev and targets and prev != targets[0]:
                time.sleep(0.15)
                bring_forward(prev)

    # ---- incoming calls (Teams)
    def call_cfg(self):
        c = dict(DEFAULT_TEAMS_CALL)
        c.update((self.cfg.data.get("calls") or {}).get("teams") or {})
        return c

    def start_call(self, hwnd, title, test=False):
        c = self.call_cfg()
        cid = self.next_call_id
        self.next_call_id += 1
        ring = int(c.get("ring_seconds", 60))
        name = caller_name(title) if not test else title
        self.call = {"id": cid, "hwnd": hwnd, "title": title, "test": test, "until": time.time() + ring}
        hints = {"video": pretty_keys(c["accept_video"]), "audio": pretty_keys(c["accept_audio"]),
                 "decline": pretty_keys(c["decline"])}
        msg = {"t": "call", "id": cid, "app": "teams", "from": name, "ring": ring, "hints": hints}
        self.deck.send(msg)
        log(f"Teams call from {name or 'someone'}" + (" (test)" if test else "") + " -> shown on the deck")
        if not name and hwnd:
            threading.Thread(target=self._fill_caller, args=(msg, hwnd), daemon=True).start()

    def _fill_caller(self, msg, hwnd):
        time.sleep(0.4)                       # let the window finish drawing
        name = read_caller(hwnd)
        if name and self.call and self.call["id"] == msg["id"]:
            self.deck.send(dict(msg, **{"from": name}))
            log(f"Caller: {name}")

    def end_call(self, why):
        if self.call:
            self.deck.send({"t": "call_end", "id": self.call["id"]})
            log(f"Teams call screen closed ({why})")
        self.call = None

    def tick_calls(self, now):
        if self.call and self.call["test"]:
            if now > self.call["until"]:
                self.end_call("nobody tapped")
            return
        hwnd, title = find_call_window(self.call_cfg())
        if not hwnd:
            self.ignore_hwnd = None
        if hwnd and not self.call and hwnd != self.ignore_hwnd:
            self.start_call(hwnd, title)
        elif self.call and not hwnd:
            self.end_call("call answered or stopped ringing")
        elif self.call and now > self.call["until"]:
            self.ignore_hwnd = self.call["hwnd"]     # leave the window alone, just stop showing it
            self.end_call("rang too long")

    def call_action(self, cid, action):
        log(f"Deck: call button '{action}' tapped (call {cid})")
        if not self.call or self.call["id"] != cid:
            log(f"  ignored: the call on the deck ({cid}) isn't the one ringing "
                f"({self.call['id'] if self.call else 'none'})")
            return
        c = self.call_cfg()
        keys = {"video": c["accept_video"], "audio": c["accept_audio"], "decline": c["decline"]}.get(action)
        call, self.call = self.call, None
        self.ignore_hwnd = call["hwnd"]
        if call["test"]:
            log(f"Test call: you tapped '{action}' on the deck (no keys pressed)")
            return
        if not keys:
            return
        prev, _, _ = foreground()
        pressed = click_call_button(call["hwnd"], action) if call["hwnd"] else None
        if pressed:
            log(f"Teams call: {action} (pressed '{pressed}' in the pop-up)")
        else:
            bring_forward(call["hwnd"])
            time.sleep(0.2)
            press_combo(keys)
            log(f"Teams call: {action} ({keys})")
        if action == "decline" and prev and prev != call["hwnd"]:
            time.sleep(0.2)
            bring_forward(prev)

    def reader(self):
        buf = b""
        while self.deck.alive:
            try:
                chunk = self.deck.ser.read(512)
            except (serial.SerialException, OSError):
                self.deck.alive = False
                return
            if not chunk:
                continue
            buf += chunk
            while b"\n" in buf:
                raw, buf = buf.split(b"\n", 1)
                line = raw.decode("utf-8", "replace").strip()
                if line.startswith("{"):
                    try:
                        msg = json.loads(line)
                    except json.JSONDecodeError:
                        continue
                    threading.Thread(target=self.handle, args=(msg,), daemon=True).start()
                elif line and not line.startswith("PONG"):
                    log(f"Deck: {line}")

    def run(self):
        global CURRENT
        CURRENT = self
        threading.Thread(target=self.reader, daemon=True).start()
        self.push_all()
        next_running = next_cfg = next_clock = 0.0
        try:
            while self.deck.alive and not PAUSED.is_set() and not QUIT.is_set():
                now = time.time()
                if now >= next_cfg:
                    if self.cfg.load():
                        self.push_all()
                    next_cfg = now + CONFIG_POLL_SEC
                self.tick_focus()
                if now >= next_running:
                    self.tick_running()
                    next_running = now + RUNNING_POLL_SEC
                if now >= next_clock:
                    self.tick_clock()
                    next_clock = now + CLOCK_SEC
                if now >= self.next_call_check:
                    self.tick_calls(now)
                    self.next_call_check = now + CALL_POLL_SEC
                time.sleep(FOCUS_POLL_SEC)
        except (serial.SerialException, OSError):
            pass
        finally:
            CURRENT = None
            CLAUDE.cancel_all()
            self.deck.alive = False
            try:
                self.deck.ser.close()
            except Exception:
                pass
        log("Deck disconnected. Looking for it again...")
        set_status("Looking for the deck...", False)


# ===================================================================== Claude Code bridge
CURRENT = None          # the live Session (None when the deck isn't connected)

DEFAULT_GUARD = {"timeout_seconds": 30, "max_detail_chars": 140, "max_question_chars": 120,
                 "max_options": 4, "max_option_chars": 25}


def tool_detail(tool, inp):
    """The one line a person needs to judge a request."""
    inp = inp or {}
    for key in ("command", "file_path", "url", "query", "path", "pattern"):
        if isinstance(inp.get(key), str) and inp[key].strip():
            return inp[key].strip()
    return json.dumps(inp, ensure_ascii=False)[:400]


STATE_NAMES = {"": "no session", "ready": "ready", "working": "working",
               "waiting": "needs you", "approval": "waiting for approval"}


class ClaudeBridge:
    def __init__(self):
        self.state = None
        self.lock = threading.Lock()
        self.next_id = 1
        self.pending = None          # (id, threading.Event, [choice])

    def guard(self):
        g = dict(DEFAULT_GUARD)
        if CURRENT:
            g.update(CURRENT.cfg.data.get("claude", {}))
        return g

    def set_state(self, state):
        if state != self.state:
            log(f"Claude status: {STATE_NAMES.get(state, state)}")
        self.state = state
        if CURRENT:
            CURRENT.deck.send({"t": "claude", "state": state})

    def notice(self, text, icon="info"):
        if CURRENT:
            CURRENT.deck.send({"t": "ask", "kind": "notice", "text": text, "icon": icon})

    def ask(self, msg, timeout):
        """Show a permission/question overlay and wait for a tap. Returns choice or None."""
        if not CURRENT:
            return None
        with self.lock:
            if self.pending:                 # one at a time; the terminal handles extras
                return None
            ask_id = self.next_id
            self.next_id += 1
            done = threading.Event()
            box = [None]
            self.pending = (ask_id, done, box)
        try:
            CURRENT.deck.send(dict(msg, t="ask", id=ask_id, timeout=timeout))
            done.wait(timeout + 1)
            if not done.is_set() and CURRENT:
                CURRENT.deck.send({"t": "ask_close", "id": ask_id})
            return box[0]
        finally:
            with self.lock:
                self.pending = None

    def answer(self, ask_id, choice):
        with self.lock:
            if self.pending and self.pending[0] == ask_id:
                c = choice if isinstance(choice, int) and choice >= 0 else None
                self.pending[2][0] = c
                self.pending[1].set()

    def cancel_all(self):
        with self.lock:
            if self.pending:
                self.pending[1].set()

    # ---- one hook event in, optional Claude Code output back
    def handle_hook(self, ev):
        name = ev.get("hook_event_name", "")
        g = self.guard()
        timeout = int(g["timeout_seconds"])
        if name == "SessionStart":
            self.set_state("ready")
        elif name == "SessionEnd":
            self.set_state("")
        elif name == "UserPromptSubmit":
            self.set_state("working")
        elif name in ("Stop", "StopFailure"):
            self.set_state("ready")
        elif name == "Notification":
            kind = ev.get("notification_type", "")
            if kind in ("idle_prompt", "agent_needs_input", "elicitation_dialog"):
                self.set_state("waiting")
            elif kind == "permission_prompt":
                self.set_state("approval")
        elif name == "PermissionRequest":
            return self.on_permission(ev, g, timeout)
        elif name == "PreToolUse" and ev.get("tool_name") == "AskUserQuestion":
            return self.on_question(ev, g, timeout)
        return None

    def on_permission(self, ev, g, timeout):
        tool = ev.get("tool_name", "Tool")
        if tool == "AskUserQuestion":
            return None                      # handled as a question
        detail = tool_detail(tool, ev.get("tool_input"))
        self.set_state("approval")
        if len(detail) > g["max_detail_chars"]:
            log(f"Claude: {tool} request too long for the deck -> terminal")
            self.notice("Long request - review it in the terminal", "shield-alert")
            return None
        log(f"Claude asks to run {tool}: {detail}")
        choice = self.ask({"kind": "permission", "tool": tool, "detail": detail}, timeout)
        self.set_state("working")
        if choice is None:
            log("Claude: no tap on the deck -> terminal")
            return None
        behavior = "allow" if choice == 0 else "deny"
        log(f"Claude: {tool} {behavior} (from deck)")
        decision = {"behavior": behavior}
        if behavior == "deny":
            decision["message"] = "Denied from the Claude Deck."
        return {"hookSpecificOutput": {"hookEventName": "PermissionRequest", "decision": decision}}

    def on_question(self, ev, g, timeout):
        inp = ev.get("tool_input") or {}
        qs = inp.get("questions") or []
        reason = None
        if len(qs) != 1:
            reason = "several questions"
        else:
            q = qs[0]
            opts = q.get("options") or []
            if q.get("multiSelect"):
                reason = "multi-select"
            elif len(q.get("question", "")) > g["max_question_chars"]:
                reason = "question too long"
            elif not 1 <= len(opts) <= g["max_options"]:
                reason = "too many options"
            elif any(len(o.get("label", "")) > g["max_option_chars"] for o in opts):
                reason = "option text too long"
        self.set_state("waiting")
        if reason:
            log(f"Claude question kept in the terminal ({reason})")
            self.notice("Claude has a question - check the terminal", "message-circle-question")
            return None
        q = qs[0]
        labels = [o.get("label", "") for o in q["options"]]
        log(f"Claude asks: {q['question']} {labels}")
        choice = self.ask({"kind": "question", "question": q["question"], "options": labels}, timeout)
        self.set_state("working")
        if choice is None or choice >= len(labels):
            log("Claude: no answer on the deck -> terminal")
            return None
        log(f"Claude: answered '{labels[choice]}' from deck")
        return {"hookSpecificOutput": {
            "hookEventName": "PreToolUse",
            "permissionDecision": "allow",
            "updatedInput": {"questions": qs, "answers": {q["question"]: labels[choice]}}}}


CLAUDE = ClaudeBridge()


def hook_server():
    """Tiny local server that "ClaudeDeck.exe --hook" talks to (this PC only)."""
    srv = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
    srv.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    try:
        srv.bind(("127.0.0.1", HOOK_PORT))
    except OSError as e:
        log(f"Claude hooks disabled: port {HOOK_PORT} busy ({e}). Is another helper running?")
        return
    srv.listen(8)

    def serve(conn):
        with conn:
            conn.settimeout(5)
            buf = b""
            try:
                while b"\n" not in buf:
                    chunk = conn.recv(65536)
                    if not chunk:
                        return
                    buf += chunk
                req = json.loads(buf.decode("utf-8"))
                ev = req.get("hook", {})
            except Exception:
                return
            if "test_call" in req:
                if CURRENT:
                    CURRENT.start_call(None, str(req["test_call"])[:60], test=True)
                    reply = "Test call sent to the deck."
                else:
                    reply = "The deck isn't connected to the helper."
                try:
                    conn.sendall((reply + "\n").encode("utf-8"))
                except OSError:
                    pass
                return
            try:
                out = CLAUDE.handle_hook(ev)
            except Exception as e:
                log(f"Claude hook error: {e}")
                out = None
            try:
                conn.sendall((json.dumps({"output": out} if out else {}) + "\n").encode("utf-8"))
            except OSError:
                pass

    while True:
        conn, _ = srv.accept()
        threading.Thread(target=serve, args=(conn,), daemon=True).start()


# ===================================================================== hook installer
HOOK_EVENTS = [  # (event, matcher or None, timeout seconds)
    ("SessionStart", None, 5), ("SessionEnd", None, 5), ("UserPromptSubmit", None, 5),
    ("Stop", None, 5), ("Notification", None, 5),
    ("PermissionRequest", None, 40), ("PreToolUse", "AskUserQuestion", 40),
]


def settings_path():
    return os.path.join(os.path.expanduser("~"), ".claude", "settings.json")


def hook_command():
    """How Claude Code should start the hook: this .exe, or python + this script."""
    if FROZEN:
        return sys.executable, ["--hook"]
    return sys.executable, [os.path.abspath(__file__), "--hook"]


def _is_ours(h):
    text = " ".join([h.get("command", "")] + [str(a) for a in h.get("args", [])]).lower()
    return "deck_hook.py" in text or ("--hook" in text and ("claudedeck" in text or "claude_deck" in text))


def _read_settings():
    path = settings_path()
    if not os.path.exists(path):
        return path, "", {}
    with open(path, encoding="utf-8") as f:
        text = f.read()
    return path, text, (json.loads(text) if text.strip() else {})


def hooks_state():
    """'off', 'on' (pointing at this app) or 'stale' (pointing at an old copy)."""
    try:
        _, _, data = _read_settings()
    except Exception:
        return "off"
    cmd, args = hook_command()
    found = [h for groups in (data.get("hooks") or {}).values() for g in groups
             for h in g.get("hooks", []) if _is_ours(h)]
    if not found:
        return "off"
    ok = all(h.get("command") == cmd and h.get("args") == args for h in found) and \
        len({e for e, _, _ in HOOK_EVENTS}) <= len(found)
    return "on" if ok else "stale"


def edit_hooks(install):
    if not install and hooks_state() == "off":
        log("Claude Code isn't connected - nothing to remove")
        return
    path, text, data = _read_settings()
    os.makedirs(os.path.dirname(path), exist_ok=True)
    if text:
        backup = f"{path}.bak-{datetime.now():%Y%m%d-%H%M%S}"
        with open(backup, "w", encoding="utf-8") as f:
            f.write(text)
        log(f"Backed up your Claude Code settings to {backup}")
    hooks = data.setdefault("hooks", {})
    for event in list(hooks.keys()):            # remove any previous Claude Deck entries
        groups = [g for g in hooks.get(event, []) if not any(_is_ours(h) for h in g.get("hooks", []))]
        if groups:
            hooks[event] = groups
        else:
            hooks.pop(event, None)
    if install:
        cmd, args = hook_command()
        for event, matcher, timeout in HOOK_EVENTS:
            group = {"hooks": [{"type": "command", "command": cmd, "args": args, "timeout": timeout}]}
            if matcher:
                group["matcher"] = matcher
            hooks.setdefault(event, []).append(group)
    if not hooks:
        data.pop("hooks", None)
    with open(path, "w", encoding="utf-8") as f:
        json.dump(data, f, indent=2)
    log(("Connected Claude Code" if install else "Disconnected Claude Code") + f" ({path})")
    if install:
        log("Restart Claude Code (or open /hooks once) so it picks this up.")


# ===================================================================== Spotify (Windows media controls)
ART_SIZE = 200
ART_CHUNK = 3072


def to_rgb565(img_bytes):
    from PIL import Image
    im = Image.open(io.BytesIO(img_bytes)).convert("RGB")
    w, h = im.size
    side = min(w, h)
    im = im.crop(((w - side) // 2, (h - side) // 2, (w + side) // 2, (h + side) // 2))
    im = im.resize((ART_SIZE, ART_SIZE), Image.LANCZOS)
    out = bytearray()
    px = im.tobytes()
    for i in range(0, len(px), 3):
        r, g, b = px[i], px[i + 1], px[i + 2]
        c = ((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3)
        out += bytes((c & 0xFF, c >> 8))      # little-endian, as the deck expects
    return bytes(out)


def art_messages(art_id, rgb565):
    n = (len(rgb565) + ART_CHUNK - 1) // ART_CHUNK
    for i in range(n):
        piece = rgb565[i * ART_CHUNK:(i + 1) * ART_CHUNK]
        yield {"t": "art", "id": art_id, "w": ART_SIZE, "h": ART_SIZE, "i": i, "n": n,
               "d": base64.b64encode(piece).decode("ascii")}


class SpotifyWatcher:
    def __init__(self):
        self.state = {"title": ""}
        self.art = None              # (art_id, rgb565 bytes)
        self.art_key = None
        self.art_id = 0
        self.loop = None
        self.session = None
        self.last_sent = None
        self.last_sent_at = 0

    def start(self):
        threading.Thread(target=self._thread, daemon=True).start()

    def _thread(self):
        try:
            from winrt.windows.media.control import \
                GlobalSystemMediaTransportControlsSessionManager as Manager  # noqa: F401
        except Exception:
            log("Spotify info is off (Windows media controls not available)." if FROZEN else
                "Spotify info is off. To turn it on: pip install -r requirements.txt")
            return
        try:
            asyncio.run(self._main())
        except Exception as e:
            log(f"Spotify watcher stopped: {e}")

    async def _main(self):
        from winrt.windows.media.control import GlobalSystemMediaTransportControlsSessionManager as Manager
        self.loop = asyncio.get_running_loop()
        mgr = await Manager.request_async()
        while True:
            try:
                await self._poll(mgr)
            except Exception as e:
                log(f"Spotify read error: {e}")
            await asyncio.sleep(1.0)

    async def _poll(self, mgr):
        sess = None
        for s in mgr.get_sessions():
            if "spotify" in (s.source_app_user_model_id or "").lower():
                sess = s
                break
        self.session = sess
        if not sess:
            self._publish({"title": ""})
            return
        props = await sess.try_get_media_properties_async()
        info = sess.get_playback_info()
        tl = sess.get_timeline_properties()
        playing = int(info.playback_status) == 4
        pos = tl.position.total_seconds() if tl.position else 0
        if playing and tl.last_updated_time:
            from datetime import timezone
            pos += max(0.0, (datetime.now(timezone.utc) - tl.last_updated_time).total_seconds())
        dur = tl.end_time.total_seconds() if tl.end_time else 0
        rep = info.auto_repeat_mode
        state = {"title": props.title or "", "artist": props.artist or "", "album": props.album_title or "",
                 "pos": int(pos), "dur": int(dur), "playing": playing,
                 "shuffle": bool(info.is_shuffle_active), "repeat": int(rep) if rep is not None else 0}
        key = (state["title"], state["artist"], state["album"])
        if key != self.art_key and state["title"]:
            self.art_key = key
            await self._load_art(props)
        self._publish(state)

    async def _load_art(self, props):
        self.art = None
        if not props.thumbnail:
            return
        try:
            from winrt.windows.storage.streams import Buffer, DataReader, InputStreamOptions
            stream = await props.thumbnail.open_read_async()
            size = int(stream.size)
            buf = Buffer(size)
            await stream.read_async(buf, size, InputStreamOptions.READ_AHEAD)
            try:
                data = bytes(memoryview(buf))[:buf.length]
            except TypeError:
                reader = DataReader.from_buffer(buf)
                arr = bytearray(buf.length)
                reader.read_bytes(arr)
                data = bytes(arr)
            self.art_id += 1
            self.art = (self.art_id, to_rgb565(data))
            if CURRENT:
                self._send_art(CURRENT)
        except Exception as e:
            log(f"Album art unavailable: {e}")

    def _send_art(self, session):
        if not self.art:
            return
        art_id, px = self.art
        for m in art_messages(art_id, px):
            session.deck.send(m)

    def _publish(self, state):
        changed = (self.last_sent is None or
                   {k: v for k, v in state.items() if k != "pos"} !=
                   {k: v for k, v in self.last_sent.items() if k != "pos"} or
                   abs(state.get("pos", 0) - self._expected_pos()) > 2 or
                   time.time() - self.last_sent_at > 15)
        self.state = state
        if changed and CURRENT:
            msg = dict(state, t="media")
            if not state.get("title") or not self.art:
                msg["noart"] = True
            CURRENT.deck.send(msg)
            self.last_sent, self.last_sent_at = dict(state), time.time()

    def _expected_pos(self):
        if not self.last_sent:
            return 0
        p = self.last_sent.get("pos", 0)
        if self.last_sent.get("playing"):
            p += time.time() - self.last_sent_at
        return p

    def resend(self, session):
        self.last_sent = None
        msg = dict(self.state, t="media")
        if not self.state.get("title") or not self.art:
            msg["noart"] = True
        session.deck.send(msg)
        self.last_sent, self.last_sent_at = dict(self.state), time.time()
        threading.Thread(target=self._send_art, args=(session,), daemon=True).start()

    def command(self, cmd):
        if not self.loop or not self.session:
            if CURRENT:
                CURRENT.toast("Spotify isn't playing")
            return
        asyncio.run_coroutine_threadsafe(self._command(cmd), self.loop)

    async def _command(self, cmd):
        s = self.session
        try:
            if cmd == "shuffle":
                await s.try_change_shuffle_active_async(not self.state.get("shuffle", False))
            elif cmd == "repeat":
                from winrt.windows.media import MediaPlaybackAutoRepeatMode as Mode
                nxt = {0: 2, 2: 1, 1: 0}.get(self.state.get("repeat", 0), 0)   # off -> all -> one -> off
                await s.try_change_auto_repeat_mode_async(Mode(nxt))
            self.last_sent = None      # push the new state on the next poll
        except Exception as e:
            log(f"Spotify {cmd} failed: {e}")


SPOTIFY = SpotifyWatcher()


# ===================================================================== app: tray, autostart, single instance
PAUSED = threading.Event()     # let go of the deck's USB port (to update its firmware)
QUIT = threading.Event()
RUN_KEY = r"Software\Microsoft\Windows\CurrentVersion\Run"


def autostart_command():
    if FROZEN:
        return f'"{sys.executable}"'
    pyw = os.path.join(os.path.dirname(sys.executable), "pythonw.exe")
    return f'"{pyw if os.path.exists(pyw) else sys.executable}" "{os.path.abspath(__file__)}"'


def autostart_enabled():
    try:
        import winreg
        with winreg.OpenKey(winreg.HKEY_CURRENT_USER, RUN_KEY) as k:
            winreg.QueryValueEx(k, "ClaudeDeck")
            return True
    except OSError:
        return False


def set_autostart(on):
    import winreg
    with winreg.OpenKey(winreg.HKEY_CURRENT_USER, RUN_KEY, 0, winreg.KEY_SET_VALUE) as k:
        if on:
            winreg.SetValueEx(k, "ClaudeDeck", 0, winreg.REG_SZ, autostart_command())
        else:
            try:
                winreg.DeleteValue(k, "ClaudeDeck")
            except OSError:
                pass
    log("Start with Windows: " + ("on" if on else "off"))


def message_box(text, title=APP_NAME, error=False):
    try:
        import ctypes
        ctypes.windll.user32.MessageBoxW(None, text, title, 0x10 if error else 0x40)
    except Exception:
        print(text)


def already_running():
    """True if another copy of the app is running (named mutex)."""
    try:
        import win32event
        import winerror
        global _MUTEX
        _MUTEX = win32event.CreateMutex(None, False, "ClaudeDeckHelperV1")
        return win32api.GetLastError() == winerror.ERROR_ALREADY_EXISTS
    except Exception:
        return False


def tray_image(connected, size=64):
    """A small deck: 3x2 keys, green dot when connected (drawn big, then scaled down smoothly)."""
    from PIL import Image, ImageDraw
    k = 4
    im = Image.new("RGBA", (64 * k, 64 * k), (0, 0, 0, 0))
    d = ImageDraw.Draw(im)
    d.rounded_rectangle((2 * k, 8 * k, 62 * k, 56 * k), radius=10 * k, fill=(31, 30, 29, 255),
                        outline=(217, 119, 87, 255), width=3 * k)
    for r in range(2):
        for c in range(3):
            x, y = (10 + c * 16) * k, (16 + r * 18) * k
            d.rounded_rectangle((x, y, x + 12 * k, y + 13 * k), radius=3 * k,
                                fill=(217, 119, 87, 255) if (r, c) == (0, 0) else (90, 86, 80, 255))
    if connected is not None:
        d.ellipse((44 * k, 40 * k, 62 * k, 58 * k), fill=(46, 204, 113, 255) if connected else (140, 140, 140, 255),
                  outline=(20, 20, 20, 255), width=2 * k)
    return im.resize((size, size), Image.LANCZOS)


class Tray:
    def __init__(self):
        import pystray
        self.pystray = pystray
        self.last_connected = None
        M = pystray.MenuItem
        self.icon = pystray.Icon("ClaudeDeck", tray_image(False), APP_NAME, menu=pystray.Menu(
            M(lambda _: STATUS["text"], None, enabled=False),
            pystray.Menu.SEPARATOR,
            M("Connect Claude Code", self.toggle_hooks, checked=lambda _: hooks_state() == "on"),
            M("Start with Windows", self.toggle_autostart, checked=lambda _: autostart_enabled()),
            M("Pause (to update the deck's firmware)", self.toggle_pause, checked=lambda _: PAUSED.is_set()),
            pystray.Menu.SEPARATOR,
            M("Edit panels...", lambda: os.startfile(config_path())),
            M("Open log", lambda: os.startfile(LOG_PATH)),
            M("Show a test call on the deck", self.test_call),
            M(f"About {APP_NAME} {HELPER_VERSION}", lambda: os.startfile(REPO_URL)),
            pystray.Menu.SEPARATOR,
            M("Quit", self.quit)))

    def refresh(self):
        c = STATUS["connected"]
        if c != self.last_connected:
            self.last_connected = c
            self.icon.icon = tray_image(c)
        self.icon.title = f"{APP_NAME}: {STATUS['text']}"[:127]
        try:
            self.icon.update_menu()
        except Exception:
            pass

    def notify(self, text):
        try:
            self.icon.notify(text, APP_NAME)
        except Exception:
            pass

    def toggle_hooks(self):
        try:
            on = hooks_state() == "on"
            edit_hooks(not on)
            self.notify("Claude Code disconnected." if on else
                        "Claude Code connected. Restart Claude Code to start using the deck.")
        except Exception as e:
            log(f"Could not change Claude Code settings: {e}")
            message_box(f"Could not change Claude Code settings:\n{e}", error=True)

    def toggle_autostart(self):
        try:
            set_autostart(not autostart_enabled())
        except Exception as e:
            log(f"Could not change Start with Windows: {e}")

    def toggle_pause(self):
        if PAUSED.is_set():
            PAUSED.clear()
            log("Resumed: looking for the deck")
        else:
            PAUSED.set()
            log("Paused: the deck's USB port is free for the Arduino IDE")
            set_status("Paused (deck port released)", False)

    def test_call(self):
        if CURRENT:
            CURRENT.start_call(None, "Test Caller", test=True)
        else:
            self.notify("The deck isn't connected.")

    def quit(self):
        QUIT.set()
        self.icon.stop()

    def run(self):
        self.icon.run(setup=self._setup)

    def _setup(self, icon):
        icon.visible = True
        self.refresh()
        if hooks_state() == "off" and os.path.isdir(os.path.dirname(settings_path())) and \
                not os.path.exists(os.path.join(DATA_DIR, ".hooks_tip_shown")):
            self.notify("Using Claude Code? Right-click this icon and choose 'Connect Claude Code'.")
            try:
                open(os.path.join(DATA_DIR, ".hooks_tip_shown"), "w").close()
            except OSError:
                pass


def deck_loop(cfg):
    warned = False
    while not QUIT.is_set():
        if PAUSED.is_set():
            time.sleep(0.5)
            continue
        deck = find_deck()
        if deck:
            warned = False
            Session(deck, cfg).run()
        elif not warned:
            log("Deck not found yet. Is it plugged in? Is another program (Arduino IDE) using it?")
            set_status("Deck not found - is it plugged in?", False)
            warned = True
        QUIT.wait(2)


def selftest():
    """Import everything the app needs; used by the build to check the .exe is complete."""
    problems = []
    for mod in ["serial", "serial.tools.list_ports", "psutil", "win32api", "win32gui", "win32event",
                "pystray", "PIL.Image", "uiautomation",
                "winrt.windows.media.control", "winrt.windows.media", "winrt.windows.storage.streams",
                "winrt.windows.foundation", "winrt.windows.foundation.collections"]:
        try:
            __import__(mod)
        except Exception as e:
            problems.append(f"{mod}: {e}")
    if not os.path.exists(DEFAULT_CONFIG):
        problems.append(f"missing {DEFAULT_CONFIG}")
    report = "selftest " + ("OK" if not problems else "FAILED\n" + "\n".join(problems))
    try:
        os.makedirs(DATA_DIR, exist_ok=True)
        with open(os.path.join(DATA_DIR, "selftest.txt"), "w") as f:
            f.write(report + "\n")
    except OSError:
        pass
    if sys.stdout is not None:
        print(report)
    sys.exit(0 if not problems else 1)


def main():
    global TRAY
    if "--version" in sys.argv:
        print(HELPER_VERSION)
        return
    if "--selftest" in sys.argv:
        selftest()
    _open_log()
    if "--install-hooks" in sys.argv or "--uninstall-hooks" in sys.argv:
        edit_hooks("--install-hooks" in sys.argv)
        if sys.stdout is None and "--quiet" not in sys.argv:
            message_box("Claude Code " + ("connected." if "--install-hooks" in sys.argv else "disconnected."))
        return
    if "--test-call" in sys.argv:
        i = sys.argv.index("--test-call")
        send_test_call(sys.argv[i + 1] if len(sys.argv) > i + 1 else "")
        return
    if win32gui is None:
        sys.exit("Claude Deck needs Windows (and: pip install -r requirements.txt)")
    if "--watch-teams" in sys.argv:
        try:
            watch_teams()
        except KeyboardInterrupt:
            pass
        return
    if already_running():
        message_box("Claude Deck is already running.\nLook for its icon near the clock (you may need to click ^).")
        return
    console = "--console" in sys.argv
    log(f"{APP_NAME} helper {HELPER_VERSION} starting" + (" (Ctrl+C to quit)" if console else ""))
    if hooks_state() == "stale":          # app was moved or updated: point the hooks at this copy
        log("Claude Code hooks point at an older copy of Claude Deck: updating them")
        edit_hooks(True)
    cfg = Config(config_path())
    if not cfg.load():
        msg = f"Could not read {cfg.path}.\nFix the file (or delete it to get the default back) and start again."
        log(msg)
        message_box(msg, error=True)
        return
    threading.Thread(target=hook_server, daemon=True).start()
    SPOTIFY.start()
    if console:
        deck_loop(cfg)
        return
    try:
        TRAY = Tray()
    except Exception as e:                # no tray available: keep working without one
        log(f"Tray icon unavailable ({e}); running without it")
        deck_loop(cfg)
        return
    threading.Thread(target=deck_loop, args=(cfg,), daemon=True).start()
    TRAY.run()
    log("Bye.")


if __name__ == "__main__":
    try:
        main()
    except KeyboardInterrupt:
        QUIT.set()
        log("Bye.")
