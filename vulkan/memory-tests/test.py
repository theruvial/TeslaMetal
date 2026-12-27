"""Check VM bytes and page lifetime through instrumented IO, including failed invalidation."""
from pathlib import Path
from ctypes import CDLL, c_uint32, c_uint64
import os, subprocess, tempfile, _ctypes
root=Path(__file__).resolve().parents[1]
cc=Path(os.environ.get('CLANG_BIN','C:/Program Files/LLVM/bin'))/'clang.exe'
with tempfile.TemporaryDirectory(dir=root/'memory-tests') as tmp:
    dll=Path(tmp)/'vm.dll'
    subprocess.run([cc,'-O2','-shared','-I'+str(root/'include'),'-I'+str(root/'core'),
                    root/'memory-tests/observe.c',root/'hw/memory.c','-o',dll],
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
    # Independent byte offsets from the 64-80 / 64-96 MiB arena contract.
    # A page past each pool has no valid leaf. Exhaustion cannot wrap to page zero.
    for mb in (16,32):
        arena=(c_uint32*(mb<<18))()
        d.start(arena)
        if mb==32:
            d.wide()
        assert not d.init()
        size=(mb-1)<<20
        assert not allocate(size+4096)
        arena[-1]=0xa5a5a5a5
        assert allocate(size-4096)==0x4100000
        assert arena[-1]==0xa5a5a5a5
        tail=allocate()
        assert tail==((64+mb)<<20)-4096 and arena[-1]==0
        assert not allocate() and d.used()==size//4096
        last=word(0x4021000+(tail>>12)*8)
        assert arena[last]==0xaf000000+tail+0x31
        assert not arena[last+1] and not arena[last+2]
        d.release(tail+4096)
        assert not allocate()
        d.release(tail)
        assert not arena[last] and allocate()==tail
        assert not d.lost()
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
    _ctypes.FreeLibrary(d._handle)
print('Passed ownership, alignment, PTE, zero on reuse, stuck TLB retention and both arena limits plus retired aliases')
