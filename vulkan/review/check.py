"""Replay raw 1-7 against Misty's successful steps without importing a writer.

Only observations from the IO boundary enter the comparison. See README.md
for the exact substitutions made to the two hardware experiments.
"""
import hashlib
import json
from pathlib import Path
from struct import iter_unpack, pack, pack_into
import subprocess
import sys
import tempfile

HERE = Path(__file__).resolve().parent
REF = json.loads((HERE / 'reference.json').read_bytes())
BASE = 0x4000000
IB = 0x4064000
PUSH = 0x4066000
SEM = 0x4068000
PUT = 0xc0208c
USER = 0x4100000


def equal(actual, expected, label):
    if actual == expected:
        return
    if isinstance(actual, (list, bytes, bytearray)):
        for i, (x, y) in enumerate(zip(actual, expected)):
            if x != y:
                raise ValueError(f'{label} at {i:#x}: {x} != {y}')
        raise ValueError(f'{label} length {len(actual)} != {len(expected)}')
    raise ValueError(f'{label}: {actual} != {expected}')


def digest(data):
    return hashlib.sha256(data).hexdigest()


def pages(regions):
    return [a+i for a, size in regions.items() for i in range(0, size, 4096)]


def table(mapped, protected):
    result = bytearray(0x40000)
    for va in mapped:
        # The low bits 31 are present in every captured valid leaf. Restrict
        # driver commands to GPU reads (bit 3). Upper words all remain zero.
        flags = 0x39 if va in protected else 0x31
        pack_into('<Q', result, va // 4096 * 8, 0xaf000000 + va + flags)
    return result


def instance(test, run):
    words = {int(k,16): v for k,v in run['instance'].items()}
    words[0x4254] = 10 << 16
    words[0xe004] = words[0xe024] = 0x4ffffff
    # Frozen RAMHT byte offsets, derived from the three 12-bit
    # chunks of each name. Require all other slots to be completely zero.
    for off, name, obj in ((0xc278, 0xbeef0201, 0xe02), (0xc260, 0xbeef0202, 0xe02),
                           (0xca78, 0xbeef0301, 0xe04)):
        words[off], words[off+4] = name, obj
    del words[0x6018]
    obj = words.pop(0x601c)
    equal(words[0xe060],0x8697 if test == 6 else 0x5039,'captured engine')
    # All four ABI objects are installed at channel creation, before raw
    # chooses which one to exercise. Mesa name 5097 selects NVAF class 8697.
    for i,(pos,name,cls) in enumerate(((0xd390,0xbeef5039,0x5039),
                                       (0xd6e0,0xbeef5097,0x8697),
                                       (0xd458,0xbeef50c0,0x50c0),
                                       (0xd330,0xbeef502d,0x502d))):
        words[pos], words[pos+4] = name, obj+i
        words[0xe060+16*i] = cls
    image = bytearray(65536)
    for off, v in words.items():
        pack_into('<I', image, off, v)
    return image


def layout(test):
    # First-fit BOs, independently pinned to the raw test ABI and sizes.
    old = [int(k,16) for k in REF['resources']]
    if test == 6:
        new = [0x4100000,0x4140000,0x4150000,0x4160000,0x4170000,
               0x4180000,0x41a0000,0x41c0000,0x4200000]
        return 0x4141000, dict(zip(old[2:], new))
    return USER, dict(zip(old[:2], [USER+4096, USER+8192])) if test == 5 else {}


def packets(test, relocate):
    out = []
    for i in {4:(0,), 5:(2,), 6:(3,4,5)}.get(test, ()):
        stream = REF['streams'][i]
        data = bytearray.fromhex(stream)
        if test in (4,5):
            data[0:0] = bytes(128)
        if i in (2,3):
            equal(data[132:136], pack('<I',3), 'reference object')
            pack_into('<I', data, 132, 0xbeef5039 if test == 5 else 0xbeef5097)
        for j, (v,) in enumerate(iter_unpack('<I', data[:-28])):
            for old, new in relocate.items():
                if old <= v < old + REF['resources'][hex(old)][0]:
                    pack_into('<I', data, 4*j, new+v-old)
        pack_into('<I', data, len(data)-8, len(out)+1)
        out.append(data)
    return out


def registers(test, nbo):
    c = REF['copy']['writes']
    d = REF['draw']['writes']
    tlb = d['P0-invalidate'] if test == 6 else c['F-invalidate']
    up = c['graphics-on'] + c['C-fifo'] + c['F-upload']
    bind = d['R-bind'] if test == 6 else c['D-bind']
    unbind = d['P4-unbind'] if test == 6 else c['I-unbind']
    puts = [[PUT,3],[PUT,5],[PUT,7]] if test == 6 else c['G3-put']
    down = [[0x2500,0],[0x3250,0],[0x3200,0],[0x200,0xc0912111]]
    flush = [[0x70000,1]]
    invalidate = flush + tlb
    start = flush*2 + up
    if test == 2:
        return start + down
    if test == 3:
        return start + invalidate*2 + down
    submit = [word for put in puts for word in (flush[0],put)]
    return (start + invalidate*nbo + flush*2 + invalidate + bind + submit
            + unbind + flush + invalidate*nbo + down)


def replay(test, events):
    run = REF['draw' if test == 6 else 'copy']
    user_push, moves = layout(test)
    buffers = {new: REF['resources'][hex(old)][0] for old,new in moves.items()}
    if test != 2:
        buffers[user_push] = 4096
    old_buffers = {int(k,16): v[0] for k,v in REF['resources'].items()
                   if test == 6 or int(k,16) < USER}
    old_vm = table([IB,PUSH,SEM]+pages(old_buffers), ())
    equal(digest(old_vm), run['page_table'], 'captured VM')
    private = [IB,IB+4096,PUSH,SEM]
    expected = bytearray(USER-BASE)
    if test >= 4:
        expected[0x10000:0x20000] = instance(test, run)
    else:
        pack_into('<I',expected,0x10200,run['instance']['0x200'])
    expected[0x21000:0x61000] = table(private+pages(buffers),private[:3])
    expected[0x62000] = 1
    equal(digest(expected[0x62000:0x63000]), run['playlist'], 'captured playlist')
    streams = packets(test, moves)
    mem = bytearray([0xcd])*(USER-BASE)
    pending, regs, traced = {}, [], []
    flushed, wiped = False, False
    fetched = []
    user_image = bytearray(4096)
    batch = slot = 0

    def controls():
        if test < 4:
            equal(mem, expected, 'cycle control image')
            return
        equal(digest(mem[0x80000:0xd6000]), REF['context'], 'GR image')
        equal(mem[:0x80000], expected[:0x80000], 'low arena')
        equal(mem[0xd6000:], expected[0xd6000:], 'high padding')

    for tag,a,v in events:
        if tag in ('Z','M'):
            size = v if tag == 'Z' else 4
            if not (BASE <= a and a+size <= 0x5000000 and size and not (a|size)&3):
                raise ValueError(f'bad store {a:x} size {size:x}')
            if not wiped:
                equal((tag,a,v),('Z',BASE,0x1000000),'first wipe')
                wiped = True
                mem[:] = bytes(len(mem))
            elif a >= USER:
                equal((tag,v),('Z',buffers.get(a)),'BO wipe')
            elif tag == 'Z':
                if a+v > USER:
                    raise ValueError('crossing into BOs')
                mem[a-BASE:a-BASE+v] = bytes(v)
            else:
                pack_into('<I',mem,a-BASE,v)
            flushed = False
        elif tag == 'A':
            equal(buffers.get(a),v,'BO map')
            equal(a in pending,False,'duplicate BO')
            pending[a] = bytearray(v)
            start = a
            flushed = False
        elif tag == 'D':
            if a < start or a&3 or a-start+4 > len(pending[start]):
                raise ValueError('BO write out of range')
            pack_into('<I',pending[start],a-start,v)
        elif tag == 'P':
            traced.append((a,v))
        elif tag == 'W':
            if a == 0x70000:
                regs.append([a,v])
                equal(v,1,'flush')
                flushed = True
                continue
            regs.append([a,v])
            if a in (0x100c80,PUT,0x2604) and v:
                equal(flushed,True,'publish without flush')
            if test == 3 and a == 0x100c80 and regs.count([a,v]) == 1:
                controls()
            if a == 0x2604 and v == 0x80040142:
                controls()
            if a != PUT:
                continue
            equal(sorted(pending),sorted(buffers),'BO set')
            for old,new in moves.items():
                sha = REF['resources'][hex(old)][1]
                if batch == 2 and old == USER:
                    sha = digest(pack('<I',0xff0000ff)*65536)
                equal(digest(pending[new]),sha,f'BO {old:x}->{new:x}')
            data = streams[batch]
            parts = [(PUSH,data[:128])] if not batch else []
            parts += [(user_push,data[0 if batch else 128:-28]),(PUSH+128,data[-28:])]
            for va, payload in parts:
                pack_into('<II', expected, IB-BASE+slot*8, va, len(payload)*256)
                fetched.extend((va+4*j, v) for j,(v,) in enumerate(iter_unpack('<I',payload)))
                slot += 1
                if va == user_push:
                    user_image[:len(payload)] = payload
                    equal(pending[va],user_image,'user push including unused tail')
                else:
                    expected[va-BASE:va-BASE+len(payload)] = payload
            controls()
            equal(v,slot,'IB cursor')
            pending.clear()
            batch += 1
        else:
            raise ValueError(tag)
    equal(wiped,True,'initial zeroing')
    equal(regs,registers(test,len(buffers)),'ordered MMIO')
    equal(batch,len(streams),'batches')
    equal(pending,{},'unsubmitted')
    expected[0x10020:0x10038] = bytes(24)
    expected[0x21000:0x61000] = table(private,private[:3])
    controls()
    equal(traced,fetched,'fetched methods')
    return len(regs), len(fetched)


def read_trace(path):
    groups = {}
    test = None
    with path.open() as f:
        for line in f:
            tag,a,v = line.split()
            a,v = int(a,16),int(v,16)
            if tag == 'G':
                test = a
                if test in groups:
                    raise ValueError('duplicate test')
                groups[test] = []
            elif test is not None:
                groups[test].append((tag,a,v))
    return groups


def mutations(events):
    # Flip one field at a time on a previously passing trace. These include
    # unused fields that a method-only interpreter can overlook.
    checks = [('W',0x2600),('W',0x400328),('W',PUT),('M',0x4014254),
              ('M',0x4041320),('M',IB+4),('M',PUSH+128),('D',USER+4096),
              ('P',USER)]
    checks.append(next((tag,a) for tag,a,v in events if tag=='M' and 0x4080000<=a<0x40d6000))
    for tag,a in checks:
        i = next(i for i,row in enumerate(events) if row[:2]==(tag,a))
        damaged = events[:]
        damaged[i] = (tag,a,events[i][2]^1)
        try:
            replay(5, damaged)
        except ValueError:
            continue
        raise RuntimeError(f'missed mutation {tag} {a:x}')
    print(f'rejected {len(checks)} trace mutations')


def main():
    with tempfile.TemporaryDirectory(dir=HERE) as temp:
        trace = Path(temp)/'trace'
        if len(sys.argv) == 1:
            subprocess.run([sys.executable,'-B','fake/test.py','--trace',str(trace)],
                           cwd=HERE.parent, check=True)
        elif len(sys.argv)==3 and sys.argv[1]=='--trace':
            trace = Path(sys.argv[2])
        else:
            raise SystemExit('usage: python -B review/check.py [--trace FILE]')
        groups = read_trace(trace)
        equal(groups[1], [], 'read-only writes')
        equal(groups[2].pop(0), ('W',0x1100,8), 'inherited bus fault')
        for case,work in ((2,2),(7,5)):
            rows = groups[case]
            cut = rows.index(('Z',BASE,0x1000000),1)
            replay(work,rows[:cut])
            replay(work,rows[cut:])
        print('raw 1 read-only, raw 2 both cycles and raw 7 both clients match')
        for case in (3,4,5,6):
            count, words = replay(case, groups[case])
            print(f'raw {case} matches with documented deltas, {count} MMIO writes, {words} command words')
        mutations(groups[5])


if __name__ == '__main__':
    main()
