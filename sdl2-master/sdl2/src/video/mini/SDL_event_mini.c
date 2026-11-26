// LGPL-2.1 License
// (C) 2025 Steward Fu <steward.fu@gmail.com>

#include "../../SDL_internal.h"

#if SDL_VIDEO_DRIVER_MINI

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <unistd.h>
#include <fcntl.h>
#include <poll.h>
#include <linux/input.h>

#include "SDL_atomic.h"
#include "SDL_mutex.h"
#include "../../events/SDL_events_c.h"
#include "../../thread/SDL_systhread.h"

#include "SDL_video_mini.h"
#include "SDL_event_mini.h"

#define MINI_INPUT_DEVICE "/dev/input/event0"
#define MINI_QUEUE_SIZE   256 /* power of two */

typedef struct {
    Uint16 code;
    Uint8 pressed;
} Mini_KeyEvent;

static SDL_atomic_t running;
static SDL_Thread *thread = NULL;
static SDL_mutex *queue_lock = NULL;
static Mini_KeyEvent queue[MINI_QUEUE_SIZE];
static unsigned queue_head = 0; /* next slot to read */
static unsigned queue_tail = 0; /* next slot to write */
static SDL_Scancode mymap[KEY_MAX] = { 0 };

/* Called from the input thread. Drops the event if the queue is full. */
static void Mini_QueueKey(Uint16 code, Uint8 pressed)
{
    SDL_LockMutex(queue_lock);
    if (queue_tail - queue_head < MINI_QUEUE_SIZE) {
        queue[queue_tail % MINI_QUEUE_SIZE].code = code;
        queue[queue_tail % MINI_QUEUE_SIZE].pressed = pressed;
        queue_tail++;
    }
    SDL_UnlockMutex(queue_lock);
}

static int Mini_InputHandler(void *data)
{
    int fd = -1;
    struct input_event ev;
    struct pollfd pfd;

    debug("%s++\n", __func__);
    fd = open(MINI_INPUT_DEVICE, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0) {
        fprintf(stderr, "SDL Mini: failed to open %s: %s\n", MINI_INPUT_DEVICE, strerror(errno));
        return 0;
    }

    pfd.fd = fd;
    pfd.events = POLLIN;
    while (SDL_AtomicGet(&running)) {
        /* Timeout only bounds how long Mini_EventQuit() waits. */
        if (poll(&pfd, 1, 100) <= 0) {
            continue;
        }
        while (read(fd, &ev, sizeof(ev)) == (ssize_t)sizeof(ev)) {
            if (ev.type != EV_KEY || ev.code >= KEY_MAX || mymap[ev.code] == SDL_SCANCODE_UNKNOWN) {
                continue;
            }
            /* value: 0 = release, 1 = press, 2 = autorepeat (sent as press, SDL flags it as repeat) */
            debug("%s, code:%d, value:%d\n", __func__, ev.code, ev.value);
            Mini_QueueKey(ev.code, ev.value ? SDL_PRESSED : SDL_RELEASED);
        }
    }

    close(fd);
    debug("%s--\n", __func__);
    return 0;
}

void Mini_EventInit(void)
{
    debug("%s\n", __func__);

    mymap[KEY_0] = SDL_SCANCODE_0;
    mymap[KEY_1] = SDL_SCANCODE_1;
    mymap[KEY_2] = SDL_SCANCODE_2;
    mymap[KEY_3] = SDL_SCANCODE_3;
    mymap[KEY_4] = SDL_SCANCODE_4;
    mymap[KEY_5] = SDL_SCANCODE_5;
    mymap[KEY_6] = SDL_SCANCODE_6;
    mymap[KEY_7] = SDL_SCANCODE_7;
    mymap[KEY_8] = SDL_SCANCODE_8;
    mymap[KEY_9] = SDL_SCANCODE_9;

    mymap[KEY_A] = SDL_SCANCODE_A;
    mymap[KEY_B] = SDL_SCANCODE_B;
    mymap[KEY_C] = SDL_SCANCODE_C;
    mymap[KEY_D] = SDL_SCANCODE_D;
    mymap[KEY_E] = SDL_SCANCODE_E;
    mymap[KEY_F] = SDL_SCANCODE_F;
    mymap[KEY_G] = SDL_SCANCODE_G;
    mymap[KEY_H] = SDL_SCANCODE_H;
    mymap[KEY_I] = SDL_SCANCODE_I;
    mymap[KEY_J] = SDL_SCANCODE_J;
    mymap[KEY_K] = SDL_SCANCODE_K;
    mymap[KEY_L] = SDL_SCANCODE_L;
    mymap[KEY_M] = SDL_SCANCODE_M;
    mymap[KEY_N] = SDL_SCANCODE_N;
    mymap[KEY_O] = SDL_SCANCODE_O;
    mymap[KEY_P] = SDL_SCANCODE_P;
    mymap[KEY_Q] = SDL_SCANCODE_Q;
    mymap[KEY_R] = SDL_SCANCODE_R;
    mymap[KEY_S] = SDL_SCANCODE_S;
    mymap[KEY_T] = SDL_SCANCODE_T;
    mymap[KEY_U] = SDL_SCANCODE_U;
    mymap[KEY_V] = SDL_SCANCODE_V;
    mymap[KEY_W] = SDL_SCANCODE_W;
    mymap[KEY_X] = SDL_SCANCODE_X;
    mymap[KEY_Y] = SDL_SCANCODE_Y;
    mymap[KEY_Z] = SDL_SCANCODE_Z;

    mymap[KEY_UP] = SDL_SCANCODE_UP;
    mymap[KEY_DOWN] = SDL_SCANCODE_DOWN;
    mymap[KEY_LEFT] = SDL_SCANCODE_LEFT;
    mymap[KEY_RIGHT] = SDL_SCANCODE_RIGHT;

    mymap[KEY_ESC] = SDL_SCANCODE_ESCAPE;
    mymap[KEY_SPACE] = SDL_SCANCODE_SPACE;
    mymap[KEY_CAPSLOCK] = SDL_SCANCODE_CAPSLOCK;
    mymap[KEY_BACKSPACE] = SDL_SCANCODE_BACKSPACE;
    mymap[KEY_TAB] = SDL_SCANCODE_TAB;
    mymap[KEY_GRAVE] = SDL_SCANCODE_GRAVE;
    mymap[KEY_COMMA] = SDL_SCANCODE_COMMA;
    mymap[KEY_DOT] = SDL_SCANCODE_PERIOD;
    mymap[KEY_APOSTROPHE] = SDL_SCANCODE_APOSTROPHE;
    mymap[KEY_LEFTBRACE] = SDL_SCANCODE_LEFTBRACKET;
    mymap[KEY_RIGHTBRACE] = SDL_SCANCODE_RIGHTBRACKET;
    mymap[KEY_ENTER] = SDL_SCANCODE_RETURN;
    mymap[KEY_MINUS] = SDL_SCANCODE_MINUS;
    mymap[KEY_EQUAL] = SDL_SCANCODE_EQUALS;
    mymap[KEY_SLASH] = SDL_SCANCODE_SLASH;
    mymap[KEY_BACKSLASH] = SDL_SCANCODE_BACKSLASH;

    mymap[KEY_F1] = SDL_SCANCODE_F1;
    mymap[KEY_F2] = SDL_SCANCODE_F2;
    mymap[KEY_F3] = SDL_SCANCODE_F3;
    mymap[KEY_F4] = SDL_SCANCODE_F4;
    mymap[KEY_F5] = SDL_SCANCODE_F5;

    mymap[KEY_RIGHTSHIFT] = SDL_SCANCODE_RSHIFT;
    mymap[KEY_LEFTSHIFT] = SDL_SCANCODE_LSHIFT;
    mymap[KEY_RIGHTCTRL] = SDL_SCANCODE_RCTRL;
    mymap[KEY_LEFTCTRL] = SDL_SCANCODE_LCTRL;
    mymap[KEY_RIGHTALT] = SDL_SCANCODE_RALT;
    mymap[KEY_LEFTALT] = SDL_SCANCODE_LALT;

    queue_head = queue_tail = 0;
    queue_lock = SDL_CreateMutex();
    if (queue_lock == NULL) {
        fprintf(stderr, "SDL Mini: failed to create input mutex\n");
        return;
    }

    /* Set before the thread starts, so a quick Mini_EventQuit() cannot be overwritten. */
    SDL_AtomicSet(&running, 1);
    thread = SDL_CreateThreadInternal(Mini_InputHandler, "Mini_InputHandler", 4096, NULL);
    if (thread == NULL) {
        SDL_AtomicSet(&running, 0);
        fprintf(stderr, "SDL Mini: failed to create input thread\n");
    }
}

void Mini_EventQuit(void)
{
    debug("%s\n", __func__);
    SDL_AtomicSet(&running, 0);
    SDL_WaitThread(thread, NULL);
    thread = NULL;
    SDL_DestroyMutex(queue_lock);
    queue_lock = NULL;
}

void Mini_PumpEvents(_THIS)
{
    Mini_KeyEvent batch[MINI_QUEUE_SIZE];
    unsigned count = 0;
    unsigned i;

    if (queue_lock == NULL) {
        return;
    }

    /* Copy out under the lock, deliver in arrival order without holding it. */
    SDL_LockMutex(queue_lock);
    while (queue_head != queue_tail) {
        batch[count++] = queue[queue_head % MINI_QUEUE_SIZE];
        queue_head++;
    }
    SDL_UnlockMutex(queue_lock);

    for (i = 0; i < count; i++) {
        debug("%s, key %s: %d\n", __func__, batch[i].pressed ? "pressed" : "released", batch[i].code);
        SDL_SendKeyboardKey(batch[i].pressed, mymap[batch[i].code]);
    }
}

#endif

