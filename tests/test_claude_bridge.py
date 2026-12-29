import os, pty, threading, time, types, sys, json, subprocess, tempfile, shutil
HERE = os.path.dirname(os.path.abspath(__file__))
HELPER_DIR = os.path.join(HERE, "..", "helper")
sys.path.insert(0, HELPER_DIR)
import claude_deck as dh
APP = os.path.join(HELPER_DIR, "claude_deck.py")

# --- mock Windows bits
dh.win32con = types.SimpleNamespace(VK_MENU=0x12, KEYEVENTF_KEYUP=2, SW_RESTORE=9)
dh.win32api = types.SimpleNamespace(keybd_event=lambda *a: None, VkKeyScan=lambda c: -1)
dh.foreground = lambda: (1, "WindowsTerminal.exe", "x")
dh.windows_of = lambda e, untitled=False: []
dh.running_exes = lambda: set()
dh.FOCUS_POLL_SEC = 0.05

def run_hook(ev, wait=10):
    t0 = time.time()
    r = subprocess.run([sys.executable, APP, "--hook"], input=json.dumps(ev).encode(), capture_output=True, timeout=wait)
    return r.stdout.decode().strip(), time.time() - t0

# 0) helper not running -> hook silent and fast
out, dt = run_hook({"hook_event_name": "PermissionRequest", "tool_name": "Bash", "tool_input": {"command": "ls"}})
assert out == "" and dt < 3, (out, dt); print("helper down: silent in %.2fs" % dt)

# start server + fake deck
threading.Thread(target=dh.hook_server, daemon=True).start(); time.sleep(0.3)
tmp = tempfile.mkdtemp(); cpath = os.path.join(tmp, "panels.json")
cfg_data = json.load(open(os.path.join(HELPER_DIR, 'panels.json'))); cfg_data["claude"]["timeout_seconds"] = 3
json.dump(cfg_data, open(cpath, "w"))
cfg = dh.Config(cpath); cfg.load()
master, slave = pty.openpty(); port = os.ttyname(slave)
got = []; auto = {"choice": None}
def fake_deck():
    buf = b""
    while True:
        buf += os.read(master, 65536)
        while b"\n" in buf:
            line, buf = buf.split(b"\n", 1); s = line.decode(); got.append(s)
            if s == "PING": os.write(master, b"PONG v0.5\n")
            elif s.startswith('{') and json.loads(s).get("t") == "ask" and json.loads(s).get("kind") != "notice" and auto["choice"] is not None:
                m = json.loads(s); time.sleep(0.2)
                os.write(master, (json.dumps({"t": "answer", "id": m["id"], "choice": auto["choice"]}) + "\n").encode())
threading.Thread(target=fake_deck, daemon=True).start()
dh.serial.tools.list_ports.comports = lambda: [types.SimpleNamespace(device=port, vid=0x303A)]
deck = dh.find_deck(); sess = dh.Session(deck, cfg)
threading.Thread(target=sess.run, daemon=True).start(); time.sleep(0.5)

def msgs(): return [json.loads(g) for g in got if g.startswith("{")]

# 1) approve
auto["choice"] = 0
out, dt = run_hook({"hook_event_name": "PermissionRequest", "tool_name": "Bash", "tool_input": {"command": "npm test"}})
o = json.loads(out); assert o["hookSpecificOutput"]["decision"]["behavior"] == "allow", o
ask = [m for m in msgs() if m["t"] == "ask"][-1]; assert ask["kind"] == "permission" and ask["detail"] == "npm test" and ask["tool"] == "Bash"
print("approve ok:", out)
# 2) deny
auto["choice"] = 1
out, _ = run_hook({"hook_event_name": "PermissionRequest", "tool_name": "Edit", "tool_input": {"file_path": "src/app.py", "old_string": "a"}})
o = json.loads(out); assert o["hookSpecificOutput"]["decision"]["behavior"] == "deny"; print("deny ok")
# 3) terminal button (-1) -> silent
auto["choice"] = -1
out, _ = run_hook({"hook_event_name": "PermissionRequest", "tool_name": "Bash", "tool_input": {"command": "ls"}})
assert out == ""; print("terminal choice -> silent ok")
# 4) timeout -> silent after ~3s, deck told to close
auto["choice"] = None
out, dt = run_hook({"hook_event_name": "PermissionRequest", "tool_name": "Bash", "tool_input": {"command": "ls"}})
assert out == "" and 2.5 < dt < 8, dt; assert any(m["t"] == "ask_close" for m in msgs()); print("timeout ok %.1fs" % dt)
# 5) long command -> notice, silent, immediate
out, dt = run_hook({"hook_event_name": "PermissionRequest", "tool_name": "Bash", "tool_input": {"command": "x" * 300}})
assert out == "" and dt < 3; n = [m for m in msgs() if m["t"] == "ask"][-1]; assert n["kind"] == "notice" and "terminal" in n["text"]; print("long -> notice ok")
# 6) good question -> answered
auto["choice"] = 1
q = {"question": "Which framework?", "header": "Framework", "options": [{"label": "React", "description": ""}, {"label": "Vue", "description": ""}], "multiSelect": False}
out, _ = run_hook({"hook_event_name": "PreToolUse", "tool_name": "AskUserQuestion", "tool_input": {"questions": [q]}})
o = json.loads(out)["hookSpecificOutput"]; assert o["permissionDecision"] == "allow" and o["updatedInput"]["answers"] == {"Which framework?": "Vue"}, o
assert o["updatedInput"]["questions"] == [q]; print("question ok:", o["updatedInput"]["answers"])
# 7) guardrails: multiselect / 5 options / long label / 2 questions -> notice + silent
bad = [dict(q, multiSelect=True), dict(q, options=[{"label": f"o{i}"} for i in range(5)]),
       dict(q, options=[{"label": "x" * 40}, {"label": "y"}]), dict(q, question="?" * 200)]
for b in bad:
    out, dt = run_hook({"hook_event_name": "PreToolUse", "tool_name": "AskUserQuestion", "tool_input": {"questions": [b]}})
    assert out == "" and dt < 3
out, _ = run_hook({"hook_event_name": "PreToolUse", "tool_name": "AskUserQuestion", "tool_input": {"questions": [q, q]}}); assert out == ""
print("question guardrails ok")
# 8) state chips
for ev, st in [("UserPromptSubmit", "working"), ("Stop", "ready")]:
    run_hook({"hook_event_name": ev}); assert [m for m in msgs() if m["t"] == "claude"][-1]["state"] == st
run_hook({"hook_event_name": "Notification", "notification_type": "idle_prompt", "message": "x"})
assert [m for m in msgs() if m["t"] == "claude"][-1]["state"] == "waiting"; print("state chip ok")
# 9) other tools don't block
out, dt = run_hook({"hook_event_name": "PreToolUse", "tool_name": "Bash", "tool_input": {"command": "ls"}}); assert out == "" and dt < 3

# 10) installer on a temp home
home = tempfile.mkdtemp(); os.environ["HOME"] = home; os.environ["USERPROFILE"] = home
os.makedirs(os.path.join(home, ".claude"))
orig = {"model": "opus", "hooks": {"Stop": [{"hooks": [{"type": "command", "command": "echo mine"}]}]}}
json.dump(orig, open(os.path.join(home, ".claude", "settings.json"), "w"))
dh.edit_hooks(True); dh.edit_hooks(True)   # twice = no duplicates
st = json.load(open(os.path.join(home, ".claude", "settings.json")))
assert st["model"] == "opus" and len(st["hooks"]["Stop"]) == 2, st["hooks"]["Stop"]
assert st["hooks"]["PreToolUse"][0]["matcher"] == "AskUserQuestion"
assert st["hooks"]["PermissionRequest"][0]["hooks"][0]["timeout"] == 40
assert st["hooks"]["PermissionRequest"][0]["hooks"][0]["args"] == [os.path.abspath(APP), "--hook"], st["hooks"]["PermissionRequest"]
assert dh.hooks_state() == "on"
dh.edit_hooks(False)
assert dh.hooks_state() == "off"
# an old v0.x install (deck_hook.py) is recognised and replaced
old = dict(orig, hooks=dict(orig["hooks"], Stop=orig["hooks"]["Stop"] + [{"hooks": [{"type": "command", "command": "python", "args": ["C:/x/deck_hook.py"]}]}]))
json.dump(old, open(os.path.join(home, ".claude", "settings.json"), "w"))
assert dh.hooks_state() == "stale"
dh.edit_hooks(True); assert dh.hooks_state() == "on"
st = json.load(open(os.path.join(home, ".claude", "settings.json"))); assert len(st["hooks"]["Stop"]) == 2
dh.edit_hooks(False)
st = json.load(open(os.path.join(home, ".claude", "settings.json"))); assert st == orig, st
print("installer ok (keeps your own hooks, no duplicates, clean uninstall)")

# 11) album art packing
from PIL import Image; import io, base64
im = Image.new("RGB", (300, 300), (255, 0, 0)); b = io.BytesIO(); im.save(b, "PNG")
px = dh.to_rgb565(b.getvalue()); assert len(px) == 200 * 200 * 2 and px[:2] == bytes((0x00, 0xF8))
ms = list(dh.art_messages(1, px)); assert len(ms) == 27 and sum(len(base64.b64decode(m["d"])) for m in ms) == 80000
print("art ok: %d chunks, longest line %d bytes" % (len(ms), max(len(json.dumps(m)) for m in ms)))
print("ALL CLAUDE BRIDGE TESTS PASSED")
