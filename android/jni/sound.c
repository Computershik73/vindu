/* Plays the program's sound: takes the frames out of the ring that core/nt/sound.cpp fills, 48000 times two 16-bit numbers a second. OpenSL ES is
   on every Android there is. */
#include <SLES/OpenSLES.h>
#include <SLES/OpenSLES_Android.h>
#include <linux/futex.h>
#include <pthread.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/syscall.h>
#include <unistd.h>

#include "sound.h"

enum { BLOCK = 480, BLOCKS = 4 };  /* 10 ms each; so many lie ahead at Android's */
typedef struct {                   /* as in core/nt/sound.cpp; the frames begin at 4096 */
    uint32_t rate, room;
    volatile uint32_t written, read, latency, resting;
} Ring;
struct Sound {
    Ring *ring;
    size_t bytes;
    int wanted, quiet, playing;    /* the program has sound; nobody is to hear it now; so it plays */
    pthread_mutex_t lock;
    SLObjectItf engine, mix, player;
    SLPlayItf play;
    SLAndroidSimpleBufferQueueItf queue;
    int16_t blocks[BLOCKS][BLOCK * 2];
    int next;
};

static void fill(Sound *s, int16_t *to) {
    Ring *r = s->ring;
    uint32_t read = r->read, have = r->written - read, n = have < BLOCK ? have : BLOCK;
    const int16_t *from = (const int16_t *)((const char *)r + 4096);
    __sync_synchronize();
    for (uint32_t i = 0; i < n;) {
        uint32_t at = (read + i) % r->room, k = n - i < r->room - at ? n - i : r->room - at;
        memcpy(to + i * 2, from + at * 2, k * 4);
        i += k;
    }
    memset(to + n * 2, 0, (BLOCK - n) * 4);
    __sync_synchronize();
    r->read = read + n;
    syscall(__NR_futex, &r->read, FUTEX_WAKE, 1, NULL, NULL, 0);
}
static void more(SLAndroidSimpleBufferQueueItf q, void *p) {
    Sound *s = p;
    int16_t *b = s->blocks[s->next];
    s->next = (s->next + 1) % BLOCKS;
    fill(s, b);
    (*q)->Enqueue(q, b, sizeof s->blocks[0]);
}
static int make(Sound *s) {
    SLDataLocator_AndroidSimpleBufferQueue from = {SL_DATALOCATOR_ANDROIDSIMPLEBUFFERQUEUE, BLOCKS};
    SLDataFormat_PCM format = {SL_DATAFORMAT_PCM, 2, SL_SAMPLINGRATE_48, 16, 16, SL_SPEAKER_FRONT_LEFT | SL_SPEAKER_FRONT_RIGHT, SL_BYTEORDER_LITTLEENDIAN};
    SLDataSource source = {&from, &format};
    SLEngineItf e;
    const SLInterfaceID need[] = {SL_IID_ANDROIDSIMPLEBUFFERQUEUE};
    const SLboolean yes[] = {SL_BOOLEAN_TRUE};
    if (s->player) return 1;
    if (!s->engine) {
        if (slCreateEngine(&s->engine, 0, NULL, 0, NULL, NULL)) return s->engine = NULL, 0;
        if ((*s->engine)->Realize(s->engine, SL_BOOLEAN_FALSE)) return 0;
    }
    if ((*s->engine)->GetInterface(s->engine, SL_IID_ENGINE, &e)) return 0;
    if (!s->mix && ((*e)->CreateOutputMix(e, &s->mix, 0, NULL, NULL) || (*s->mix)->Realize(s->mix, SL_BOOLEAN_FALSE))) return 0;
    SLDataLocator_OutputMix out = {SL_DATALOCATOR_OUTPUTMIX, s->mix};
    SLDataSink sink = {&out, NULL};
    if ((*e)->CreateAudioPlayer(e, &s->player, &source, &sink, 1, need, yes)) return s->player = NULL, 0;
    if ((*s->player)->Realize(s->player, SL_BOOLEAN_FALSE) || (*s->player)->GetInterface(s->player, SL_IID_PLAY, &s->play) ||
        (*s->player)->GetInterface(s->player, SL_IID_ANDROIDSIMPLEBUFFERQUEUE, &s->queue) || (*s->queue)->RegisterCallback(s->queue, more, s)) {
        (*s->player)->Destroy(s->player);
        s->player = NULL;
        return 0;
    }
    return 1;
}
static void settle(Sound *s) {  /* the lock is held */
    int on = s->wanted && !s->quiet;
    s->ring->resting = s->quiet;
    if (on == s->playing) return;
    if (on) {
        if (!make(s)) return;  /* the program finds that nobody plays, and goes on by the clock */
        s->ring->latency = BLOCK * BLOCKS + 960;
        s->next = 0;
        for (int i = 0; i < BLOCKS; i++) more(s->queue, s);  /* (before it plays: then the callback begins on a thread of its own) */
        (*s->play)->SetPlayState(s->play, SL_PLAYSTATE_PLAYING);
    } else {
        (*s->play)->SetPlayState(s->play, SL_PLAYSTATE_STOPPED);
        (*s->queue)->Clear(s->queue);
    }
    s->playing = on;
}

Sound *soundOpen(int fd, uint32_t room, int quiet) {
    Sound *s = calloc(1, sizeof *s);
    if (!s) return NULL;
    s->bytes = 4096 + (size_t)room * 4;
    s->ring = mmap(NULL, s->bytes, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (s->ring == MAP_FAILED || s->ring->room != room || !room) {
        if (s->ring != MAP_FAILED) munmap(s->ring, s->bytes);
        free(s);
        return NULL;
    }
    pthread_mutex_init(&s->lock, NULL);
    s->quiet = quiet;
    return s;
}
void soundWanted(Sound *s, int on) {
    if (!s) return;
    pthread_mutex_lock(&s->lock);
    s->wanted = on;
    settle(s);
    pthread_mutex_unlock(&s->lock);
}
void soundQuiet(Sound *s, int on) {
    if (!s) return;
    pthread_mutex_lock(&s->lock);
    s->quiet = on;
    settle(s);
    pthread_mutex_unlock(&s->lock);
}
void soundClose(Sound *s) {
    if (!s) return;
    if (s->player) (*s->player)->Destroy(s->player);  /* (that waits for the callback) */
    if (s->mix) (*s->mix)->Destroy(s->mix);
    if (s->engine) (*s->engine)->Destroy(s->engine);
    munmap(s->ring, s->bytes);
    free(s);
}
