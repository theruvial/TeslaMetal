/* Keep test binaries independent of SDK and OS-specific death handling. */
#ifndef TVK_RAW_H
#define TVK_RAW_H
#include <stdint.h>
typedef int (*raw_kill_fn)(intptr_t);
int raw_metrics(void);
int raw_clocks(void);
int raw_heat(void);
int raw_full(const char *action);
int raw_import(void);
int raw_system(const char *dir, int required);
int raw_run(unsigned first, unsigned last, const char *output_dir, raw_kill_fn kill_client);
int raw_victim(raw_kill_fn kill_client);
#endif
