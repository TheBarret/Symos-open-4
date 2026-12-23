#ifndef EXT_TOOLS_MEMTEST_H
#define EXT_TOOLS_MEMTEST_H

// codebase: 0.2.0
#include <core/cmd.h>
#include <core/ext.h>

int cmd_memtest_fn(const struct cmd_args *a);
int cmd_heaptest_fn(const struct cmd_args *a);

#endif
