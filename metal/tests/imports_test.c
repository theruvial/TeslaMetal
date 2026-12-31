// SPDX-License-Identifier: MIT
#include <assert.h>
#include <stdio.h>
#include "imports.h"

int main(void)
{
    // switched off by TVK_NO_SURFACE_IMPORT: nobody imports
    assert(!expect_import(1,0,1) && !expect_import(1,501,0));
    // root may always import, so a missing import stays a failure
    assert(expect_import(0,0,0));
    // an ordinary program is measured by what its first surface got
    assert(!expect_import(0,501,0));
    assert(expect_import(0,501,1));
    puts("Surface import expectations passed.");
    return 0;
}
