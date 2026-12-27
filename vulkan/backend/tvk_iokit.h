/* Private boundary between the Tesla platform and IOKit. SPDX-License-Identifier: MIT */
#ifndef TVK_IOKIT_H
#define TVK_IOKIT_H

/* Read the ABI enums before the platform defines macros with the same names. */
#include "tvk_abi.h"
enum { abi_vram = TVK_DOMAIN_VRAM, abi_gart = TVK_DOMAIN_GART };
#include "tvk_platform.h"
_Static_assert(abi_vram == TVK_DOMAIN_VRAM && abi_gart == TVK_DOMAIN_GART, "domain mismatch");

#ifdef TVK_SYNTAX_ONLY
#include "standins.h"
#else
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#endif

/* Test only the submit allocation failure without exhausting host memory. */
#ifdef TVK_TEST_ALLOC
void *tvk_test_calloc(size_t count, size_t size);
#define calloc tvk_test_calloc
#endif

struct tvk_candidate {
   struct tvk_platform_info info;
   uint16_t vendor;
   uint32_t service;
};

int tvk_io_open(uint32_t service, tvk_dev_t *dev);
int tvk_io_call(tvk_dev_t dev, const struct tvk_hdr *req, void *reply, size_t size, uint64_t *status);
int tvk_io_map(tvk_dev_t dev, uint32_t type, uint64_t *address, uint64_t *size);
int tvk_io_unmap(tvk_dev_t dev, uint32_t type, uint64_t address);
uint64_t tvk_io_now(void);

/* The existing platform interface cannot express an address request. */
int tvk_bo_map_placed(tvk_dev_t dev, struct tvk_bo *bo, void *address);

#endif
