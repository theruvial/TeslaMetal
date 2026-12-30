// SPDX-License-Identifier: MIT
// CoreDisplay's display pipe makes a 1D array of three R32Float layers for red, green and blue. When the display reports
// no gamma it asks for length 0 and stops WindowServer on nil (m_combinedLUTTexture, test Mac 2026-12-30 09:08).
// It gets a table that leaves every colour as it is. The staging buffer (m_combinedLUTBuffer) and the copy are empty as well.
enum { NEUTRAL_ENTRIES=1024, NEUTRAL_BUFFER=4096 };
static int neutralGiven;
static void neutralRamp(float *v,unsigned n){for(unsigned i=0;i<n;i++)v[i]=(float)i/(n-1);}
static BOOL wantsNeutral(MTLTextureDescriptor *d){
    return !d.width&&d.textureType==MTLTextureType1DArray&&d.pixelFormat==MTLPixelFormatR32Float&&d.arrayLength==3&&
        d.height==1&&d.mipmapLevelCount==1;
}
// CoreDisplay asks for a new one with every picture. Filling it takes three waits on the chip, about 9 of the 50 ms of a
// picture (test Mac 2026-12-30 11:01), so one table is filled and lent out. Nobody can write into it: see `neutral`.
static TVTexture *lend(TVTexture *b);
static TVTexture *neutralTable(MTLTextureDescriptor *d){
    if(!wantsNeutral(d))return nil;
    static TVTexture *kept;
    @synchronized([TVTexture class]){
        if(kept&&kept->usage==d.usage&&kept->storage==d.storageMode){
            TVTexture *t=lend(kept);
            t->neutral=YES;
            return t;
        }
    }
    MTLTextureDescriptor *full=[MTLTextureDescriptor new];
    full.textureType=d.textureType;full.pixelFormat=d.pixelFormat;full.arrayLength=3;full.usage=d.usage;
    full.storageMode=d.storageMode;full.width=NEUTRAL_ENTRIES;full.height=1;full.depth=1;full.mipmapLevelCount=1;full.sampleCount=1;
    TVTexture *t=makeTexture(full,NO);
    if(!t)return nil;
    float ramp[NEUTRAL_ENTRIES];
    neutralRamp(ramp,NEUTRAL_ENTRIES);
    for(unsigned i=0;i<3;i++)
        if(!pixels(t,ramp,sizeof ramp,MTLRegionMake2D(0,0,NEUTRAL_ENTRIES,1),0,i,YES))return nil;
    t->neutral=YES;
    @synchronized([TVTexture class]){kept=t;}
    __atomic_store_n(&neutralGiven,1,__ATOMIC_RELEASE);
    NSLog(@"TVKMetal color table of length 0: neutral one given");
    return t;
}
