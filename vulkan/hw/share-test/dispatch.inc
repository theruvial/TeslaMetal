/* Exercise the production dispatcher, with only role aliases here. */
#define d dev.share
#define DESKTOP GPU_DESKTOP
#define APP GPU_APP
#define MEDIA GPU_MEDIA
#define BANK_BYTES 0x200000u
#define enroll(g,state,r) gpu_enroll(g,r)
#define select_owner(g,state,id) gpu_select(g,id)
#define depart(g,state,r) gpu_depart(g,r)
#define dispatch_request(g,state,...) gpu_shared_request(g,__VA_ARGS__)
#define finish_mapping(g,state,ref) gpu_finish_mapping(g,ref)
#define power(g,state,image,wake) gpu_power(g,image,wake)
