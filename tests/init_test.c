// Exercise the real PID 1 dispatch with all privileged operations replaced.
#define main ChargeEntry
#define getpid TestPid
#define mount TestMount
#define umount2 TestUnmount
#define reboot TestPowerOff
#define sync TestSync
#define execl TestExec
#include "main.c"
#undef main

#include <assert.h>
#include <setjmp.h>
#include <stdarg.h>
#include <stdbool.h>
#include <string.h>

static jmp_buf finished;
static enum ChargeAction action;
static bool mounted, synced;
static pid_t pid;
enum { EnteredPreinit = 1, RequestedPowerOff };

pid_t TestPid(void) { return pid; }

int TestMount(const char *what, const char *where, const char *type,
              unsigned long flags, const void *data)
{
    assert(!mounted && !strcmp(what, "sysfs") && !strcmp(where, "/sys"));
    assert(!strcmp(type, "sysfs") && (flags & MS_NOEXEC) && !data);
    mounted = true;
    return 0;
}

int TestUnmount(const char *where, int flags)
{
    assert(mounted && !strcmp(where, "/sys") && flags == MNT_DETACH);
    mounted = false;
    return 0;
}

void TestSync(void) { synced = true; }

int TestPowerOff(int command)
{
    assert(synced && command == RB_POWER_OFF);
    longjmp(finished, RequestedPowerOff);
}

int TestExec(const char *path, const char *arg, ...)
{
    assert(!mounted && !synced && !strcmp(path, "/preinit") && !strcmp(arg, path));
    va_list args;
    va_start(args, arg);
    assert(va_arg(args, char *) == NULL);
    va_end(args);
    longjmp(finished, EnteredPreinit);
}

enum ChargeAction RunChargeSession(void)
{
    assert(mounted && pid == 1);
    return action;
}

static void CheckEntry(enum ChargeAction expected, int outcome)
{
    action = expected;
    int actual = setjmp(finished);
    if (actual == 0) {
        ChargeEntry();
        assert(0 && "PID 1 returned");
    }
    assert(actual == outcome);
}

int main(void)
{
    pid = 42;
    assert(ChargeEntry() == 1 && !mounted);
    pid = 1;
    CheckEntry(START_SYSTEM, EnteredPreinit);
    CheckEntry(POWER_OFF, RequestedPowerOff);
    puts("init OK");
    return 0;
}
