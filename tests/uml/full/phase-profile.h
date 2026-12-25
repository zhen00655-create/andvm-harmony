// SPDX-License-Identifier: GPL-2.0-only
// A starter may write the guest console directly to stdout rather than
// through the host logging callback. Observe the merged byte stream.
#include <errno.h>
#include <time.h>
static int (*phase_start)(const char *);
static void (*phase_stop)(void);
static uint64_t (*phase_hashes)(void);
static const char *active_phase;
static uint64_t first_hash;
static uint64_t (*cxx_count)(void);
static uint64_t first_cxx;
static uint64_t (*direct_gate)(unsigned);
static uint64_t first_gate[2];
static uint64_t (*decoder_slots)(void);
static uint64_t first_slots;
static struct timespec process_begin;
static uint64_t (*bypass_count)(void);
static uint64_t first_bypass;
static uint64_t (*syscall_count)(unsigned);
static uint64_t first_syscalls[513];
static bool report_clock;
static int (*dump_decoder_profile)(const char *);
static const char *decoder_profile_path;
static uint64_t (*exclusive_count)(void);
static uint64_t first_exclusive;
static struct timespec phase_begin;
static uint64_t (*fusion_count)(unsigned);
static uint64_t fusion_start[3];

static FILE *serial_sink;
static int serial_input;
static pthread_t reader;

static void switch_phase(const char *next)
{
    struct timespec now;
    if (report_clock && clock_gettime(CLOCK_MONOTONIC, &now)) abort();
    struct timespec process_now;
    if (decoder_slots && clock_gettime(CLOCK_PROCESS_CPUTIME_ID, &process_now)) abort();
    if (active_phase) {
        if (decoder_slots) {
            long long ns = (process_now.tv_sec - process_begin.tv_sec) * 1000000000LL +
                           process_now.tv_nsec - process_begin.tv_nsec;
            fprintf(serial_sink, "\nHS_INTERPRETER_WORK %s %llu %lld\n", active_phase,
                    (unsigned long long)(decoder_slots() - first_slots), ns);
        }
        if (report_clock) fprintf(serial_sink, "\nHS_PROFILE_TIME %s %ld.%09ld %ld.%09ld\n",
                                  active_phase, phase_begin.tv_sec, phase_begin.tv_nsec, now.tv_sec, now.tv_nsec);
        if (phase_stop) phase_stop();
        if (bypass_count) fprintf(serial_sink, "\nHS_STEP_BYPASSES %s %llu\n", active_phase,
                                  (unsigned long long)(bypass_count() - first_bypass));
        if (cxx_count) fprintf(serial_sink, "\nHS_CXX_ENTRIES %s %llu\n", active_phase,
                               (unsigned long long)(cxx_count() - first_cxx));
        if (direct_gate)
            fprintf(serial_sink, "\nHS_DIRECT_GATE %s %llu %llu\n", active_phase,
                    (unsigned long long)(direct_gate(0) - first_gate[0]),
                    (unsigned long long)(direct_gate(1) - first_gate[1]));
        if (syscall_count) {
            for (unsigned nr = 0; nr < 513; ++nr) {
                uint64_t count = syscall_count(nr) - first_syscalls[nr];
                if (count) fprintf(serial_sink, "\nHS_SYSCALL %s %u %llu\n", active_phase, nr, (unsigned long long)count);
            }
        }
        if (exclusive_count)
            fprintf(serial_sink, "\nHS_EXCLUSIVE_LOOPS %s %llu\n", active_phase,
                    (unsigned long long)(exclusive_count() - first_exclusive));
        if (fusion_count) {
            fprintf(serial_sink, "\nHS_FUSION %s", active_phase);
            for (unsigned i = 0; i < 3; ++i)
                fprintf(serial_sink, " %llu", (unsigned long long)(fusion_count(i) - fusion_start[i]));
            fputc('\n', serial_sink);
        }
        fprintf(serial_sink, "\nHS_HASHES %s %llu\n", active_phase,
                (unsigned long long)(phase_hashes() - first_hash));
    }
    if (!next && dump_decoder_profile && dump_decoder_profile(decoder_profile_path) != 0) abort();
    if (report_clock) phase_begin = now;
    active_phase = next;
    if (next) {
        if (fusion_count)
            for (unsigned i = 0; i < 3; ++i) fusion_start[i] = fusion_count(i);
        first_hash = phase_hashes();
        if (decoder_slots) {
            first_slots = decoder_slots();
            process_begin = process_now;
        }
        if (direct_gate) {
            first_gate[0] = direct_gate(0);
            first_gate[1] = direct_gate(1);
        }
        if (bypass_count) first_bypass = bypass_count();
        if (cxx_count) first_cxx = cxx_count();
        if (syscall_count)
            for (unsigned nr = 0; nr < 513; ++nr) first_syscalls[nr] = syscall_count(nr);
        if (exclusive_count) first_exclusive = exclusive_count();
        if (phase_start && !phase_start(next)) abort();
    }
}

static bool observe_phase_line(const char *s, size_t n)
{
    static char line[32];
    static size_t used;
    for (size_t i = 0; i < n; ++i) {
        if (s[i] == '\r') continue;
        if (s[i] != '\n') {
            if (used < sizeof(line)) line[used++] = s[i];
            continue;
        }
        if (used < sizeof(line)) {
            line[used] = 0;
            if (!strcmp(line, "HS_READER_FINISHED")) return true;
            if (!strcmp(line, "HS_PHASE_INSTALL")) switch_phase("install.cpu");
            else if (!strcmp(line, "HS_PHASE_HELP")) switch_phase("help.cpu");
            else if (!strcmp(line, "HS_PHASE_DONE")) switch_phase(NULL);
        }
        used = 0;
    }
    return false;
}

static void *copy_serial(void *unused)
{
    (void)unused;
    char buffer[4096];
    for (;;) {
        ssize_t bytes = read(serial_input, buffer, sizeof(buffer));
        if (bytes < 0 && errno == EINTR) continue;
        if (bytes < 0) abort();
        if (!bytes) break;
        if (fwrite(buffer, 1, (size_t)bytes, serial_sink) != (size_t)bytes) abort();
        if (observe_phase_line(buffer, (size_t)bytes)) break;
    }
    return NULL;
}

static void finish_serial(void)
{
    fflush(stdout);
    // Console backends may retain their own duplicate of the pipe writer.
    // Drain through an explicit final marker instead of waiting for EOF.
    if (fputs("\nHS_READER_FINISHED\n", stderr) == EOF || fflush(stderr)) abort();
    int fd = fileno(serial_sink);
    if (dup2(fd, STDOUT_FILENO) < 0 || dup2(fd, STDERR_FILENO) < 0) abort();
    if (pthread_join(reader, NULL) != 0) abort();
    close(serial_input);
    fclose(serial_sink);
}

static bool capture_serial(void)
{
    int channel[2];
    if (pipe(channel) != 0) return false;
    int fd = dup(STDERR_FILENO);
    if (fd < 0) return false;
    serial_sink = fdopen(fd, "w");
    if (!serial_sink) return false;
    setvbuf(serial_sink, NULL, _IONBF, 0);
    setvbuf(stdout, NULL, _IONBF, 0);
    serial_input = channel[0];
    if (pthread_create(&reader, NULL, copy_serial, NULL) != 0) return false;
    if (dup2(channel[1], STDOUT_FILENO) < 0 || dup2(channel[1], STDERR_FILENO) < 0) abort();
    close(channel[1]);
    if (atexit(finish_serial)) abort();
    return true;
}
static bool configure_phase_profile(void *lib)
{
    const char *expected = getenv("HARMOSAIL_EXPECT_VERDICTS");
    if (expected) {
        unsigned (*slots)(void) = dlsym(lib, "harmosail_bench_verdict_slots");
        if (!slots || slots() != strtoul(expected, NULL, 10)) return false;
    }
    const char *short_step = getenv("HARMOSAIL_EXPECT_SHORT_STEP_BACKOFF");
    if (short_step) {
        unsigned (*flag)(void) = dlsym(lib, "harmosail_bench_short_step_backoff");
        if (!flag || flag() != strtoul(short_step, NULL, 10)) return false;
    }
    const char *skip = getenv("HARMOSAIL_EXPECT_STATIC_STEP");
    if (skip) {
        unsigned (*flag)(void) = dlsym(lib, "harmosail_bench_skip_static_step");
        if (!flag || flag() != strtoul(skip, NULL, 10)) return false;
    }
    const char *cxx = getenv("HARMOSAIL_EXPECT_CXX");
    if (cxx) {
        unsigned (*enabled)(void) = dlsym(lib, "harmosail_bench_cxx_runtime");
        if (!enabled || enabled() != strtoul(cxx, NULL, 10)) return false;
    }
    const char *sha = getenv("HARMOSAIL_EXPECT_SHA512");
    if (sha) {
        unsigned (*enabled)(void) = dlsym(lib, "harmosail_bench_sha512");
        if (!enabled || enabled() != strtoul(sha, NULL, 10)) return false;
    }
    const char *hints = getenv("HARMOSAIL_EXPECT_HINTS");
    if (hints) {
        unsigned (*enabled)(void) = dlsym(lib, "harmosail_bench_feature_absent_hints");
        if (!enabled || enabled() != strtoul(hints, NULL, 10)) return false;
    }
    const char *resolution = getenv("HARMOSAIL_EXPECT_RESOLUTION");
    if (resolution) {
        unsigned (*enabled)(void) = dlsym(lib, "harmosail_bench_resolve_targets");
        if (!enabled || enabled() != strtoul(resolution, NULL, 10)) return false;
    }
    const char *window = getenv("HARMOSAIL_EXPECT_WINDOW");
    if (window) {
        unsigned (*size)(void) = dlsym(lib, "harmosail_bench_window_kib");
        if (!size || size() != strtoul(window, NULL, 10)) return false;
    }
    const char *probe = getenv("HARMOSAIL_EXPECT_REPROBE");
    if (probe) {
        unsigned (*interval)(void) = dlsym(lib, "harmosail_bench_reprobe_interval");
        if (!interval || interval() != strtoul(probe, NULL, 10)) return false;
    }
    const char *retry = getenv("HARMOSAIL_EXPECT_RETRY_AFTER_STEP");
    if (retry) {
        unsigned (*flag)(void) = dlsym(lib, "harmosail_bench_retry_after_step");
        if (!flag || flag() != strtoul(retry, NULL, 10)) return false;
    }
    const char *resume = getenv("HARMOSAIL_EXPECT_RESUME_LOOP");
    if (resume) {
        unsigned (*flag)(void) = dlsym(lib, "harmosail_bench_resume_loop");
        if (!flag || flag() != strtoul(resume, NULL, 10)) return false;
    }
    const char *loop = getenv("HARMOSAIL_EXPECT_LOOP_QUANTUM");
    if (loop) {
        unsigned (*flag)(void) = dlsym(lib, "harmosail_bench_loop_quantum");
        if (!flag || flag() != strtoul(loop, NULL, 10)) return false;
    }
    const char *continuous = getenv("HARMOSAIL_EXPECT_CONTINUATION");
    if (continuous) {
        unsigned (*policy)(void) = dlsym(lib, "harmosail_bench_continuation_only");
        if (!policy || policy() != strtoul(continuous, NULL, 10)) return false;
    }
    const char *budget = getenv("HARMOSAIL_EXPECT_AOT_BUDGET");
    if (budget) {
        unsigned (*cap)(void) = dlsym(lib, "harmosail_bench_aot_budget");
        if (!cap || cap() != strtoul(budget, NULL, 10)) return false;
    }
    const char *heat = getenv("HARMOSAIL_EXPECT_UNSEALED_HEAT");
    if (heat) {
        unsigned (*threshold)(void) = dlsym(lib, "harmosail_bench_unsealed_heat");
        if (!threshold || threshold() != strtoul(heat, NULL, 10)) return false;
    }
    const char *admission = getenv("HARMOSAIL_EXPECT_EARLY_BLOCKS");
    if (admission) {
        unsigned (*enabled)(void) = dlsym(lib, "harmosail_bench_early_blocks");
        if (!enabled || enabled() != strtoul(admission, NULL, 10)) return false;
    }
    if (!getenv("HARMOSAIL_PHASE_PROFILE")) return true;
    if (getenv("HARMOSAIL_EXPECT_FUSION_COUNTS")) {
        fusion_count = dlsym(lib, "harmosail_bench_load_fusion");
        if (!fusion_count) {
            fprintf(stderr, "Diagnostic ELF lacks harmosail_bench_load_fusion\n");
            return false;
        }
    }
    if (getenv("HARMOSAIL_COUNT_SYSCALLS")) {
        syscall_count = dlsym(lib, "harmosail_count_syscall");
        if (!syscall_count) return false;
    }
    decoder_profile_path = getenv("HARMOSAIL_DUMP_DECODER_PROFILE");
    if (decoder_profile_path) {
        dump_decoder_profile = dlsym(lib, "harmosail_dump_decoder_profile");
        if (!dump_decoder_profile) return false;
    }
    bypass_count = dlsym(lib, "harmosail_bench_step_bypasses");
    cxx_count = dlsym(lib, "harmosail_bench_cxx_entries");
    phase_hashes = dlsym(lib, "harmosail_bench_page_hashes");
    direct_gate = dlsym(lib, "harmosail_bench_direct_gate");
    decoder_slots = dlsym(lib, "harmosail_bench_decoder_slots");
    exclusive_count = dlsym(lib, "harmosail_bench_exclusive_loops");
    report_clock = getenv("HARMOSAIL_PROFILE_CLOCK") != NULL;
    if (getenv("HARMOSAIL_COUNTERS_ONLY")) return phase_hashes && capture_serial();
    phase_start = dlsym(RTLD_DEFAULT, "ProfilerStart");
    phase_stop = dlsym(RTLD_DEFAULT, "ProfilerStop");
    return phase_start && phase_stop && phase_hashes && capture_serial();
}
