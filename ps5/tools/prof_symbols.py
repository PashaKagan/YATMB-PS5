"""Name the offsets in prof_ps5.c's log lines ("prof:   12.3% exe+0x1234") from the linked game.

  python ps5/tools/prof_symbols.py PIE_ELF yatmb.log

PIE_ELF: the linked game with symbols, from the PC harness (YB_KEEP_PIE=<file> yb_host ...), built from the same kit
and objects as the console's (the object cache gives the same layout).
"""
import bisect, re, subprocess, sys

def symbols(elf):
    out = subprocess.run(["llvm-nm", "-n", "--defined-only", "-C", elf], capture_output=True, text=True).stdout
    addrs, names = [], []
    for l in out.splitlines():
        p = l.split(None, 2)
        if len(p) == 3 and p[1] in "tTwW":
            addrs.append(int(p[0], 16)); names.append(p[2])
    return addrs, names

def main():
    elf, log = sys.argv[1], sys.argv[2]
    addrs, names = symbols(elf)
    for line in open(log, errors="replace"):
        m = re.search(r"exe\+0x([0-9a-f]+)", line)
        if not m:
            if "prof:" in line: print(line.rstrip())
            continue
        off = int(m.group(1), 16)
        i = bisect.bisect_right(addrs, off) - 1
        name = f"{names[i]}+0x{off - addrs[i]:x}" if i >= 0 else "?"
        print(f"{line.rstrip()}  {name}")

if __name__ == "__main__":
    main()
