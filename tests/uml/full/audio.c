// SPDX-License-Identifier: GPL-2.0-only
// Stream a quiet stereo PCM sample to the guest ALSA character device.
#include <fcntl.h>
#include <limits.h>
#include <sound/asound.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>

static void mask(struct snd_pcm_hw_params *p, unsigned key, unsigned value)
{
    struct snd_mask *m = &p->masks[key-SNDRV_PCM_HW_PARAM_FIRST_MASK];
    memset(m, 0, sizeof(*m));
    m->bits[value/32] = 1U << (value%32);
}
static void interval(struct snd_pcm_hw_params *p, unsigned key, unsigned value)
{
    struct snd_interval *i = &p->intervals[key-SNDRV_PCM_HW_PARAM_FIRST_INTERVAL];
    i->min = i->max = value;
    i->integer = 1;
}
int main(int argc, char **argv)
{
    int silence = argc == 2 && !strcmp(argv[1], "--capture-silence");
    if (argc != 1 && !silence) return 2;
    int fd = silence ? open("/dev/snd/pcmC0D0c", O_RDONLY) : open("/dev/snd/pcmC0D0p", O_WRONLY);
    if (fd < 0) { perror("ALSA open"); return 1; }
    struct snd_pcm_hw_params p = {0};
    for (size_t i=0; i<sizeof(p.masks)/sizeof(p.masks[0]); ++i)
        memset(&p.masks[i], 255, sizeof(p.masks[i]));
    for (size_t i=0; i<sizeof(p.intervals)/sizeof(p.intervals[0]); ++i)
        p.intervals[i].max = UINT_MAX;
    p.rmask = UINT_MAX;
    mask(&p, SNDRV_PCM_HW_PARAM_ACCESS, SNDRV_PCM_ACCESS_RW_INTERLEAVED);
    mask(&p, SNDRV_PCM_HW_PARAM_FORMAT, SNDRV_PCM_FORMAT_S16_LE);
    mask(&p, SNDRV_PCM_HW_PARAM_SUBFORMAT, SNDRV_PCM_SUBFORMAT_STD);
    interval(&p, SNDRV_PCM_HW_PARAM_CHANNELS, 2);
    interval(&p, SNDRV_PCM_HW_PARAM_RATE, 48000);
    interval(&p, SNDRV_PCM_HW_PARAM_PERIOD_SIZE, 1920);
    interval(&p, SNDRV_PCM_HW_PARAM_PERIODS, 4);
    if (ioctl(fd, SNDRV_PCM_IOCTL_HW_PARAMS, &p) < 0) { perror("ALSA hw_params"); return 1; }
    struct snd_pcm_sw_params s = {.period_step=1, .avail_min=1920, .start_threshold=7680,
                                  .stop_threshold=7680, .boundary=7680};
    while (s.boundary <= (LONG_MAX-7680)/2) s.boundary *= 2;
    if (ioctl(fd, SNDRV_PCM_IOCTL_SW_PARAMS, &s) < 0 || ioctl(fd, SNDRV_PCM_IOCTL_PREPARE) < 0) {
        perror("ALSA prepare"); return 1;
    }
    short samples[1920*2];
    if (silence) {
        if (ioctl(fd, SNDRV_PCM_IOCTL_START) < 0) { perror("ALSA capture start"); return 1; }
        for (int i = 0; i < 4; ++i) {
            memset(samples, 0x55, sizeof(samples));
            struct snd_xferi xfer = {.buf=samples, .frames=1920};
            if (ioctl(fd, SNDRV_PCM_IOCTL_READI_FRAMES, &xfer) < 0 || xfer.result != 1920) {
                perror("ALSA capture period"); return 1;
            }
            for (size_t j = 0; j < sizeof(samples)/sizeof(samples[0]); ++j)
                if (samples[j] != 0) { fputs("Unexpected audio with microphone off\n", stderr); return 1; }
        }
        close(fd);
        puts("ALSA captured 7680 silent stereo frames");
        return 0;
    }
    for (int i=0; i<1920; ++i) samples[2*i] = samples[2*i+1] = (i/60)%2 ? 64 : -64;
    for (int i=0; i<8; ++i) {
        struct snd_xferi xfer = {.buf=samples, .frames=1920};
        if (ioctl(fd, SNDRV_PCM_IOCTL_WRITEI_FRAMES, &xfer) < 0 || xfer.result != 1920) {
            perror("ALSA write period"); return 1;
        }
    }
    if (ioctl(fd, SNDRV_PCM_IOCTL_DRAIN) < 0) { perror("ALSA drain"); return 1; }
    close(fd);
    puts("ALSA drained 15360 stereo frames");
    return 0;
}
