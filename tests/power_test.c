#include "power.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

// BMC_DIR is "." in this test build.
static void Put(const char *name, const char *value)
{
    FILE *file = fopen(name, "w");
    assert(file && fputs(value, file) >= 0 && !fclose(file));
}

int main(void)
{
    char dir[] = "/tmp/charge-init-test-XXXXXX";
    assert(mkdtemp(dir) && !chdir(dir));
    assert(ReadBattery().percent == -1 && ReadBattery().state == SUPPLY_UNKNOWN);
    Put("status", "Charging\n");
    Put("capacity", "68\n");
    struct Battery b = ReadBattery();
    assert(b.state == SUPPLY_CHARGING && b.percent == 68);
    Put("status", "Full\n");
    Put("capacity", "100");
    assert(ReadBattery().state == SUPPLY_FULL && ReadBattery().percent == 100);
    Put("status", "Not charging\n");
    assert(ReadBattery().state == SUPPLY_IDLE);
    Put("status", "Discharging\n");
    Put("capacity", "0\n");
    assert(ReadBattery().state == SUPPLY_DISCHARGING && ReadBattery().percent == 0);
    Put("status", "Unknown\n");
    assert(ReadBattery().state == SUPPLY_UNKNOWN);
    const char *invalid[] = {"", "\n", "101", "-1", "1%", "42\n7", "4294967297",
                             "00000000000000000000000000000001", NULL};
    for (unsigned i = 0; invalid[i]; ++i) {
        Put("capacity", invalid[i]);
        assert(ReadBattery().percent == -1);
    }
    assert(!ConfirmBootReady());
    Put("boot_ready", "0\n");
    Put("boot_epoch", "0\n");
    assert(!ConfirmBootReady());
    Put("boot_epoch", "4294967295\n");
    assert(ConfirmBootReady());
    FILE *file = fopen("boot_ready", "r");
    assert(file && fgetc(file) == '1' && fgetc(file) == '\n' && !fclose(file));
    assert(ConfirmBootReady());
    Put("boot_epoch", "4294967296\n");
    assert(!ConfirmBootReady());
    Put("boot_epoch", "2\n");
    Put("boot_ready", "2\n");
    assert(!ConfirmBootReady());
    assert(!unlink("status") && !unlink("capacity"));
    assert(!unlink("boot_epoch") && !unlink("boot_ready"));
    assert(!chdir("/") && !rmdir(dir));
    puts("power OK");
    return 0;
}
