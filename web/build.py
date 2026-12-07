"""Build the static browser application. Game files are supplied at runtime."""
import json
import os
from pathlib import Path
import re
import shutil
import subprocess

HERE = Path(__file__).resolve().parent
ROOT = HERE.parent
OUT = ROOT / "artifacts/web"


def main():
    OUT.mkdir(parents=True, exist_ok=True)
    openbw = ROOT / "external/openbw"
    enums = (openbw / "bwenums.h").read_text().split("enum struct UnitTypes : int {", 1)[1].split("};", 1)[0]
    names = []
    for name, explicit in re.findall(r"^\s*(\w+)\s*(?:=\s*(\d+))?\s*,", enums, re.MULTILINE):
        index = int(explicit) if explicit else len(names)
        if index >= len(names):
            names.extend([""] * (index-len(names)))
            names.append(re.sub(r"^(Terran|Zerg|Protoss|Resource)_", "", name).replace("_", " "))

    (OUT / "unit-names.json").write_text(json.dumps(names))
    subprocess.run(["em++", str(HERE / "player.cpp"), "-I"+str(openbw), "-I"+str(ROOT / "src"),
                    "-std=c++17", "-ffile-prefix-map="+str(ROOT)+"=.", "-O2", "-DNDEBUG", "-fexceptions", "-sMODULARIZE=1", "-sEXPORT_ES6=1",
                    "-sENVIRONMENT=web,node", "-sALLOW_MEMORY_GROWTH=1", "-sINITIAL_MEMORY=134217728",
                    "-sMAXIMUM_MEMORY=1073741824", "-sSTACK_SIZE=16777216", "-sEXPORTED_FUNCTIONS=_malloc,_free",
                    "-sEXPORTED_RUNTIME_METHODS=HEAPU8,UTF8ToString", "-o", str(OUT / "engine.mjs")], check=True)
    subprocess.run(["go", "build", "-trimpath", "-o", str(OUT / "decoder.wasm"), "./cmd/screpsections"],
                   cwd=ROOT, env={**os.environ,"GOOS":"js","GOARCH":"wasm"}, check=True)
    goroot = Path(subprocess.check_output(["go","env","GOROOT"],text=True).strip())
    shutil.copyfile(goroot / "lib/wasm/wasm_exec.js", OUT / "wasm_exec.js")
    shutil.copytree(ROOT / "notices", OUT / "notices", dirs_exist_ok=True)
    for file in ("index.html","viewer.css","viewer.js","decode-worker.js","player.js","hd-renderer.js"):
        shutil.copyfile(HERE / file, OUT / file)


if __name__ == "__main__":
    main()
