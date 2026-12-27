/* STAND-IN for Darwin <dirent.h>. */
#ifndef _WB_DIRENT_H_
#define _WB_DIRENT_H_
#include <sys/types.h>
typedef struct __dirstream DIR;
struct dirent {
   ino_t d_ino;
   uint16_t d_reclen;
   uint8_t d_type;
   uint8_t d_namlen;
   char d_name[256];
};
#define DT_UNKNOWN 0
#define DT_FIFO 1
#define DT_CHR 2
#define DT_DIR 4
#define DT_BLK 6
#define DT_REG 8
#define DT_LNK 10
#define DT_SOCK 12
DIR *opendir(const char *);
struct dirent *readdir(DIR *);
int closedir(DIR *);
void rewinddir(DIR *);
#endif
