/* Spawn before using IOKit in the child. SIGKILL skips every normal close. */
#include "raw.h"
#include <spawn.h>
#include <signal.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>
#include <errno.h>
extern char **environ;
static char *program;

void raw_pause(void) { usleep(10000); }

static int die_after_put(intptr_t dev) {
    (void)dev;
    return kill(getpid(), SIGKILL) ? -errno : -EIO;
}

int raw_mac_kill(void) {
    pid_t child;
    char *args[] = {program, "--victim", NULL};
    int err = posix_spawn(&child, program, NULL, NULL, args, environ);
    if (err) return -err;
    for (int i = 0; i < 3000; ++i) {
        int status;
        pid_t result = waitpid(child, &status, WNOHANG);
        if (result == child)
            return WIFSIGNALED(status) && WTERMSIG(status) == SIGKILL ? 0 : -EIO;
        if (result < 0 && errno != EINTR) return -errno;
        raw_pause();
    }
    return -ETIMEDOUT;
}

int main(int argc, char **argv) {
    program = argv[0];
    if (argc == 3 && !strcmp(argv[1], "--full")) return raw_full(argv[2]);
    if (argc == 2 && !strcmp(argv[1], "--clocks")) return raw_clocks();
    if (argc == 2 && !strcmp(argv[1], "--heat")) return raw_heat();
    if (argc == 2 && !strcmp(argv[1], "--status")) return raw_metrics();
    if (argc == 2 && !strcmp(argv[1], "--import")) return raw_import();
    if (argc == 3 && (!strcmp(argv[1], "--system") || !strcmp(argv[1], "--require-system")))
        return raw_system(argv[2], !strcmp(argv[1], "--require-system")) != 0;
    if (argc == 2 && !strcmp(argv[1], "--victim"))
        return raw_victim(die_after_put) ? 1 : 2;
    if (argc != 3 || strlen(argv[1]) != 1 || *argv[1] < '1' || *argv[1] > '7') return 2;
    unsigned step = *argv[1] - '0';
    return raw_run(step, step, argv[2], NULL) != 0;
}
