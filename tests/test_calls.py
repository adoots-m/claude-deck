import os, pty, threading, time, types, sys, json, subprocess, tempfile
HERE = os.path.dirname(os.path.abspath(__file__))
HELPER_DIR = os.path.join(HERE, "..", "helper")
sys.path.insert(0, HELPER_DIR)
import claude_deck as dh
HELPER = os.path.join(HELPER_DIR, "claude_deck.py")
keys_pressed = []; brought = []
dh.win32con = types.SimpleNamespace(VK_MENU=0x12, KEYEVENTF_KEYUP=2, SW_RESTORE=9)
dh.win32api = types.SimpleNamespace(keybd_event=lambda *a: None, VkKeyScan=lambda c: -1)
dh.foreground = lambda: (1, "WindowsTerminal.exe", "x")
dh.windows_of = lambda e, untitled=False: []
dh.running_exes = lambda: set()
dh.bring_forward = lambda h: brought.append(h) or True
dh.press_combo = lambda k: keys_pressed.append(k) or True
dh.FOCUS_POLL_SEC = 0.05
win = {"hwnd": None, "title": ""}
dh.find_call_window = lambda c: (win["hwnd"], win["title"]) if win["hwnd"] else (None, None)

# caller name parsing
for t, want in [("Dana Lee is calling", "Dana Lee"), ("Incoming call from Sam O'Neil", "Sam O'Neil"),
                ("Incoming video call from Ana | Microsoft Teams", "Ana"), ("Incoming call", ""),
                ("Chris Wu calling you - Microsoft Teams", "Chris Wu")]:
    assert dh.caller_name(t) == want, (t, dh.caller_name(t))
assert dh.pretty_keys("CTRL+SHIFT+A") == "Ctrl+Shift+A"
print("name parsing ok")

# helper not running -> --test-call says so
r = subprocess.run([sys.executable, HELPER, "--test-call", "X"], capture_output=True, text=True, timeout=10)
assert "isn't running" in r.stdout, r.stdout; print("test-call w/o helper:", r.stdout.strip())

threading.Thread(target=dh.hook_server, daemon=True).start(); time.sleep(0.3)
tmp = tempfile.mkdtemp(); cpath = os.path.join(tmp, "panels.json")
json.dump(json.load(open(os.path.join(HELPER_DIR, 'panels.json'))), open(cpath, "w"))
cfg = dh.Config(cpath); cfg.load()
assert "obs" not in [d["id"] for d in cfg.decks()]
master, slave = pty.openpty(); port = os.ttyname(slave)
got = []
def fake_deck():
    buf = b""
    while True:
        buf += os.read(master, 65536)
        while b"\n" in buf:
            line, buf = buf.split(b"\n", 1); s = line.decode(); got.append(s)
            if s == "PING": os.write(master, b"PONG v0.5\n")
threading.Thread(target=fake_deck, daemon=True).start()
dh.serial.tools.list_ports.comports = lambda: [types.SimpleNamespace(device=port, vid=0x303A)]
deck = dh.find_deck(); sess = dh.Session(deck, cfg)
threading.Thread(target=sess.run, daemon=True).start(); time.sleep(0.6)
def msgs(): return [json.loads(g) for g in got if g.startswith("{")]
def send(o): os.write(master, (json.dumps(o) + "\n").encode())

info = [m for m in msgs() if m["t"] == "info"]; assert info and info[0]["helper"] == dh.HELPER_VERSION; print("info ok")

# test call via CLI
r = subprocess.run([sys.executable, HELPER, "--test-call", "Dana Lee"], capture_output=True, text=True, timeout=10)
assert "sent" in r.stdout.lower(), r.stdout
time.sleep(0.2)
c = [m for m in msgs() if m["t"] == "call"][-1]; assert c["from"] == "Dana Lee" and c["hints"]["video"] == "Ctrl+Shift+A", c
send({"t": "call_action", "id": c["id"], "action": "video"}); time.sleep(0.3)
assert keys_pressed == [], keys_pressed; assert sess.call is None; print("test call ok, no keys pressed")

# real call: window appears -> call; tap audio -> keys pressed on that window
win.update(hwnd=4242, title="Incoming call from Chris Wu"); time.sleep(0.8)
c = [m for m in msgs() if m["t"] == "call"][-1]; assert c["from"] == "Chris Wu", c
send({"t": "call_action", "id": c["id"], "action": "audio"}); time.sleep(0.4)
assert keys_pressed == ["CTRL+SHIFT+S"] and 4242 in brought, (keys_pressed, brought); print("audio accept ok")
win.update(hwnd=None); time.sleep(0.8)
# window still there after action? we already cleared call; a new ring:
win.update(hwnd=5151, title="Sam is calling"); time.sleep(0.8)
c2 = [m for m in msgs() if m["t"] == "call"][-1]; assert c2["from"] == "Sam" and c2["id"] != c["id"]
win.update(hwnd=None); time.sleep(0.8)
e = [m for m in msgs() if m["t"] == "call_end"][-1]; assert e["id"] == c2["id"]; print("ring stops -> call_end ok")
# decline returns focus
win.update(hwnd=6000, title="Incoming call"); time.sleep(0.8)
c3 = [m for m in msgs() if m["t"] == "call"][-1]; assert c3["from"] == ""
brought.clear(); send({"t": "call_action", "id": c3["id"], "action": "decline"}); time.sleep(0.8)
assert keys_pressed[-1] == "CTRL+SHIFT+D" and brought == [6000, 1], brought
assert sum(1 for m in msgs() if m["t"] == "call" and m["id"] > c3["id"]) == 0, "re-shown while window lingered"
print("decline + return focus ok, lingering window not re-shown")
win.update(hwnd=None); time.sleep(0.8)
win.update(hwnd=6000, title="Incoming call"); time.sleep(0.8)
assert [m for m in msgs() if m["t"] == "call"][-1]["id"] > c3["id"]; print("next ring (same window) shown again ok")
# stale action id ignored
n = len(keys_pressed); send({"t": "call_action", "id": 999, "action": "video"}); time.sleep(0.3); assert len(keys_pressed) == n
print("stale id ignored")
# claude state logging
dh.CLAUDE.set_state("working"); dh.CLAUDE.set_state("working"); dh.CLAUDE.set_state("ready")
print("ALL CALL TESTS PASSED")
