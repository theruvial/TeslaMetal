// Declaration stand-ins only. Never link.
typedef unsigned int CC_LONG;
typedef struct { unsigned int opaque[32]; } CC_SHA256_CTX;
unsigned char *CC_SHA256(const void *,CC_LONG,unsigned char *);
int CC_SHA256_Init(CC_SHA256_CTX *);
int CC_SHA256_Update(CC_SHA256_CTX *,const void *,CC_LONG);
int CC_SHA256_Final(unsigned char *,CC_SHA256_CTX *);
