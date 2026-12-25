// SPDX-License-Identifier: GPL-2.0-only
extern int harmosail_full_enter(void *, void *, unsigned long, unsigned long, unsigned long *);
extern void harmosail_poll_stop(void);
int darwin_uml_enter_guest(void *gp, void *fp, unsigned long size,
        unsigned long generation, unsigned long *tls) {
    const int event = harmosail_full_enter(gp, fp, size, generation, tls);
    harmosail_poll_stop();
    return event;
}
