#!/usr/bin/env python3
"""Build the RE:CUE plugin binaries for the MPC (ARM32 and ARM64).

Usage:  python3 tools/build.py [arm32] [arm64]

Output: build/<arch>/recue.so

Needs the GNU cross toolchains (arm-linux-gnueabihf-gcc/g++ and aarch64-linux-gnu-gcc/g++).
The compiler always runs from the repository root with relative paths, so the binaries do
not depend on where the repository is checked out.

Floating-point contraction is off and the optimisation level is fixed per group of units:
that is what keeps the audio bit-identical between builds.
"""
import subprocess
import sys
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
SRC = Path("src")
ANALYSIS = SRC / "analisis"
STEMS = SRC / "stems"
THIRD = Path("third_party")
ZLIB = THIRD / "zlib"

# Compiler prefix and CPU options. ARM32 is the MPC Live II (Cortex-A17, NEON, hard float).
ARCHS = {
    "arm32": ("arm-linux-gnueabihf-", ["-march=armv7-a", "-mfpu=neon-vfpv4", "-mfloat-abi=hard", "-mtune=cortex-a17"]),
    "arm64": ("aarch64-linux-gnu-", ["-march=armv8-a"]),
}
# Two third-party headers put their own path in the binary (assert). It is mapped to a fixed root, so that the
# binary never carries the path of the machine it was built on. The root is as long as the one the 1.1.0 release
# was built under: that keeps every address, and with it the machine code, identical to that release.
FILE_ROOT = "/build/omeprasoft/recue-1.1"
FIXED_PATHS = ["-fmacro-prefix-map=" + str(SRC / ".." / THIRD) + "=" + FILE_ROOT + "/src/../third_party",
               "-fmacro-prefix-map=" + str(THIRD) + "=" + FILE_ROOT + "/third_party"]
COMMON = ["-ffp-contract=off", "-fPIC", "-fvisibility=hidden", "-pthread", *FIXED_PATHS]
# Keeps the binary loadable with the glibc of the MPC (see src/glibc_arm.h).
PIN_GLIBC = ["-include", str(SRC / "glibc_arm.h")]
# Project files are read through zlib (inflate and CRC only), with prefixed symbols so that they do not
# clash with the host's zlib, and with 64-bit file offsets on ARM32 too.
ZLIB_FLAGS = ["-D_FILE_OFFSET_BITS=64", "-D_LARGEFILE64_SOURCE", "-DZ_PREFIX", "-DNO_GZCOMPRESS", "-DHAVE_UNISTD_H",
              "-I" + str(ZLIB)]


def sources() -> list:
    """Every translation unit, in link order. waveform.c is not built on its own: chromatic090.c includes it."""
    analysis = sorted(f for f in (ROOT / ANALYSIS).rglob("*.c") if f.name != "waveform.c")
    found = (sorted((ROOT / SRC).glob("*.c")) + analysis + sorted((ROOT / ZLIB).glob("*.c"))
             + sorted((ROOT / SRC).glob("*.cpp")) + sorted((ROOT / STEMS).glob("*.cpp")))
    return [f.relative_to(ROOT) for f in found]


def command(arch: str, source: Path, extra: list) -> list:
    prefix, cpu = ARCHS[arch]
    own = ["-I" + str(SRC), "-I" + str(THIRD / "akai")]
    if source.suffix == ".cpp":
        if STEMS in source.parents:
            flags = ["-std=c++17", "-O3", "-w", "-include", str(STEMS / "marcas_stems.h"), "-I" + str(ANALYSIS),
                     "-I" + str(STEMS), "-isystem", str(THIRD / "onnxruntime"), "-I" + str(THIRD / "eigen")]
        elif source.name.startswith("exporta"):
            flags = ["-std=c++17", "-O2", *ZLIB_FLAGS, "-Wno-psabi", "-isystem", str(THIRD)]
        else:
            flags = ["-std=c++17", "-O3", "-isystem", str(THIRD / "onnxruntime"),
                     "-I" + str(THIRD / "signalsmith" / "stretch"),
                     "-I" + str(THIRD / "signalsmith" / "linear" / "include")]
        return [prefix + "g++", *cpu, *flags, *COMMON, "-Wall", "-Wextra", *PIN_GLIBC, *own, *extra]
    if ZLIB in source.parents:
        unit = ["-w", *ZLIB_FLAGS]
    elif ANALYSIS in source.parents:
        unit = ["-w", "-include", str(ANALYSIS / "marcas.h"), "-I" + str(ANALYSIS)]
    else:
        unit = ["-Wall", "-Wextra"]
    return [prefix + "gcc", *cpu, "-std=c11", "-D_GNU_SOURCE", "-O2", *COMMON, *PIN_GLIBC, *own, *unit, *extra]


def build(arch: str, out: Path = None, extra: list = ()) -> Path:
    """Compile and link one architecture. `out` is relative to the repository root."""
    prefix, cpu = ARCHS[arch]
    out = out or Path("build") / arch
    (ROOT / out).mkdir(parents=True, exist_ok=True)
    units = sources()
    objects = [out / (f.stem + ".o") for f in units]
    assert len({o.name for o in objects}) == len(objects), "two units with the same name"

    def one(pair):
        source, obj = pair
        subprocess.run([*command(arch, source, list(extra)), "-c", str(source), "-o", str(obj)], check=True, cwd=ROOT)
    with ThreadPoolExecutor(8) as pool:
        list(pool.map(one, zip(units, objects)))
    library = out / "recue.so"
    subprocess.run(
        [prefix + "gcc", *cpu, "-ffp-contract=off", "-fPIC", "-fvisibility=hidden", "-pthread", "-shared",
         "-Wl,-z,defs", "-Wl,--version-script=" + str(SRC / "exporta.map"), *[str(o) for o in objects],
         "-Wl,-Bstatic", "-lstdc++", "-Wl,-Bdynamic", "-static-libgcc", "-Wl,--wrap=sqrtf,--wrap=atan2f",
         "-lm", "-ldl", "-o", str(library)],
        check=True, cwd=ROOT)
    return ROOT / library


if __name__ == "__main__":
    wanted = sys.argv[1:] or list(ARCHS)
    for arch in wanted:
        if arch not in ARCHS:
            sys.exit(f"Unknown architecture: {arch}")
        print(build(arch))
