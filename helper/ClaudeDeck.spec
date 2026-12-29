# PyInstaller recipe for ClaudeDeck.exe  (build with:  pyinstaller ClaudeDeck.spec)
# One-folder build: starts fast, which matters because Claude Code launches
# "ClaudeDeck.exe --hook" for every hook event.
from PyInstaller.utils.hooks import collect_all, collect_submodules

datas = [("panels.json", "."), ("assets/claude_deck.ico", "assets")]
binaries = []
hiddenimports = ["pystray._win32", "win32timezone"]
for pkg in ("winrt", "uiautomation", "comtypes"):
    d, b, h = collect_all(pkg)
    datas += d
    binaries += b
    hiddenimports += h
hiddenimports += collect_submodules("winrt")

a = Analysis(["claude_deck.py"], pathex=[], binaries=binaries, datas=datas,
             hiddenimports=hiddenimports, excludes=["tkinter", "unittest", "pydoc"],
             # pystray is LGPL-3.0: ship it as plain .py files so anyone can swap in their own copy
             module_collection_mode={"pystray": "py"})
pyz = PYZ(a.pure)
exe = EXE(pyz, a.scripts, [], exclude_binaries=True, name="ClaudeDeck",
          console=False, icon="assets/claude_deck.ico", version="version_info.txt")
coll = COLLECT(exe, a.binaries, a.datas, name="ClaudeDeck")
