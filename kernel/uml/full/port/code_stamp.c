/* SPDX-License-Identifier: GPL-2.0-only */
#include <pthread.h>
#ifdef HARMOSAIL_STAMP_CENSUS
#include <stdio.h>
#endif
#include "code_stamp.h"

extern int harmosail_live_backing(const void *live, unsigned long long *offset);
enum { slots = 32768 };
struct binding {
    unsigned long generation, page;
    unsigned long long offset;
    int fd;
    uint64_t epoch, serial;
};
static struct binding bindings[slots];
static uint64_t epoch = 1, serial;
static unsigned long long revocations;
unsigned long long harmosail_code_revocations(void)
{
    return __atomic_load_n(&revocations, __ATOMIC_RELAXED);
}

/* A verdict belongs to a continuous immutable lifetime of the physical
 * frame. Multiple mm/VA bindings can refer to it. A collision or write
 * retires the serial for every alias at once. */
struct frame_verdict {
    uint64_t epoch, serial;
    unsigned long long offset;
    unsigned refs;
    int fd;
};
static struct frame_verdict frames[slots];
static int enabled, occupied;
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;

static unsigned index_of(unsigned long generation, unsigned long page)
{
    return ((page >> 12) ^ (page >> 25) ^ generation) & (slots - 1);
}

#ifdef HARMOSAIL_ASSOCIATIVE_BINDINGS
static unsigned char next_binding_victim[slots / 2];
#endif

static struct binding *binding_for(unsigned long generation, unsigned long page, int insert)
{
    unsigned index = index_of(generation, page);
#ifdef HARMOSAIL_ASSOCIATIVE_BINDINGS
    unsigned set = index & (slots / 2 - 1);
    struct binding *pair = &bindings[2 * set];
    for (unsigned i = 0; i < 2; ++i)
        if (pair[i].epoch == epoch && pair[i].generation == generation && pair[i].page == page)
            return &pair[i];
    for (unsigned i = 0; i < 2; ++i)
        if (pair[i].epoch != epoch) return &pair[i];
    unsigned victim = next_binding_victim[set];
    if (insert) next_binding_victim[set] ^= 1;
    return &pair[victim];
#else
    (void)insert;
    return &bindings[index];
#endif
}

/* Lookups require a live mm, VA, fd and physical offset as well as the
 * current serial. Neither a recycled PFN nor a recycled VA is a proof. */
static void revoke_locked(void)
{
    if (occupied) __atomic_fetch_add(&revocations, 1, __ATOMIC_RELAXED);
    if (!++epoch)
        __atomic_store_n(&enabled, 0, __ATOMIC_RELEASE);
    occupied = 0;
}

void harmosail_track_immutable(int enable)
{
    pthread_mutex_lock(&lock);
    revoke_locked();
    __atomic_store_n(&enabled, enable && epoch && serial != UINT64_MAX, __ATOMIC_RELEASE);
    pthread_mutex_unlock(&lock);
}

int harmosail_revoke_code(void)
{
    if (!__atomic_load_n(&enabled, __ATOMIC_ACQUIRE)) return 0;
    pthread_mutex_lock(&lock);
    int had_bindings = occupied;
    if (occupied) revoke_locked();
    pthread_mutex_unlock(&lock);
    return had_bindings;
}

static unsigned int frame_index(int fd, unsigned long long offset)
{
    return ((offset >> 12) ^ (offset >> 26) ^ (unsigned int)fd) & (slots - 1);
}

static int matches(const struct frame_verdict *f, int fd, unsigned long long offset)
{
    return f->refs && f->epoch == epoch && f->fd == fd && f->offset == offset;
}

#ifdef HARMOSAIL_ASSOCIATIVE_FRAMES
static unsigned char next_victim[slots / 2];
#endif

static struct frame_verdict *frame_for(int fd, unsigned long long offset, int insert)
{
    unsigned index = frame_index(fd, offset);
#ifdef HARMOSAIL_ASSOCIATIVE_FRAMES
    unsigned set = index & (slots / 2 - 1);
    struct frame_verdict *pair = &frames[2 * set];
    for (unsigned i = 0; i < 2; ++i)
        if (matches(&pair[i], fd, offset)) return &pair[i];
    for (unsigned i = 0; i < 2; ++i)
        if (!pair[i].refs || pair[i].epoch != epoch) return &pair[i];
    unsigned victim = next_victim[set];
    if (insert) next_victim[set] ^= 1;
    return &pair[victim];
#else
    (void)insert;
    return &frames[index];
#endif
}

static int forget(struct binding *b)
{
    if (b->epoch != epoch) return 0;
    struct frame_verdict *f = frame_for(b->fd, b->offset, 0);
    if (matches(f, b->fd, b->offset) && f->serial == b->serial)
        --f->refs;
    b->epoch = 0;
    --occupied;
    __atomic_fetch_add(&revocations, 1, __ATOMIC_RELAXED);
    return 1;
}

static int invalidate_frame(int fd, unsigned long long offset)
{
    struct frame_verdict *f = frame_for(fd, offset, 0);
    if (!matches(f, fd, offset)) return 0;
    f->refs = 0;
    __atomic_fetch_add(&revocations, 1, __ATOMIC_RELAXED);
    return 1;
}

static int update_page(unsigned long generation, unsigned long page, int fd,
                       unsigned long long offset, int immutable)
{
    struct binding *b = binding_for(generation, page, immutable);
    struct frame_verdict *f = frame_for(fd, offset, 0);
    int same_va = b->epoch == epoch && b->generation == generation && b->page == page;
    if (!immutable) {
        int changed = invalidate_frame(fd, offset);
        if (same_va) changed |= forget(b);
        return changed;
    }
    if (same_va && b->fd == fd && b->offset == offset &&
        matches(f, fd, offset) && b->serial == f->serial) return 0;
    int changed = forget(b);
#ifdef HARMOSAIL_ASSOCIATIVE_FRAMES
    /* Dropping the previous binding can free a way in this very set. */
    f = frame_for(fd, offset, 1);
#endif
    if (!matches(f, fd, offset)) {
        if (serial == UINT64_MAX) {
            revoke_locked();
            __atomic_store_n(&enabled, 0, __ATOMIC_RELEASE);
            return 1;
        }
        if (f->refs && f->epoch == epoch) {
            changed = 1;
            __atomic_fetch_add(&revocations, 1, __ATOMIC_RELAXED);
        }
        *f = (struct frame_verdict){epoch, ++serial, offset, 0, fd};
    }
    ++f->refs;
    *b = (struct binding){generation, page, offset, fd, epoch, f->serial};
    ++occupied;
    return changed;
}

void harmosail_forget_space(unsigned long generation)
{
    if (!__atomic_load_n(&enabled, __ATOMIC_ACQUIRE)) return;
    pthread_mutex_lock(&lock);
    if (!generation) revoke_locked();
    else if (occupied) {
        for (unsigned i = 0; i < slots; ++i)
            if (bindings[i].generation == generation) forget(&bindings[i]);
    }
    pthread_mutex_unlock(&lock);
}

void harmosail_forget_frames(int fd, unsigned long long offset, unsigned long bytes)
{
    if (!__atomic_load_n(&enabled, __ATOMIC_ACQUIRE) || !bytes) return;
    pthread_mutex_lock(&lock);
    if (fd < 0 || ((offset | bytes) & 4095) || offset + bytes < offset) {
        revoke_locked();
    } else if (occupied && bytes / 4096 <= slots) {
        for (unsigned long i = 0; i < bytes; i += 4096)
            invalidate_frame(fd, offset + i);
    } else if (occupied) {
        for (unsigned i = 0; i < slots; ++i) {
            const struct frame_verdict *f = &frames[i];
            if (f->epoch == epoch && f->refs && f->fd == fd &&
                f->offset >= offset && f->offset - offset < bytes)
                invalidate_frame(fd, f->offset);
        }
    }
    pthread_mutex_unlock(&lock);
}

int harmosail_unmap_code(unsigned long generation, unsigned long page, unsigned long bytes)
{
    if (!__atomic_load_n(&enabled, __ATOMIC_ACQUIRE)) return 0;
    if (!generation || !bytes || ((page | bytes) & 4095))
        return harmosail_revoke_code();
    pthread_mutex_lock(&lock);
    int changed = 0;
    if (occupied && bytes / 4096 <= 64) {
        for (unsigned long i = 0; i < bytes; i += 4096) {
            struct binding *b = binding_for(generation, page+i, 0);
            if (b->generation == generation && b->page == page+i)
                changed |= forget(b);
        }
    } else if (occupied) {
        for (unsigned int i = 0; i < slots; ++i) {
            struct binding *b = &bindings[i];
            if (b->generation == generation && b->page >= page && b->page-page < bytes)
                changed |= forget(b);
        }
    }
    pthread_mutex_unlock(&lock);
    return changed;
}

int harmosail_map_code(unsigned long generation, unsigned long page, int fd,
                       unsigned long long offset, unsigned long bytes, int immutable)
{
    if (!__atomic_load_n(&enabled, __ATOMIC_ACQUIRE)) return 0;
    if (!generation || fd < 0 || ((page | offset | bytes) & 4095) ||
        !bytes || bytes / 4096 > slots || page + bytes < page || offset + bytes < offset)
        return harmosail_revoke_code();
    pthread_mutex_lock(&lock);
    int changed = 0;
    if (occupied || immutable) {
        for (unsigned long i = 0; i < bytes && __atomic_load_n(&enabled, __ATOMIC_RELAXED); i += 4096)
            changed |= update_page(generation, page+i, fd, offset+i, immutable);
    }
    pthread_mutex_unlock(&lock);
    return changed;
}

uint64_t harmosail_code_stamp(unsigned long generation, unsigned long page, const void *live)
{
#ifdef HARMOSAIL_STAMP_CENSUS
    static _Thread_local unsigned sequence;
    const int sample = ++sequence * 2654435761U < (1U << 24);
#endif
    if (!__atomic_load_n(&enabled, __ATOMIC_ACQUIRE)) return 0;
    unsigned long long offset;
    int fd = harmosail_live_backing(live, &offset);
    if (fd < 0) {
#ifdef HARMOSAIL_STAMP_CENSUS
        if (sample) fprintf(stderr, "\nHS_FRAME no_backing\n");
#endif
        return 0;
    }
    pthread_mutex_lock(&lock);
    const struct binding *b = binding_for(generation, page, 0);
    const struct frame_verdict *f = frame_for(fd, offset, 0);
    uint64_t result = matches(f, fd, offset) && f->serial == b->serial && b->epoch == epoch && b->page == page && b->generation == generation &&
        b->fd == fd && b->offset == offset ? b->serial : 0;
#ifdef HARMOSAIL_STAMP_CENSUS
    const char *reason = NULL;
    if (sample)
        reason = result ? "hit" : b->epoch != epoch ? "no_live_binding" :
                 b->generation != generation || b->page != page ? "different_mapping" :
                 b->fd != fd || b->offset != offset ? "different_backing" :
                 f->epoch != epoch || !f->refs ? "frame_without_proof" :
                 f->fd != fd || f->offset != offset ? "frame_slot_conflict" : "renewed_frame";
#endif
    pthread_mutex_unlock(&lock);
#ifdef HARMOSAIL_STAMP_CENSUS
    if (reason) fprintf(stderr, "\nHS_FRAME %s\n", reason);
#endif
    return result;
}
