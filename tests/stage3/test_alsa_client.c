#include <alsa/asoundlib.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

static int play_s16(void) {
    snd_pcm_t* pcm = NULL;
    int err = snd_pcm_open(&pcm, "default", SND_PCM_STREAM_PLAYBACK, 0);
    if (err < 0) {
        fprintf(stderr, "snd_pcm_open s16 failed: %s\n", snd_strerror(err));
        return 1;
    }
    err = snd_pcm_set_params(pcm, SND_PCM_FORMAT_S16_LE, SND_PCM_ACCESS_RW_INTERLEAVED, 2, 48000, 1, 100000);
    if (err < 0) {
        fprintf(stderr, "snd_pcm_set_params s16 failed: %s\n", snd_strerror(err));
        snd_pcm_close(pcm);
        return 2;
    }
    enum { N = 9600 };
    int16_t buf[N * 2];
    for (int i = 0; i < N; ++i) {
        int16_t v = (int16_t)(sin(2.0 * M_PI * 440.0 * i / 48000.0) * 16000.0);
        buf[i * 2] = v;
        buf[i * 2 + 1] = v;
    }
    int off = 0;
    while (off < N) {
        snd_pcm_sframes_t w = snd_pcm_writei(pcm, buf + off * 2, (snd_pcm_uframes_t)(N - off));
        if (w < 0) w = snd_pcm_recover(pcm, (int)w, 1);
        if (w < 0) {
            fprintf(stderr, "writei s16 failed: %s\n", snd_strerror((int)w));
            snd_pcm_close(pcm);
            return 3;
        }
        off += (int)w;
    }
    snd_pcm_drain(pcm);
    snd_pcm_close(pcm);
    return 0;
}

static int play_float(void) {
    snd_pcm_t* pcm = NULL;
    int err = snd_pcm_open(&pcm, "default", SND_PCM_STREAM_PLAYBACK, 0);
    if (err < 0) {
        fprintf(stderr, "snd_pcm_open float failed: %s\n", snd_strerror(err));
        return 4;
    }
    err = snd_pcm_set_params(pcm, SND_PCM_FORMAT_FLOAT_LE, SND_PCM_ACCESS_RW_INTERLEAVED, 2, 48000, 1, 100000);
    if (err < 0) {
        fprintf(stderr, "snd_pcm_set_params float failed: %s\n", snd_strerror(err));
        snd_pcm_close(pcm);
        return 5;
    }
    enum { N = 4800 };
    float buf[N * 2];
    for (int i = 0; i < N; ++i) {
        float v = (float)(sin(2.0 * M_PI * 880.0 * i / 48000.0) * 0.5);
        buf[i * 2] = v;
        buf[i * 2 + 1] = v;
    }
    int off = 0;
    while (off < N) {
        snd_pcm_sframes_t w = snd_pcm_writei(pcm, buf + off * 2, (snd_pcm_uframes_t)(N - off));
        if (w < 0) w = snd_pcm_recover(pcm, (int)w, 1);
        if (w < 0) {
            fprintf(stderr, "writei float failed: %s\n", snd_strerror((int)w));
            snd_pcm_close(pcm);
            return 6;
        }
        off += (int)w;
    }
    snd_pcm_drain(pcm);
    snd_pcm_close(pcm);
    return 0;
}

int main(void) {
    int rc = play_s16();
    if (rc != 0) return rc;
    rc = play_float();
    if (rc != 0) return rc;
    printf("ALSA_CLIENT_PASS\n");
    return 0;
}
