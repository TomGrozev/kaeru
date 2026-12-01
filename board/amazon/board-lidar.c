//
// SPDX-FileCopyrightText: 2026 Tom Grozev <1491414+TomGrozev@users.noreply.github.com>
// SPDX-License-Identifier: AGPL-3.0-or-later
//

#include <board_ops.h>

#define BOARD_NAME "Echo Plus 2nd Gen"

// Amazon gates every unlock decision (boot, fastboot handlers) on the return
// value of this predicate. It reads the `unlock_code` idme record and returns
// 1 when the record is non-empty, so forcing 1 gives unrestricted fastboot.
//
// The stock LK entry is 0x41E0196C: `push {r4, lr}; sub sp, #0x100`, then a
// memset, then an idme read of the literal that resolves to "unlock_code". The
// string-offset table before it ends exactly at this address. The Echo Plus 2
// unlock kit uses 0x41E01968, which is the last dword of that table, not an
// entry point.
#define UNLOCK_CHECK_FUNC_ADDR 0x41E0196C

// Every address below comes from the stock LK in the 2026-11-10 readback:
// the "fastboot_init()" printf call at 0x41E1D06C, the two command
// registrations at 0x41E1D112 ("flash:") and 0x41E1D126 ("erase:"), and the
// handlers they register (0x41E1E5B0 and 0x41E1E6F8).
#define FASTBOOT_INIT_PRINTF_CALL_ADDR 0x41E1D06C
#define FB_REGISTER_FLASH_ADDR 0x41E1D112
#define FB_REGISTER_ERASE_ADDR 0x41E1D126
#define FB_CMD_FLASH_FUNC_ADDR 0x41E1E5B0
#define FB_CMD_ERASE_FUNC_ADDR 0x41E1E6F8

static bool unlocked_critical;

static inline void cmd_flash(const char* arg, void* data, unsigned sz) {
    ((void (*)(const char*, void*, unsigned))(FB_CMD_FLASH_FUNC_ADDR | 1))(arg, data, sz);
}

static inline void cmd_erase(const char* arg, void* data, unsigned sz) {
    ((void (*)(const char*, void*, unsigned))(FB_CMD_ERASE_FUNC_ADDR | 1))(arg, data, sz);
}

static bool is_partition_protected(const char* partition) {
    // BOOT1 carries device-unique data and expdb holds the Kaeru stage once
    // the chain is installed, so neither may be written or erased even after
    // `fastboot flashing unlock_critical`.
    if (strcmp(partition, CONFIG_BOOTLOADER_PARTITION_NAME) == 0 ||
        strcmp(partition, "boot1") == 0) {
        return true;
    }

    // The rest of the boot chain stays writable only behind the explicit
    // critical unlock.
    if (strcmp(partition, "preloader") == 0 || strcmp(partition, "boot0") == 0 ||
        strcmp(partition, "tee1") == 0 || strcmp(partition, "tee2") == 0 ||
        strcmp(partition, "lk_a") == 0 || strcmp(partition, "lk_b") == 0) {
        return !unlocked_critical;
    }

    return false;
}

static void critical_op_fail(const char* msg) {
    fastboot_info("");
    fastboot_info(msg);
    fastboot_info("This may BRICK your device with NO WAY TO RECOVER!");
    fastboot_info("You may allow this if you know what you're doing with:");
    fastboot_info("'fastboot flashing unlock_critical'");
    fastboot_info("You will be on your own from then on.");
    fastboot_fail("Partition is protected");
}

static void cmd_flash_wrapper(const char* arg, void* data, unsigned sz) {
    const char* part = skip_spaces(arg);

    if (is_partition_protected(part)) {
        critical_op_fail("You are attempting to flash to a critical partition.");
        return;
    }

    cmd_flash(arg, data, sz);
}

static void cmd_erase_wrapper(const char* arg, void* data, unsigned sz) {
    const char* part = skip_spaces(arg);

    if (is_partition_protected(part)) {
        critical_op_fail("You are attempting to erase a critical partition.");
        return;
    }

    cmd_erase(arg, data, sz);
}

static void cmd_unlock_critical(const char* arg, void* data, unsigned sz) {
    unlocked_critical = true;
    fastboot_okay("");
}

static void cmd_lock_critical(const char* arg, void* data, unsigned sz) {
    unlocked_critical = false;
    fastboot_okay("");
}

static void fastboot_init_hook(const char* arg) {
    // Register before LK registers its own flash and erase handlers. The
    // board_early_init patches below remove those stock registrations, so
    // ours is the only handler for either command.
    fastboot_register("flash:", cmd_flash_wrapper, 1);
    fastboot_register("erase:", cmd_erase_wrapper, 1);
    fastboot_register("flashing unlock_critical", cmd_unlock_critical, 1);
    fastboot_register("flashing lock_critical", cmd_lock_critical, 1);
}

void board_early_init(void) {
    printf("Entering early init for %s\n", BOARD_NAME);
    FORCE_RETURN(UNLOCK_CHECK_FUNC_ADDR, 1);

    // Replace the "fastboot_init()" printf call with our registration hook,
    // then drop the stock flash/erase registrations it would add.
    PATCH_CALL(FASTBOOT_INIT_PRINTF_CALL_ADDR, &fastboot_init_hook, TARGET_THUMB);
    NOP(FB_REGISTER_FLASH_ADDR, 2);
    NOP(FB_REGISTER_ERASE_ADDR, 2);
}

void board_late_init(void) {
    printf("Entering late init for %s\n", BOARD_NAME);
}

// The kernel reserves its ramoops region inside the bootimg window that the
// stock region list at 0x41E2FFC0 already maps (0x40080000 + 0x04000000 =
// 0x40080000..0x4407FFFF): probe word at 0x43800000, ramoops at 0x43810000
// through 0x4386FFFF. That keeps it clear of the stock ramdisk_addr0 at
// 0x44000000, of ATF at 0x43000000..0x43030000, and of the download window
// fastboot stages its own transfers through.
// The second window is the entry-probe reservation: 0x43ff0000 through
// 0x43ffffff, ending exactly at the stock ramdisk_addr0 of 0x44000000 and
// inside the bootimg window this region list already maps.  It lets a fetch
// distinguish a handover failure from a lost ramoops window: if the 0x43ff0800
// marker survives while the 0x43860700 marker does not, the kernel reached
// primary_entry and only the ramoops band was cleared or reused.  The region
// is no-map in the selected DTB, so no driver claims it.
static const struct {
    char name[12];
    uint32_t base;
    uint32_t size;
} mem_regions[] = {
        {"ramoops", 0x43810000, 0x60000},
        {"entryprobe", 0x43ff0000, 0x10000},
};

bool mem_region_find(const char* name, uint32_t* base, uint32_t* size) {
    for (uint32_t i = 0; i < ARRAY_SIZE(mem_regions); i++) {
        if (strcmp(name, mem_regions[i].name) == 0) {
            *base = mem_regions[i].base;
            *size = mem_regions[i].size;
            return true;
        }
    }

    return false;
}
