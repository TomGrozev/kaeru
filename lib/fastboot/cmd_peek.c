//
// SPDX-FileCopyrightText: 2026 LibreEcho contributors
// SPDX-License-Identifier: AGPL-3.0-or-later
//

#include <lib/common.h>
#include <lib/debug.h>
#include <lib/fastboot.h>
#include <lib/string.h>

// Single-word probe for bootloaders where the byte-wise hexdump behind
// 'oem mem read' cannot be trusted: exactly one aligned 32-bit load whose
// result is published as the 'peek' fastboot variable, with no INFO line.
static char peek_value[9];

void cmd_peek(const char* arg, void* data, unsigned sz) {
    char tok[40];
    const char* end;

    (void)data;
    (void)sz;

    const char* p = next_token(arg, tok, sizeof(tok));
    if (!tok[0]) {
        fastboot_fail("Usage: oem peek <hex-addr>");
        return;
    }

    uint64_t value = parse_hex64(tok, &end);
    if (*end || value > 0xFFFFFFFF) {
        fastboot_fail("Address is not a 32-bit number");
        return;
    }

    // Callers reach for this after 'oem mem read <addr> <len>', so a second
    // token usually means a length that this command would silently ignore.
    p = next_token(p, tok, sizeof(tok));
    if (tok[0]) {
        fastboot_fail("Usage: oem peek <hex-addr>");
        return;
    }

    uint32_t addr = (uint32_t)value;
    if (addr & 3) {
        fastboot_fail("Address must be word aligned");
        return;
    }

    npf_snprintf(peek_value, sizeof(peek_value), "%08x", (unsigned)READ32(addr));
    fastboot_publish("peek", peek_value);
    fastboot_okay("");
}

FASTBOOT_CMD(peek, "oem peek", cmd_peek, 1);
