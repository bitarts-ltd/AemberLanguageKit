/**
    @file old_pack.c
    @author Warren Mann
    @copyright
    Copyright © 2026 BitArts, Ltd (warren@bitarts.us). MIT License: see LICENSE.
    @brief
    A pack built for an ABI no loader of this header takes, for the tests.
*/

#include "aember_pack.h"

static const aember_pack_t pack = {
    .abi_major = AEMBER_PACK_ABI_MAJOR + 1,
    .abi_minor = 0,
    .id = "old",
    .name = {"Old", NULL},
    .version = "1.0.0",
    .summary = {"From another ABI", NULL},
    .author = "BitArts",
};

AEMBER_PACK_EXPORT const aember_pack_t *aember_pack_entry(const aember_host_t *host) {
    (void)host;
    return &pack;
}
