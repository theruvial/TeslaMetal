// SPDX-License-Identifier: MIT
// Whether the readback probe may demand that the chip writes straight into an
// IOSurface. With chip sharing on (tvkshare=1) the kext refuses every import
// from an ordinary program, and the layer copies instead. That is on purpose,
// but the probe expected imports and failed as an app (seen 2026-12-31).
#ifndef TVK_TEST_IMPORTS_H
#define TVK_TEST_IMPORTS_H
static int expect_import(int switched_off,unsigned euid,int first_imported)
{
    if (switched_off) return 0;
    if (euid==0) return 1; // root always may, so a missing import is a regression
    return first_imported;
}
#endif
