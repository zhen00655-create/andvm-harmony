/* SPDX-License-Identifier: GPL-2.0-only */
#include <linux/init.h>
#include <linux/file.h>
#include <linux/mm.h>
#include <linux/dcache.h>
#include <linux/moduleparam.h>
#include "aot_metrics.h"
#include <linux/proc_fs.h>
#include <linux/sched.h>
#include <linux/seq_file.h>
#include <linux/spinlock.h>

struct aot_task_count { unsigned long generation; u64 entries; pid_t pid; };
static struct aot_task_count tasks[32];
static DEFINE_SPINLOCK(count_lock);
void harmosail_record_aot(unsigned long generation, unsigned long count);
void harmosail_record_aot(unsigned long generation, unsigned long count)
{
    pid_t pid = current->tgid;
    struct aot_task_count *slot = &tasks[pid & (ARRAY_SIZE(tasks) - 1)];
    unsigned long flags;
    spin_lock_irqsave(&count_lock, flags);
    if (slot->generation != generation || slot->pid != pid) {
        slot->pid = pid;
        slot->generation = generation;
        slot->entries = 0;
    }
    slot->entries += count;
    spin_unlock_irqrestore(&count_lock, flags);
}

static int show_counts(struct seq_file *seq, void *unused)
{
    struct aot_task_count snapshot[ARRAY_SIZE(tasks)];
    unsigned long flags;
    int i;
    spin_lock_irqsave(&count_lock, flags);
    memcpy(snapshot, tasks, sizeof(tasks));
    spin_unlock_irqrestore(&count_lock, flags);
    seq_puts(seq, "pid mm_generation native_entries\n");
    for (i = 0; i < ARRAY_SIZE(tasks); ++i)
        if (snapshot[i].entries)
            seq_printf(seq, "%d %lu %llu\n", snapshot[i].pid, snapshot[i].generation, snapshot[i].entries);
    return 0;
}
/* Enable for attribution runs only. Timing runs leave this disabled. Group
 * threads by the leader name, including V8 workers. Counts are cumulative and
 * userspace computes a delta across one workload in the same boot. */
static bool profile;
module_param(profile, bool, 0600);
static const char *const groups[] = { "node", "python3", "plasmashell", "kwin_wayland", "chromium", "other" };
static struct hs_aot_counts group_counts[ARRAY_SIZE(groups)];
static DEFINE_SPINLOCK(profile_lock);
int harmosail_profile_requested(void);
int harmosail_profile_requested(void) { return READ_ONCE(profile); }
/* npm and V8 can change the comm of their thread-group leader. Use
 * the executable inode's basename; only the fixed workload labels leave
 * this function. Resolve once per observed address-space generation. */
static unsigned int exe_group(void)
{
    struct file *exe = get_task_exe_file(current);
    size_t group = ARRAY_SIZE(groups) - 1;
    if (exe) {
        struct name_snapshot name;
        take_dentry_name_snapshot(&name, exe->f_path.dentry);
        for (group = 0; group < ARRAY_SIZE(groups) - 1; ++group)
            if (!strcmp(name.name.name, groups[group]) ||
                (group == 1 && !strncmp(name.name.name, "python3.", 8))) break;
        release_dentry_name_snapshot(&name);
        fput(exe);
    }
    return group;
}
struct workload_id { unsigned long generation; pid_t pid; unsigned int group; };
static struct workload_id executable_cache[64];
void harmosail_add_profile(unsigned long generation, const struct hs_aot_counts *batch);
void harmosail_add_profile(unsigned long generation, const struct hs_aot_counts *batch)
{
    pid_t pid = current->tgid;
    struct workload_id *slot = &executable_cache[pid & (ARRAY_SIZE(executable_cache) - 1)];
    struct workload_id id;
    unsigned long flags;
    size_t g, i;
    spin_lock_irqsave(&profile_lock, flags);
    id = *slot;
    spin_unlock_irqrestore(&profile_lock, flags);
    if (id.generation != generation || id.pid != pid) {
        id = (struct workload_id){generation, pid, exe_group()};
    }
    g = id.group;
    spin_lock_irqsave(&profile_lock, flags);
    *slot = id;
    for (i = 0; i < hs_event_count; ++i)
        group_counts[g].values[i] += batch->values[i];
    spin_unlock_irqrestore(&profile_lock, flags);
}
extern unsigned long long harmosail_code_revocations(void);
static int show_profile(struct seq_file *seq, void *unused)
{
    unsigned long flags;
    size_t g, i;
    seq_printf(seq, "mapping_revocations %llu\n", harmosail_code_revocations());
    seq_puts(seq, "workload");
#define HS_PRINT(label) seq_puts(seq, " " #label);
    HARMOSAIL_AOT_EVENTS(HS_PRINT)
#undef HS_PRINT
    seq_putc(seq, '\n');
    for (g = 0; g < ARRAY_SIZE(groups); ++g) {
        struct hs_aot_counts values;
        spin_lock_irqsave(&profile_lock, flags);
        values = group_counts[g];
        spin_unlock_irqrestore(&profile_lock, flags);
        seq_puts(seq, groups[g]);
        for (i = 0; i < hs_event_count; ++i)
            seq_printf(seq, " %llu", values.values[i]);
        seq_putc(seq, '\n');
    }
    return 0;
}
extern void harmosail_interaction_enable(int) __attribute__((weak));
extern unsigned long long harmosail_interaction_read(unsigned long long *) __attribute__((weak));
int harmosail_trace_interactions;
static int show_click(struct seq_file *seq, void *unused)
{
    unsigned long long t[5] = {}, click = 0;
    if (harmosail_interaction_read) click = harmosail_interaction_read(t);
    seq_puts(seq, "click host_press queue_sent next_el0 scanout swap_return_ns\n");
    seq_printf(seq, "%llu %llu %llu %llu %llu %llu\n", click, t[0], t[1], t[2], t[3], t[4]);
    return 0;
}
static int open_click(struct inode *inode, struct file *f) { return single_open(f, show_click, NULL); }
static ssize_t set_click(struct file *f, const char __user *buf, size_t n, loff_t *pos)
{
    bool active;
    if (!harmosail_interaction_enable) return -ENODEV;
    if (kstrtobool_from_user(buf, n, &active)) return -EINVAL;
    harmosail_interaction_enable(active);
    WRITE_ONCE(harmosail_trace_interactions, active);
    return n;
}
static const struct proc_ops click_ops = {
    .proc_open = open_click, .proc_read = seq_read, .proc_lseek = seq_lseek,
    .proc_release = single_release, .proc_write = set_click,
};
static int __init install_counts(void)
{
    if (!proc_create("harmosail_interaction", 0600, NULL, &click_ops)) return -ENOMEM;
    if (!proc_create_single("harmosail_aot_profile", 0444, NULL, show_profile)) return -ENOMEM;
    return proc_create_single("harmosail_aot", 0444, NULL, show_counts) ? 0 : -ENOMEM;
}
late_initcall(install_counts);
