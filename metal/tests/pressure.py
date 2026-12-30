"""Exercise the actual Metal allocation decision with fake Vulkan and condition messages.

The Apple runtime is unavailable on the PC. No scheduler or timing claims.
"""
from pathlib import Path
import os
import subprocess
import tempfile

here = Path(__file__).resolve().parent
clang = Path(os.environ.get('CLANG_BIN', 'C:/Program Files/LLVM/bin')) / 'clang.exe'
text = (here.parent / 'TVKMetal.m').read_text()
body = text[text.index('static BOOL allocate('):text.index('#include "Heap.inc"')]
assert 'reclaimIdle();' in body
for expression, stub in [
    ('NSDate *until=[NSDate dateWithTimeIntervalSinceNow:0.15]', 'int until=1'),
    ('[retirement lock]', 'assert(++locked==1)'),
    ('[retirement waitUntilDate:until]', 'wait_once(until)'),
    ('[retirement unlock]', 'assert(--locked==0)'),
    ('NSLog(@"', 'NSLog("'),
]:
    assert expression in body
    body = body.replace(expression, stub)

source = r"""
#include <assert.h>
#define VK_NO_PROTOTYPES
#include <vulkan/vulkan_core.h>
typedef int BOOL;
#define NO 0
#define gpu 0
#define watchMemory(...) ((void)0)
#define NSLog(...) (++logs)
static VkPhysicalDeviceMemoryProperties memory;
static int locked, calls, waits, purges, logs, pictures, inFlightWorker, timeout;
static uint64_t issuedTickets, retiredTickets;
static VkResult first, second;
static int wait_once(int until) {
    assert(locked && until && waits++==0);
    if(timeout) return 0;
    retiredTickets=issuedTickets++;
    return 1;
}
static void reclaimIdle(void) { assert(!locked && calls==1); purges++; }
static VkResult vkAllocateMemory(int d, const VkMemoryAllocateInfo *a, void *p, VkDeviceMemory *m) {
    assert(!locked && !*m && calls<2 && a->memoryTypeIndex==0 && a->allocationSize==4096);
    assert(!calls || purges==1);
    VkResult result=calls++ ? second : first;
    *m=(VkDeviceMemory)(uintptr_t)(result?13:42);
    return result;
}
""" + body + r"""
int main(void) {
    memory.memoryTypeCount=1;
    memory.memoryTypes[0].propertyFlags=VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT;
    VkMemoryRequirements r={4096,4096,1};
    VkDeviceMemory m=NULL;
    issuedTickets=1;
    first=VK_ERROR_OUT_OF_DEVICE_MEMORY;
#ifdef TVK_PRESSURE
    assert(allocate(r,&m,0,0,0) && (uintptr_t)m==42 && calls==2 && purges==1 && waits==1 && pictures==1);
    calls=purges=waits=0; m=NULL; inFlightWorker=1;
    first=second=VK_ERROR_OUT_OF_HOST_MEMORY;
    assert(!allocate(r,&m,0,0,0) && !m && !waits && calls==2 && purges==1 && logs==1);
    calls=purges=0; inFlightWorker=0; timeout=1; second=VK_SUCCESS;
    assert(allocate(r,&m,0,0,0) && calls==2 && waits==1 && pictures==2);
    calls=purges=waits=0; m=NULL; first=VK_ERROR_DEVICE_LOST;
#endif
    assert(!allocate(r,&m,0,0,0) && !m && calls==1 && !waits && !purges);
    return 0;
}
"""
with tempfile.TemporaryDirectory(dir=here) as folder:
    work = Path(folder)
    (work / 'pressure.c').write_text(source)
    for switches in ([], ['-DTVK_PRESSURE']):
        subprocess.run([clang, '-std=c11', *switches, '-I', here.parents[1] / 'vulkan/mesa/include',
                        'pressure.c', '-o', 'pressure.exe'], cwd=work, check=True,
                       env=dict(os.environ, TMP=folder, TEMP=folder))
        subprocess.run([work / 'pressure.exe'], cwd=work, check=True, timeout=10)
print('Metal retry, worker, deadline, device loss and default-off checks passed')
