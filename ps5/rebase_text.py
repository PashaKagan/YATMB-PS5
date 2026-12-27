import re,sys
D=0x7000000000-0x2800000000
LO,HI=0x7000000000,0x7030000000
hexre=re.compile(r'0x([0-9a-fA-F]{10})(?![0-9a-fA-F])')
namere=re.compile(r'((?<![0-9A-Za-z])[A-Za-z_]*_)(70[0-9a-fA-F]{8})(?![0-9a-fA-F])')
def fix_hex(m):
    v=int(m.group(1),16)
    if LO<=v<HI:
        s=m.group(1); r='%010x'%(v-D)
        if s.isupper() or (any(c.isupper() for c in s)): r=r.upper()
        return '0x'+r
    return m.group(0)
def fix_name(m):
    v=int(m.group(2),16); s=m.group(2); r='%010x'%(v-D)
    if any(c.isupper() for c in s): r=r.upper()
    return m.group(1)+r
def conv(t):
    return namere.sub(fix_name, hexre.sub(fix_hex,t))
if __name__=='__main__':
    src,dst=sys.argv[1],sys.argv[2]
    open(dst,'w',newline='').write(conv(open(src,newline='').read()))
