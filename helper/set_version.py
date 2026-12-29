"""Copy HELPER_VERSION from claude_deck.py into version_info.txt. Prints the version (x.y.z)."""
import os
import re

here = os.path.dirname(os.path.abspath(__file__))
src = open(os.path.join(here, "claude_deck.py"), encoding="utf-8").read()
ver = re.search(r'^HELPER_VERSION = "v?([0-9]+)\.([0-9]+)\.([0-9]+)"', src, re.M).groups()
dotted = ".".join(ver)
path = os.path.join(here, "version_info.txt")
txt = open(path, encoding="utf-8").read()
txt = re.sub(r"(filevers|prodvers)=\([0-9, ]+\)", lambda m: f"{m.group(1)}=({', '.join(ver)}, 0)", txt)
txt = re.sub(r'("(?:File|Product)Version", ")[0-9.]+(")', rf"\g<1>{dotted}\g<2>", txt)
open(path, "w", encoding="utf-8").write(txt)
print(dotted)
