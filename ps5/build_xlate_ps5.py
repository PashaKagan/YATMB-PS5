"""Build the shader translator for the PS5 as one relocatable object: build/xlate-ps5/xlate_aot.o.

tools/xlate (C#, Ryujinx's shader compiler with this repository's patches) is published with NativeAOT for linux-x64 as a
static library (ps5/xlate_lib), then linked with Microsoft's prebuilt NativeAOT runtime archives into one object. Its calls
into glibc whose ABI differs from the PS5's FreeBSD libc are renamed to lx_<name> (runtime/platform_ps5/aot_glibc_shim.c
defines them), and every symbol but the entry point ns2_xlate_line is made local, so the runtime's operator new/delete
and helpers never meet the title's own. The title links it with ps5/ld/ps5-pie-tls.ld (native TLS, the __managedcode,
__unbox and __modules sections NativeAOT finds through __start_/__stop_ symbols).

  python ps5/build_xlate_ps5.py
"""
import os, re, shutil, subprocess, sys
from pathlib import Path
sys.path.insert(0, str(Path(__file__).parent))
import kit

ROOT = Path(__file__).resolve().parent.parent
OUT = ROOT / "build" / "xlate-ps5"
SHIM = ROOT / "runtime" / "platform_ps5" / "aot_glibc_shim.c"
DOTNET = Path(os.environ.get("DOTNET", "/home/claude/dotnet/dotnet"))
RT_LIBS = ["libbootstrapperdll.o", "libRuntime.WorkstationGC.a", "libeventpipe-disabled.a", "libstandalonegc-disabled.a",
           "libRuntime.VxsortDisabled.a", "libSystem.Native.a", "libaotminipal.a", "libstdc++compat.a"]
DATA = ("environ", "__environ", "stdout", "stderr", "stdin")

def run(cmd, **kw):
    r = subprocess.run([str(c) for c in cmd], capture_output=True, text=True, **kw)
    if r.returncode:
        sys.exit(f"FAILED: {' '.join(map(str, cmd))[:300]}\n{(r.stdout + r.stderr)[-3000:]}")
    return r.stdout

def main():
    # Ryujinx with the patches applied: tools/build_xlate.py's prepare_sources (the same tree the PC translator builds from).
    sys.path.insert(0, str(ROOT / "tools"))
    import build_xlate
    build_xlate.prepare_sources()
    env = dict(os.environ, DOTNET_CLI_TELEMETRY_OPTOUT="1", PATH=f"{DOTNET.parent}:{os.environ['PATH']}")
    lib = ROOT / "ps5" / "xlate_lib"
    run([DOTNET, "publish", lib / "ns2_xlate_ps5.csproj", "-c", "Release", "-r", "linux-x64", "-o", OUT / "publish"], env=env)
    nuget = Path.home() / ".nuget/packages/microsoft.netcore.app.runtime.nativeaot.linux-x64"
    native = sorted(nuget.iterdir())[-1] / "runtimes/linux-x64/native"
    names = sorted(set(re.findall(r"^LX [^\n]*?\blx_([A-Za-z0-9_]+)\s*[(\[,;]", SHIM.read_text(), re.M)) | set(DATA))
    syms = OUT / "rename.syms"
    syms.write_text("".join(f"{n} lx_{n}\n" for n in names))
    work = OUT / "objs"; shutil.rmtree(work, ignore_errors=True); work.mkdir(parents=True)
    inputs = []
    for src in [OUT / "publish" / "ns2_xlate_ps5.a", *(native / n for n in RT_LIBS)]:
        dst = work / src.name
        run(["objcopy", f"--redefine-syms={syms}", src, dst])
        inputs.append(dst)
    raw = OUT / "xlate_aot_raw.o"
    # GNU ld: an lld -r output's .eh_frame does not split again in the title link ("relocation is not in any piece").
    run(["ld", "-r", "-z", "muldefs", "-u", "ns2_xlate_line", "--whole-archive", inputs[0], inputs[1], "--no-whole-archive", *inputs[2:], "-o", raw])
    run(["objcopy", "-R", ".group", "--keep-global-symbol=ns2_xlate_line", "--strip-unneeded", "--keep-symbol=ns2_xlate_line", raw, OUT / "xlate_aot.o"])   # unneeded: the assembly helpers name _Rhp* aliases they never use; no COMDAT groups: a local copy must not win over the title's libunwind/libc++ ones
    undef = sorted({l.split()[-1] for l in run(["nm", "-u", OUT / "xlate_aot.o"]).splitlines()})
    print(f"xlate_aot.o: {(OUT / 'xlate_aot.o').stat().st_size >> 20} MB, {len(undef)} imports")
    (OUT / "imports.txt").write_text("\n".join(undef) + "\n")

if __name__ == "__main__":
    main()
