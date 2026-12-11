#!/usr/bin/env python3
"""Build the Plex radio and FruitBasket v0.1 phone app with portable LLVM on Windows.

No system installation, make, WSL, or running companion service is required.
"""
import argparse
import os
from pathlib import Path
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[1]


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--sdk", type=Path, required=True, help="PS5 payload SDK v0.50 root")
    ap.add_argument("--llvm", type=Path, required=True, help="LLVM bin directory (clang and ld.lld)")
    ap.add_argument("--fruitbasket", type=Path, default=ROOT / "FruitBasket", help="FruitBasket v0.1 checkout")
    args = ap.parse_args()
    sdk, llvm, fb = (p.resolve() for p in (args.sdk, args.llvm, args.fruitbasket))
    # llvm-mingw's clang.exe wrapper forces its host target. Use the real driver.
    drivers = sorted(llvm.glob("clang-[0-9]*.exe"))
    cc = drivers[-1] if drivers else llvm / "clang.exe"
    ld = llvm / "ld.lld.exe"
    for p in (cc, ld, sdk / "target/lib/crt1.o", fb / "sdk/runtime/client.c"):
        if not p.is_file():
            ap.error(f"missing build dependency: {p}")
    build = ROOT / "build"
    build.mkdir(exist_ok=True)
    env = os.environ.copy()
    env.update(FRUITBASKET=str(fb), PYTHONUTF8="1")

    def run(argv, cwd=ROOT):
        subprocess.run([str(a) for a in argv], cwd=cwd, env=env, check=True)

    common = [cc, "--no-default-config", "-target", "x86_64-sie-ps5", "-isysroot", sdk,
              "-isystem", sdk / "target/include", "-fno-stack-protector", "-fno-plt", "-femulated-tls",
              "-fvisibility-nodllstorageclass=default", "-O2", "-Wall", "-Wextra", "-Wno-unused-parameter"]
    libdirs = ["-L", sdk / "target/lib", "-L", sdk / "target/user/homebrew/lib"]

    def link(name, sources, extra, libs, wraps=()):
        objects = []
        for i, source in enumerate(sources):
            obj = build / f"{name.replace('/', '-')}-{i}.o"
            run(common + extra + ["-c", source, "-o", obj])
            objects.append(obj)
        out = ROOT / name
        run([ld, "-m", "elf_x86_64", "-pie", "-T", sdk / "ldscripts/elf_x86_64.x", "--eh-frame-hdr",
             "-z", "max-page-size=0x4000", "-mllvm", "-emulated-tls", "--build-id=sha1", "--hash-style=gnu",
             "-o", out, *objects, sdk / "target/lib/crt1.o", *libdirs,
             *[f"--wrap={s}" for s in wraps], *libs, "-lc", "-lSceLibcInternal", "-lSceNet"])
        print(f"Built {out.relative_to(ROOT)} ({out.stat().st_size:,} bytes)", flush=True)

    sources = ["src/main.c", "src/library.c", "src/net/net.c", "src/plex/plex.c", "src/plex/plex_pcm.c",
               "src/radio/passthru.c", "src/radio/game.c", "src/radio/kwrap.c", "src/radio/cover.c"]
    wraps = ["kernel_copyin", "kernel_copyout", "kernel_proc_copyin", "kernel_proc_copyout", "kernel_getlong",
             "kernel_get_proc", "kernel_get_vmem_protection", "kernel_set_vmem_protection"]
    link("fruityfish.elf", sources, [],
         ["-lSceNet", "-lSceSsl", "-lSceHttp", "-lkernel_sys", "-lpthread", "-lkernel"], wraps)
    run([sys.executable, "layout.py", "build"], ROOT / "phone")
    phone_extra = ["-I", fb / "sdk/runtime", "-I", ROOT / "phone/build", "-Wno-unused-function"]
    link("phone/build/fruityfish-phone.elf", [fb / "sdk/runtime/client.c", ROOT / "phone/app.c"],
         phone_extra, ["-lSceSystemService", "-lSceUserService", "-lkernel_web"])


if __name__ == "__main__":
    main()
