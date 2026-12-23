#ifndef ASSETS_FONTS_H
#define ASSETS_FONTS_H
#include <stdint.h>

#include "default8x16.h"
#include "default8x9.h"

#include "cp865_8x14.h"
#include "cp865_8x16.h"
#include "cp865_8x8.h"
#include "cp857_8x14.h"
#include "cp857_8x16.h"
#include "cp857_8x8.h"
#include "cp850_8x14.h"
#include "cp850_8x16.h"
#include "cp850_8x8.h"
#include "cp866_8x16.h"

#define DEFAULT_CHAR_W (CP850_8X16_WIDTH)
#define DEFAULT_CHAR_H (CP850_8X16_HEIGHT)
#define DEFAULT_CHARSIZE (CP850_8X16_HEIGHT)  /* 1 byte/row, 8px wide -> 16 bytes per glyph */

#endif /* ASSETS_FONTS_H */
