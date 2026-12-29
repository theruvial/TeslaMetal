# Compare clang's own subclass layouts with known slots of the Monterey family. The dump includes
# two Itanium address-point words before method zero. No SDK file is inspected.
BEGIN {
    expected["TVKAccel",18]="free"
    expected["TVKAccel",183]="probe"
    expected["TVKAccel",184]="start"
    expected["TVKAccel",185]="stop"
    expected["TVKAccel",239]="newUserClient"
    expected["TVKAccel",266]="acceleratorDidLock"
    expected["TVKAccel",349]="ktraceStateChanged"
    expected["TVKDisplay",266]="init"
    expected["TVKDisplay",297]="disableFlipInterrupt"
    expected["TVKDisplayPipe",266]="init"
    expected["TVKDisplayPipe",317]="isCurrentModeAcceleratorBacked"
    expected["TVKResource",35]="initSurfaceBuffer"
    expected["TVKResource",78]="gartEvent"
    expected["TVKSysMemory",35]="init"
    expected["TVKSysMemory",65]="_RESERVEDIOAccelSysMemory5"
    expected["TVKVidMemory",35]="init"
    expected["TVKVidMemory",68]="_RESERVEDIOAccelVidMemory5"
    expected["TVKMemoryMap",35]="init"
    expected["TVKMemoryMap",56]="redirect"
    expected["TVKEvents",18]="free"
    expected["TVKEvents",35]="init"
    expected["TVKEvents",94]="_RESERVEDIOAccelEventMachineFast5"
    expected["TVKTask",35]="init"
    expected["TVKSurface",300]="copyFromBuffer"
    expected["TVKSurface",333]="_pure335"
    expected["TVK2DContext",300]="getOwningTask"
    expected["TVK2DContext",361]="_pure363"
    expected["TVKDeviceControl",266]="vendor_doDeviceAttribute"
    expected["TVKDeviceControl",275]="_RESERVEDAppleGraphicsDeviceControl7"
    expected["TVKTask",50]="freeWaitToAllocGPUAddress"
}
/^Vtable for / {
    name=$3
    gsub(/'/, "", name)
    next
}
/^$/ { name="" }
name && $2=="|" && $1~/^[0-9]+$/ {
    slot=$1-2
    if ((name,slot) in expected && index($0, "::" expected[name,slot] "("))
        delete expected[name,slot]
}
END {
    for (key in expected) {
        split(key, loc, SUBSEP)
        print "Missing or shifted:", loc[1], loc[2], expected[key]
        failed=1
    }
    exit failed
}
