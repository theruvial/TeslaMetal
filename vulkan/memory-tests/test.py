"""Check VM bytes and page lifetime through instrumented IO, including failed invalidation."""
from pathlib import Path
from ctypes import CDLL, c_uint32, c_uint64
import os, subprocess, tempfile, _ctypes
root=Path(__file__).resolve().parents[1]
cc=Path(os.environ.get('CLANG_BIN','C:/Program Files/LLVM/bin'))/'clang.exe'
with tempfile.TemporaryDirectory(dir=root/'memory-tests') as tmp:
    dll=Path(tmp)/'vm.dll'
    subprocess.run([cc,'-O2','-shared','-I'+str(root/'include'),'-I'+str(root/'core'),
                    root/'memory-tests/observe.c',root/'hw/memory.c',root/'core/tvk_core.c','-o',dll],
                   cwd=tmp,env=dict(os.environ,TMP=tmp,TEMP=tmp),check=True)
    d=CDLL(str(dll))
    d.alloc.argtypes=[c_uint32,c_uint64]+[c_uint32]*4
    d.release.argtypes=[c_uint64]
    arena=(c_uint32*(1<<22))()
    def word(addr):
        return (addr-0x4000000)//4
    def allocate(n=4096,a=4096,owner=65537):
        return d.alloc(owner,n,a,4,0,0)
    d.start(arena)
    assert not d.init() and not d.mmio()
    assert not allocate(owner=65538) and not allocate(1<<48)
    a=allocate()
    assert a==0x4100000 and allocate(a=65536)==a+65536
    leaf=word(0x4021000+8*(a//4096))
    assert arena[leaf]==0xaf000000+a+0x31 and not arena[leaf+1]
    arena[word(a)]=42
    d.release(a)
    assert not arena[leaf] and allocate()==a and not arena[word(a)]
    assert d.used()==2 and not d.lost()
    d.fault(0x100c80,0)
    d.release(a)
    assert d.lost() and d.used()==2 and not allocate()
    # Independent byte offsets from the short and full arena contract.
    # A page past each pool has no valid leaf. Exhaustion cannot wrap to page zero.
    for mb in (16,32,64,96,128):
        arena=(c_uint32*(mb<<18))()
        d.start(arena)
        d.width(mb)
        if mb>=96:
            assert d.init() and not d.mmio()
            d.configure(1,1)
        assert not d.init()
        size=(mb-1-(mb>=96))<<20
        assert not allocate(size+4096)
        arena[-1]=0xa5a5a5a5
        assert allocate(size-4096)==(0x4200000 if mb>=96 else 0x4100000)
        assert arena[-1]==0xa5a5a5a5
        tail=allocate()
        assert tail==((64+mb)<<20)-4096 and arena[-1]==0
        assert not allocate() and d.used()==size//4096
        last=word((0x4100000 if mb>=96 else 0x4021000)+(tail>>12)*8)
        assert arena[last]==0xaf000000+tail+0x31
        assert not arena[last+1] and not arena[last+2]
        d.release(tail+4096)
        assert not allocate()
        d.release(tail)
        assert not arena[last] and allocate()==tail
        assert not d.lost()
    # Reuse every wired-table arena page twice, with identity and shuffled pictures.
    for mode,base in [(0,66<<20),(2,384<<20)]:
        d.start(arena)
        d.width(128)
        d.configure(1,mode)
        assert not d.init()
        for cycle in range(2):
            images=[d.alloc(65537,2<<20,65536,2,0x70,0) for _ in range(63)]
            assert images==[base+(i<<21) for i in range(63)]
            assert not d.alloc(65537,4096,65536,2,0x70,0)
            assert d.used()==126*256 and not d.lost()
            for image in reversed(images):
                d.release(image)
            assert not d.used() and not d.lost()
    # 184 MiB: every page up to 8 MiB below the end of stolen memory, filled,
    # freed and filled again. The last pages are the ones nothing used before.
    arena=(c_uint32*(184<<18))()
    d.start(arena)
    d.width(184)
    d.configure(1,1)
    assert not d.init()
    for cycle in range(2):
        images=[d.alloc(65537,2<<20,65536,2,0x70,0) for _ in range(91)]
        assert images==[(66<<20)+(i<<21) for i in range(91)]
        assert not d.alloc(65537,4096,65536,2,0x70,0)
        assert d.used()==182*256 and not d.lost()
        for image in images:
            d.release(image)
        assert not d.used() and not d.lost()
    print("sizeof(gpu)",d.gpu_bytes())
    d.start(arena)
    d.width(96)
    d.configure(1,2)
    assert not d.init()
    d.direct(1)
    assert allocate(17<<20)==0x4200000  # too big for a direct grant
    assert allocate(46<<20)==0x5300000
    assert allocate()==0x8100000
    assert not allocate(32<<20) and d.holes()==31*256-1==d.largest()
    d.start(arena)
    d.width(96)
    d.configure(1,2)
    assert not d.init()
    assert d.alloc(65537,94<<20,65536,2,0x70,0)==0xa000000
    assert d.slots()==1504 and not allocate()
    for va,phys in [(160,66),(254-1,159)]:
        i=word(0x4100000+va*2048)
        assert arena[i]==0xaf000031+(phys<<20)+65536
    assert not arena[word(0x4100000+254*2048)]
    d.release(0xa000000)
    assert not d.used() and not d.slots()
    arena=(c_uint32*(32<<18))()
    # Simulate two retired aliases, including the last upper page. Neither
    # a new direct client nor ordinary first-fit can recycle these pages.
    d.start(arena)
    d.wide()
    assert not d.init()
    d.direct(1)
    upper=allocate(16<<20)
    assert upper==0x5000000
    d.expose(0)
    d.expose(4095)
    d.release(upper)
    arena[word(upper)]=123
    arena[-1]=456
    assert not d.used() and not d.init()
    assert allocate(4094*4096)==upper+4096
    assert allocate()==0x4100000
    d.release(upper+4096)
    d.release(0x4100000)
    d.direct(0)
    assert not allocate(16<<20)
    assert allocate(15<<20)==0x4100000
    assert allocate(4094*4096)==upper+4096
    assert not allocate()
    assert arena[word(upper)]==123 and arena[-1]==456
    chunk, page, base, virtual = 65536, 4096, 0x4200000, 0xa000000
    def reset(mode=1, full=True):
        d.start(arena)
        d.wide()
        d.configure(full,mode)
        assert not d.init()
    def tiled(size, flags=0):
        return d.alloc(65537,size,chunk,2,0x70,flags)
    def pte(va):
        i=word(0x4100000+8*(va//page))
        return arena[i],arena[i+1]

    # Every other chunk is held. Total free 15 MiB, longest run 64 KiB.
    reset()
    assert tiled(chunk)==base
    d.release(base)
    blocks=[allocate(chunk) for _ in range(480)]
    assert blocks==[base+i*chunk for i in range(480)]
    for addr in blocks[::2]:
        d.release(addr)
        arena[word(addr)]=123
    size=4<<20
    assert not allocate(size) and d.holes()==3840 and d.largest()==16
    d.mode(0)
    assert not tiled(size)
    d.mode(1)
    before=d.used()
    assert tiled(size,1)==virtual and d.used()==before+1024
    for i in range(1024):
        phys=base+(i//16)*2*chunk+(i%16)*page
        assert pte(virtual+i*page)==(0xaf000000+phys+0x39,0x7000)
        assert not arena[word(phys)] and pte(phys)==(0,0)
    assert pte(virtual+size)==(0,0)
    d.release(virtual+chunk)
    d.release(base)
    assert d.used()==before+1024
    d.pending(1)
    d.release(virtual)
    assert d.drained()==1 and d.used()==before and not d.slots()
    d.pending(0)
    assert all(pte(virtual+i*page)==(0,0) for i in range(1024))
    assert [allocate(chunk) for _ in range(240)]==blocks[::2]
    assert not allocate()

    reset(2,False)
    assert tiled(chunk)==0x4100000
    middle=allocate(chunk)
    assert allocate(chunk) and allocate((31<<20)-3*chunk)
    d.release(0x4100000)
    d.release(middle+chunk)
    assert not tiled(2*chunk) and d.holes()==32
    assert not d.slots()
    reset(2)
    assert tiled(chunk+page)==virtual
    assert pte(virtual)==(0xaf000000+base+chunk+0x31,0x7000)
    assert pte(virtual+chunk)==(0xaf000000+base+0x31,0x7000)
    assert pte(virtual+chunk+page)==(0,0)
    assert tiled(page)==virtual+2*chunk and d.used()==48
    d.release(virtual)
    assert tiled(chunk)==virtual and d.used()==32
    for _ in range(12):
        assert tiled(page)
    assert d.scattered()==8
    for _ in range(40):
        assert not allocate(31<<20)
    assert d.refused()==32

    # Fail after each possible partial selection. No smaller pieces allowed.
    for n in range(5):
        reset(2)
        assert allocate((30<<20)-n*chunk-page)==base
        before=d.used()
        assert not tiled(5*chunk) and d.used()==before and not d.slots()
        assert d.holes()==n*16+1 and not d.lost()
        if n:
            assert tiled(n*chunk)==virtual
    reset(2)
    d.expose(5)
    assert allocate(14<<20)==base and tiled(chunk)==virtual
    assert pte(virtual)==(0xaf000000+0x5010000+0x31,0x7000)

    # Before publication a drain failure rolls back. All later failures pin
    # the physical and VA reservations, including failed teardown.
    for releasing in (False,True):
        for stall,fail in [(0,f) for f in range(1,7)]+[(a,0) for a in
                (0x400380,0x400384,0x400388,0x400700,0x100c80)]:
            reset(2)
            if releasing:
                assert tiled(chunk+page)==virtual
            d.fault(stall,fail)
            d.pending(1)
            if releasing:
                d.release(virtual)
            else:
                assert not tiled(chunk+page)
            kept=0 if fail==3 and not releasing else 2
            assert d.lost() and d.slots()==kept and d.used()==16*kept
            # A failed drain precedes PTE edits. Later faults follow them.
            assert bool(pte(virtual)[0]) == (releasing == (fail==3))
            d.release(virtual)
            assert d.slots()==kept and not allocate()
    d.start(arena)
    rc=d.client_lifetime()
    assert not rc, f'client lifetime failed at observe.c:{rc}'
    _ctypes.FreeLibrary(d._handle)
print('Passed ownership, alignment, PTE, zero on reuse, stuck TLB retention and all arena limits plus retired aliases, tiled scatter, faults, quota and client death')
