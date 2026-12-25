#ifndef CORE_BUS_H
#define CORE_BUS_H

#include <stddef.h>
#include <stdint.h>
#include <core/version.h>

/* device contract
 *
 * - name:  must have static lifetime (string literal or static buffer).
 *          bus_register stores the pointer, not a copy.
 * - ops:   must point to the ops struct matching `class`.
 *          UNCHECKED cast on accessor lookup; storing the wrong ops type for a class is undefined behaviour.
 * - version: caller's expected BUS_ABI_VERSION. Rejected on mismatch.
 */
struct bus_device {
    const char      *name;
    const void      *ops;       /* struct <class>_ops *, cast on lookup; must not be NULL */
    uint16_t        version;    /* ABI device id */
    uint64_t        tag;         /* unique id */
    enum bus_class  class;
};

/* ops forwarding */
struct port_output;
struct port_input;
struct port_timer;
struct port_clock;
struct port_storage;
struct port_comp;
struct port_auxiliary;

const struct port_output    *std_output(void);
const struct port_input     *std_input(void);
const struct port_timer     *std_timer(void);
const struct port_clock     *std_clock(void);
const struct port_storage   *std_storage(void);
const struct port_comp      *std_graphics(void);
const struct port_auxiliary *std_aux(void);

/* interface */

bool bus_init(void);
int     bus_register(const struct bus_device *dev);
bool    bus_has(const char *name);
size_t  bus_count(void);
bool    bus_ready(void);

const struct bus_device *bus_find(const char *name);
const struct bus_device *bus_find_class(enum bus_class class, size_t index);
const struct bus_device *bus_at(size_t index);
const char *bus_class_name(enum bus_class c);
const char *ops_name_of(const struct bus_device *d);
#endif
