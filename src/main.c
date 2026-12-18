#include "session.h"

#include <errno.h>
#include <stdio.h>
#include <sys/mount.h>
#include <sys/reboot.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

uint64_t NowMs(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

void WaitUntil(uint64_t deadline)
{
    struct timespec ts = {
        .tv_sec = (time_t)(deadline / 1000),
        .tv_nsec = (long)(deadline % 1000) * 1000000
    };
    while (clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &ts, NULL) == EINTR)
        ;
    while (waitpid(-1, NULL, WNOHANG) > 0)
        ;
}

int main(void)
{
    if (getpid() != 1) {
        fputs("charge-init must be started by the kernel as PID 1\n", stderr);
        return 1;
    }

    // devtmpfs is mounted by the kernel. Leave /proc, data and the overlay
    // entirely to /preinit, including when charging is interrupted mid-boot.
    while (mount("sysfs", "/sys", "sysfs", MS_NOSUID | MS_NODEV | MS_NOEXEC, NULL) < 0) {
        if (errno == EBUSY)
            break;
        perror("charge-init: mount sysfs");
        WaitUntil(NowMs() + 1000);
    }
    if (RunChargeSession() == POWER_OFF) {
        sync();
        // BusyBox poweroff sends a signal to init. We are init.
        for (;;) {
            reboot(RB_POWER_OFF);
            perror("charge-init: poweroff");
            WaitUntil(NowMs() + 1000);
        }
    }

    // Never return from PID 1. The existing /preinit does the real pivot_root.
    if (umount2("/sys", MNT_DETACH) < 0)
        perror("charge-init: unmount sysfs");
    for (;;) {
        execl("/preinit", "/preinit", (char *)NULL);
        perror("charge-init: exec /preinit");
        WaitUntil(NowMs() + 1000);
    }
}
