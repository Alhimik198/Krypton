"""Checks a built DLL before it is handed over: every interface text of the sources must be in it.

A source file saved while the compiler reads it leaves an old object behind, and the next build takes it for up to
date (happened with 1.14.0). Run after the build:

    python tools/i18n_check.py --template
    python tools/dll_check.py [build/Release/Krypton.dll]

Exits 1 when texts are missing or the version is not the one of CMakeLists.txt.
"""
import json
import re
import sys
from pathlib import Path

root = Path(__file__).resolve().parent.parent
dll = Path(sys.argv[1]) if len(sys.argv) > 1 else root / "build/Release/Krypton.dll"
data = dll.read_bytes()
texts = json.loads((root / "config/Languages/_template.json").read_text(encoding="utf-8"))["strings"]
version = re.search(r"VERSION (\d+\.\d+\.\d+) LANGUAGES", (root / "CMakeLists.txt").read_text(encoding="utf-8"))[1]
missing = [t for t in texts if t.encode("utf-8") not in data]
sys.stdout.reconfigure(encoding="utf-8")
for t in missing[:20]:
    print("MISSING:", t[:120])
ok = version.encode() in data
print(f"{dll.name}: {len(texts) - len(missing)} of {len(texts)} texts, version {version} {'found' if ok else 'NOT FOUND'}")
sys.exit(1 if missing or not ok else 0)
