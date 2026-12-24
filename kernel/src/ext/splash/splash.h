#ifndef EXT_SPLASH_SPLASH_H
#define EXT_SPLASH_SPLASH_H

#include <stdbool.h>

bool splash_init(void);   /* once, after term_init() */
bool splash_show(void);   /* Esc returns to the console */
bool splash_enabled(void);

#endif
