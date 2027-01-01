#!/usr/bin/env python3
"""Build RE:CUE and assemble the folder that is copied to the MPC, plus a zip of it.

Usage:  python3 tools/package.py

Output: build/package/<Manufacturer> - VST - <Name>/   the folder for "VST2 Plugins"
        build/package/<Manufacturer> - VST - <Name>.zip

The folder holds the two ARM binaries (tools/build.py), plugin.json, version.xml and everything
under assets/: the skin, the models, ONNX Runtime and the licence texts of what is bundled.
"""
import json
import re
import shutil
import sys
import zipfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(Path(__file__).resolve().parent))
import build  # noqa: E402

OUT = ROOT / "build" / "package"
ARCHS = ("arm32", "arm64")


def identity() -> dict:
    """Name, vendor, UID and version, read from the one place that defines them (src/identidad.h)."""
    text = (ROOT / "src" / "identidad.h").read_text(encoding="utf-8")

    def of(name):
        return re.findall(r"#define\s+" + name + r"\s+(\"[^\"]*\"|\S+)", text)[0].strip('"')

    version = int(of("RECUE_VERSION"))
    return {"uid": of("RECUE_UID_TEXTO"), "name": of("RECUE_NOMBRE"), "vendor": of("RECUE_FABRICANTE"),
            "version": f"{version // 100}.{version // 10 % 10}.{version % 10}"}


def folder_name(me: dict) -> str:
    """The MPC looks for the skin in "<vendor> - VST - <name>", without the characters it drops from file names."""
    return "".join(c for c in f"{me['vendor']} - VST - {me['name']}" if c not in '"#@,;:<>*^|?\\/')


def assemble() -> Path:
    me = identity()
    folder = OUT / folder_name(me)
    if OUT.exists():
        shutil.rmtree(OUT)
    (folder / "VST").mkdir(parents=True)
    for arch in ARCHS:
        shutil.copyfile(build.build(arch), folder / "VST" / f"recue-{arch}.so")
    (folder / "plugin.json").write_text(json.dumps({
        "name": me["name"], "manufacturer": me["vendor"], "version": me["version"], "format": "vst2",
        "kind": "instrument", "uid": me["uid"], "numInputs": 0, "numOutputs": 2, "category": "Synth",
        "file32": "VST/recue-arm32.so", "file64": "VST/recue-arm64.so",
        "description": "RE:CUE: a 16-pad sampler. BROWSER, LIVE, EDIT, STEMS (Spleeter) and export to the MPC "
                       "(Program, Track and Bounce)",
        "license": "MIT",
    }, indent=2, ensure_ascii=False) + "\n", encoding="utf-8")
    # <uiversion> is the version of the MPC's UI format, not ours.
    (folder / "version.xml").write_text(
        '<?xml version="1.0" encoding="utf-8"?>\n<plugincontent version="1.0">\n'
        f'  <version>{me["version"]}.0</version>\n  <uiversion>0.1.0.0</uiversion>\n</plugincontent>\n', encoding="utf-8")
    for part in sorted((ROOT / "assets").iterdir()):
        shutil.copytree(part, folder / part.name)
    return folder


def zip_folder(folder: Path) -> Path:
    target = folder.parent / (folder.name + ".zip")
    with zipfile.ZipFile(target, "w", zipfile.ZIP_DEFLATED) as archive:
        for path in sorted(folder.rglob("*")):
            if path.is_file():
                archive.write(path, path.relative_to(folder.parent).as_posix())
    return target


if __name__ == "__main__":
    made = assemble()
    print(made)
    print(zip_folder(made))
