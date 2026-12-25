# SPDX-License-Identifier: GPL-2.0-only
obj-y := aot_stats.o desktop_start.o space_pm.o carrier.o carrier_events.o suspend.o session_marker.o disk.o vm.o code_stamp.o user_pages.o file.o irq.o mem.o process.o sigio.o start_up.o tty.o umid.o util.o skas/
USER_OBJS := carrier.o carrier_events.o suspend.o session_marker.o disk.o vm.o code_stamp.o file.o irq.o mem.o process.o sigio.o start_up.o tty.o umid.o util.o
obj-$(CONFIG_SMP) += smp.o el0_epoch.o
ifeq ($(CONFIG_SMP),y)
USER_OBJS += smp.o el0_epoch.o
endif
include $(srctree)/arch/um/scripts/Makefile.rules
