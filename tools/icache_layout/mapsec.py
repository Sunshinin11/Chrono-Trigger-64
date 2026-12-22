# le as secoes de entrada do .text no .map do ld e o alinhamento de cada uma nos objetos (readelf)
import re, subprocess, sys, json, os
RE = "/opt/libdragon/bin/mips64-elf-readelf"
def parse_map(path):
    lines = open(path, encoding='latin-1').read().split('\n')
    i = next(k for k, l in enumerate(lines) if l.startswith('.text ') or l == '.text')
    secs = []
    k = i + 1
    while k < len(lines):
        l = lines[k]
        if l and not l.startswith(' '): break   # proxima secao de saida
        m = re.match(r'^ (\.text\S*)\s*$', l)
        if m:
            m2 = re.match(r'^\s+0x([0-9a-f]+)\s+0x([0-9a-f]+)\s+(\S.*)$', lines[k + 1])
            if m2: secs.append((m.group(1), int(m2.group(1), 16), int(m2.group(2), 16), m2.group(3).strip())); k += 2; continue
        m = re.match(r'^ (\.text\S*)\s+0x([0-9a-f]+)\s+0x([0-9a-f]+)\s+(\S.*)$', l)
        if m: secs.append((m.group(1), int(m.group(2), 16), int(m.group(3), 16), m.group(4).strip()))
        k += 1
    return secs
def aligns(files):
    al = {}
    for f in files:
        m = re.match(r'^(.*\.a)\((.*)\)$', f)
        path = m.group(1) if m else f
        if path in al: continue
        out = subprocess.run([RE, '-SW', path], capture_output=True, text=True).stdout
        d = {}; member = None
        for l in out.split('\n'):
            mm = re.match(r'^File: .*\((.*)\)$', l)
            if mm: member = mm.group(1); continue
            mm = re.match(r'^\s*\[\s*\d+\]\s+(\S+)\s+\S+\s+\S+\s+\S+\s+\S+\s+\S+\s+\S*\s*\S+\s+\S+\s+(\d+)\s*$', l)
            if mm and mm.group(1).startswith('.text'):
                d[(member, mm.group(1))] = int(mm.group(2))
        al[path] = d
    return al
if __name__ == '__main__':
    secs = parse_map(sys.argv[1])
    al = aligns(sorted(set(s[3] for s in secs)))
    out = []
    for name, addr, size, f in secs:
        m = re.match(r'^(.*\.a)\((.*)\)$', f)
        path, member = (m.group(1), m.group(2)) if m else (f, None)
        a = al.get(path, {}).get((member, name))
        out.append(dict(name=name, addr=addr, size=size, file=f, align=a))
    json.dump(out, open(sys.argv[2], 'w'))
    miss = [o for o in out if o['align'] is None and o['size'] > 0]
    print(len(out), 'secoes;', len(miss), 'sem alinhamento', [m['name'] for m in miss[:5]])
