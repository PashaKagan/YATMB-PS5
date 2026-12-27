"""Link and sign PS5 titles with the Pit Stop builder kit (setup/ps5-bundle + zig). Shared by the smoke title and the game."""
import hashlib, json, os, shutil, subprocess, sys
from pathlib import Path

KIT = Path(os.environ.get("PS5_KIT", "/home/claude/ps5kit/x/mkw-pit-stop-0.5.0/setup"))
B = KIT / "ps5-bundle"
ZIG = KIT / "zig/zig"
ZINC = KIT / "zig/lib/include"
DEPS_INC = Path(os.environ.get("PS5_DEPS_INC", "/home/claude/deps/inc"))
CC = [str(ZIG), "clang", "-target", "x86_64-sie-ps5", "-march=znver2"]
GEN_CC = [str(ZIG), "cc", "-target", "x86_64-freebsd", "-mcpu=znver2"]   # lifted code, as Pit Stop's player builder
CXX = [str(ZIG), "clang", "--driver-mode=g++", "-target", "x86_64-sie-ps5", "-march=znver2"]
LD = [str(ZIG), "ld.lld"]
SYS_INC = ["-nostdinc", "-isystem", str(ZINC), "-isystem", str(B / "sdk_include"), "-isystem", str(DEPS_INC)]

WRAP_SYMS = ("pthread_create", "pthread_join", "pthread_detach", "fclose", "fflush", "malloc", "calloc", "realloc",
             "free", "posix_memalign", "aligned_alloc", "memalign", "malloc_usable_size", "reallocf", "reallocarray",
             "getline", "getdelim", "memcmp")
DEFSYM_CORE = (
    "qsort_r", "mkstemps", "openlog", "popen", "pclose", "open_memstream", "__xuname", "__assert",
    "__memset_chk", "regcomp", "regexec", "regfree", "regerror", "localtime_r", "newlocale", "freelocale",
    "strtod_l", "strtof_l", "dladdr", "utimensat", "localeconv_l", "strtoll_l", "strtoull_l", "strtold_l",
    "snprintf_l", "sscanf_l", "asprintf_l", "strcoll_l", "strxfrm_l", "strftime_l", "wcscoll_l", "wcsxfrm_l",
    "btowc_l", "wctob_l", "iswctype_l", "mbrlen_l", "mbrtowc_l", "mbsrtowcs_l", "mbsnrtowcs_l", "wcrtomb_l",
    "wcsnrtombs_l", "mbtowc_l", "___mb_cur_max_l", "___runetype_l", "___tolower_l", "___toupper_l",
    "__runes_for_locale", "catopen", "catgets", "catclose", "backtrace", "backtrace_symbols_fd",
    "__cxa_thread_atexit_impl",
    "arc4random", "arc4random_buf", "arc4random_uniform", "gmtime_r", "statvfs", "fstatvfs",
    "futimens", "clock_nanosleep", "getaddrinfo", "freeaddrinfo", "if_nameindex", "if_freenameindex",
    "opendir", "fdopendir", "readdir", "rewinddir", "dirfd", "closedir", "nl_langinfo", "nl_langinfo_l",
    "getpwuid_r", "posix_fallocate", "access",
    "openat", "unlinkat", "fchmodat", "fstatat", "mkdirat", "renameat", "memfd_create",
)
DEFSYM_OPT = ("localeconv", "strcasestr", "mkstemp", "readlink", "link", "symlink")
CXX_LIBS = ["libc++.a", "libc++abi.a", "libunwind.a", "libclang_rt.builtins-x86_64.a", "libps5platform.a"]

def run(cmd):
    r = subprocess.run([str(c) for c in cmd], capture_output=True, text=True)
    if r.returncode:
        sys.exit(f"FAILED: {' '.join(map(str, cmd))[:300]}\n{(r.stdout + r.stderr)[-3000:]}")
    return r.stdout

def platform_syms():
    out = run(["llvm-nm", "-g", "--defined-only", B / "lib/libps5platform.a"])
    return {l.split()[-1] for l in out.splitlines() if len(l.split()) == 3}

def link(objs, work: Path, out_dir: Path, title_id: str, title_name: str, dep_libs=(), extra_wrap=(), extra_defsym=(), linker_script=None):
    work.mkdir(parents=True, exist_ok=True); out_dir.mkdir(parents=True, exist_ok=True)
    combined = work / "combined.o"
    keep = [a for w in extra_wrap for a in ("-u", f"__wrap_{w}")]
    run([*LD, "-r", "-u", "main", "-u", "catchReturnFromMain", *keep, *objs, "-o", combined])
    ps = platform_syms()
    defs = list(DEFSYM_CORE) + [o for o in DEFSYM_OPT if f"ps5_{o}" in ps]
    local_map = work / "radv-platform-local.map"
    local_map.write_text("{\n    local:\n" + "".join(f"        {n};\n" for n in defs) + "};\n")
    agc = [B / "lib/libSceAgc.so", B / "lib/libSceAgcDriver.so"]
    flags = ["-m", "elf_x86_64", "-pie", "-z", "max-page-size=0x4000", "--hash-style=gnu",
             "-T", linker_script or B / "ld/ps5-pie-unwind.ld", "-L", B / "ld", "--eh-frame-hdr",
             *(f"--wrap={n}" for n in (*WRAP_SYMS, *extra_wrap)), *(f"--defsym={n}=ps5_{n}" for n in defs), *(f"--defsym={a}={b}" for a, b in extra_defsym),
             "--version-script", local_map, "--version-script", B / "ld/app-symbols.map", "--exclude-libs=ALL", "-e", "_start"]
    sos = sorted((B / "sdk_lib").glob("*.so"))
    inputs = [B / "lib/app_crt.o", combined, *dep_libs, *agc, "-L", B / "sdk_lib",
              "--whole-archive", B / "lib/libvulkan_radeon.ps5.a", "--no-whole-archive",
              "--start-group", *(B / "lib" / l for l in CXX_LIBS), "--end-group", "--as-needed", *sos]
    pie = work / "pie.elf"
    run([*LD, *flags, *inputs, "-o", pie])
    raw = work / "eboot.elf"
    cmd = [B / "bin/ps5-native-tool", "link", "--in", pie, "--out", raw, "--stub-dir", B / "sdk_lib"]
    for s in agc: cmd += ["--stub", s]
    cmd += ["--module-sdk", "0x02000009", "--companion-sdk", "0x08050001", "--file-name", "eboot.elf"]
    run(cmd)
    run([B / "bin/ps5-native-tool", "self", "--sign", "--in", raw, "--out", out_dir / "eboot.bin", "--magic", "0x1D3D154F"])
    run([B / "bin/ps5-native-tool", "self", "--inspect", "--file", out_dir / "eboot.bin"])
    sys_dir = out_dir / "sce_sys"; sys_dir.mkdir(exist_ok=True)
    p = json.loads((B / "sce_sys/param.json").read_text())
    p["titleId"] = title_id; p["conceptId"] = title_id[4:]
    p["contentId"] = f"UP9000-{title_id}_00-" + "".join(c for c in title_name.upper() if c.isalnum())[:16].ljust(16, "0")
    p["contentVersion"] = "01.000.000"
    p["localizedParameters"] = {"defaultLanguage": "en-US", "en-US": {"titleName": title_name}}
    (sys_dir / "param.json").write_text(json.dumps(p, indent=2))
    icon = Path(__file__).with_name("icon0.png")
    shutil.copy2(icon if icon.is_file() else B / "sce_sys/icon0.png", sys_dir / "icon0.png")
    pic = Path(__file__).with_name("pic0.png")   # the dashboard backdrop when the title is selected
    if pic.is_file(): shutil.copy2(pic, sys_dir / "pic0.png")
    mod = out_dir / "sce_module"; mod.mkdir(exist_ok=True)
    shutil.copy2(B / "sce_module/libc.prx", mod / "libc.prx")
    return out_dir / "eboot.bin"
