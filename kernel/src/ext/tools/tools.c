#include <stdbool.h>
#include <stdint.h>
#include <core/arch/pic.h>
#include <core/version.h>
#include <core/kprintf.h>
#include <core/klog.h>
#include <core/cmd.h>
#include <core/ext.h>
#include <core/loop.h>

#include <core/services/package.h>
#include <core/services/cronjob.h>

#include <core/network/net.h>
#include <core/network/e1000e.h>

#include <ext/tools/memtest.h>
#include <ext/tools/vheap.h>


/* tools.h is an umbrella of additional commands and functions without adding a new extension */

/* codebase: 0.4.0 */

/* memtest.h */
SYM_COMMAND(memtest, "", "Perform memory test", cmd_memtest_fn);

/* loop.h */
SYM_COMMAND(ps, "", "Display thread status", cmd_loop_info_fn);

/* vheap.h */
SYM_COMMAND(memm, "", "Display heap status", cmd_heapmap_fn);

/* package.h */
SYM_COMMAND(mods, "", "Display embedded modules", cmd_pkg_list);

/* pic.h */
SYM_COMMAND(lapic, "", "Display LAPIC status", cmd_lapic_fn);

/* cronjob.h */
SYM_COMMAND(cron, "", "Display cronjob status", cmd_cron_info_fn);

/* net.h */
SYM_COMMAND(net, "", "Display network status", cmd_net_info_fn);
//SYM_COMMAND(nett, "", "Perform network selftest", net_selftest);

/* extension greeter */
static int tools_ext_init(void) { return 0; }
SYM_EXTENSION(extra, tools_ext_init, EXT_PRIO_APPLET);
