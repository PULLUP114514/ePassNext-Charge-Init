// ePass Next has devtmpfs at this point, but no mdev, /run or application daemon.
#include "power.h"

#include <dirent.h>
#include <fcntl.h>
#include <limits.h>
#include <linux/input.h>
#include <stdint.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>

#ifndef BMC_DIR
#define BMC_DIR "/sys/class/power_supply/epass-bmc"
#endif

static bool ReadValue(const char *path, char value[32])
{
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0)
        return false;
    ssize_t n = read(fd, value, 31);
    close(fd);
    if (n <= 0 || n == 31)
        return false;
    if (value[n - 1] == '\n')
        n--;
    value[n] = '\0';
    return n > 0;
}

static bool ReadNumber(const char *path, uint32_t *number)
{
    char buf[32];
    if (!ReadValue(path, buf))
        return false;
    uint32_t value = 0;
    for (const char *p = buf; *p; p++) {
        unsigned digit = (unsigned)(*p - '0');
        if (digit > 9 || value > (UINT32_MAX - digit) / 10)
            return false;
        value = value * 10 + digit;
    }
    *number = value;
    return true;
}

struct Battery ReadBattery(void)
{
    struct Battery b = { .percent = -1, .state = SUPPLY_UNKNOWN };
    uint32_t percent;
    if (ReadNumber(BMC_DIR "/capacity", &percent) && percent <= 100)
        b.percent = (int)percent;

    char status[32];
    if (!ReadValue(BMC_DIR "/status", status))
        return b;
    if (!strcmp(status, "Charging"))
        b.state = SUPPLY_CHARGING;
    else if (!strcmp(status, "Full"))
        b.state = SUPPLY_FULL;
    else if (!strcmp(status, "Not charging"))
        b.state = SUPPLY_IDLE;
    else if (!strcmp(status, "Discharging"))
        b.state = SUPPLY_DISCHARGING;
    return b;
}

bool ConfirmBootReady(void)
{
    uint32_t before, after, ready;
    if (!ReadNumber(BMC_DIR "/boot_epoch", &before) || !before ||
        !ReadNumber(BMC_DIR "/boot_ready", &ready))
        return false;
    if (!ready) {
        int fd = open(BMC_DIR "/boot_ready", O_WRONLY | O_CLOEXEC);
        if (fd < 0)
            return false;
        ssize_t n = write(fd, "1\n", 2);
        if (close(fd) < 0 || n != 2)
            return false;
    }
    // A C3 reset can invalidate the ACK while the first frame is being shown.
    return ReadNumber(BMC_DIR "/boot_ready", &ready) && ready == 1 &&
           ReadNumber(BMC_DIR "/boot_epoch", &after) && after == before;
}

#define KEY_BYTES (KEY_MAX / CHAR_BIT + 1)

static bool HasPowerKey(const unsigned char *keys)
{
    return (keys[KEY_0 / CHAR_BIT] & (1u << (KEY_0 % CHAR_BIT))) != 0;
}

int OpenPowerKey(void)
{
    DIR *dir = opendir("/dev/input");
    if (!dir)
        return -1;
    struct dirent *entry;
    int fd = -1;
    while ((entry = readdir(dir)) != NULL) {
        if (strncmp(entry->d_name, "event", 5))
            continue;
        fd = openat(dirfd(dir), entry->d_name, O_RDONLY | O_CLOEXEC | O_NONBLOCK);
        if (fd < 0)
            continue;
        struct input_id id;
        unsigned char keys[KEY_BYTES] = {0};
        // srgncity wires PG7 to gpio-keys as KEY_0. Exclude USB keyboards.
        if (ioctl(fd, EVIOCGID, &id) == 0 && id.bustype == BUS_HOST &&
            ioctl(fd, EVIOCGBIT(EV_KEY, sizeof(keys)), keys) >= 0 && HasPowerKey(keys))
            break;
        close(fd);
        fd = -1;
    }
    closedir(dir);
    return fd;
}

int PowerKeyDown(int fd)
{
    // A key held before the input device was probed has no queued press event.
    unsigned char keys[KEY_BYTES] = {0};
    if (ioctl(fd, EVIOCGKEY(sizeof(keys)), keys) < 0)
        return -1;
    return HasPowerKey(keys);
}
