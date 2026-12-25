// SPDX-License-Identifier: GPL-2.0-only
#ifndef HARMOSAIL_UML_BOOT_H
#define HARMOSAIL_UML_BOOT_H
#ifdef __cplusplus
extern "C" {
#endif
struct harmosail_boot {
    unsigned long ram, ram_bytes;
    unsigned long stack_bytes;
    void (*write)(const char *, unsigned int);
    void (*command_line)(const char *);
    void (*finish)(int);
};
unsigned long harmosail_stack_bytes(void);
int harmosail_enter(struct harmosail_boot *, int argc, char **argv);
#ifdef __cplusplus
}
#endif
#endif
