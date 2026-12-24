#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>

#include <lib/math.h>

/* Math library */
/* codebase: 0.4.0 */

/* helpers */
int32_t math_clamp(int32_t v, uint64_t size) {
    if (v < 0) return 0;
    if (v >= (int32_t)size) return (int32_t)size - 1;
    return v;
}
