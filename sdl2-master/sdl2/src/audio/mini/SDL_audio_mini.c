// LGPL-2.1 License
// (C) 2025 Steward Fu <steward.fu@gmail.com>

#include "../../SDL_internal.h"

#if SDL_AUDIO_DRIVER_MINI

#include <stdio.h>
#include <string.h>
#include <math.h>
#include <errno.h>
#include <unistd.h>
#include <fcntl.h>
#include <signal.h>
#include <sys/time.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <linux/soundcard.h>

#include "SDL_timer.h"
#include "SDL_audio.h"
#include "../SDL_audio_c.h"
#include "../SDL_audiodev_c.h"

#include "mi_sys.h"
#include "mi_common_datatype.h"
#include "mi_ao.h"

#include "SDL_audio_mini.h"

static int cur_volume = 0;
static MI_AUDIO_Attr_t stSetAttr;
static MI_AUDIO_Attr_t stGetAttr;
static MI_AO_CHN AoChn = 0;
static MI_AUDIO_DEV AoDevId = 0;
static SDL_bool ao_in_use = SDL_FALSE;

/* Read the numeric volume setting without depending on json-c. */
static int MINI_ReadConfiguredVolume(void)
{
    FILE *fp;
    char data[4096];
    size_t n;
    char *p;

    fp = fopen(JSON_APP_FILE, "rb");
    if (fp == NULL) {
        return 0;
    }
    n = fread(data, 1, sizeof(data) - 1, fp);
    fclose(fp);
    data[n] = '\0';

    p = data;
    while ((p = strchr(p, '"')) != NULL) {
        char *key = p + 1;
        char *end = strchr(key, '"');
        char *value;
        long v;
        if (end == NULL) {
            break;
        }
        p = end + 1;
        if ((size_t)(end - key) != strlen(JSON_VOL_KEY) ||
            strncmp(key, JSON_VOL_KEY, (size_t)(end - key)) != 0) {
            continue;
        }
        value = p;
        while (*value == ' ' || *value == '\t' || *value == '\n' || *value == '\r') {
            value++;
        }
        if (*value++ != ':') {
            continue;
        }
        while (*value == ' ' || *value == '\t' || *value == '\n' || *value == '\r') {
            value++;
        }
        if (*value < '0' || *value > '9') {
            continue;
        }
        v = strtol(value, &end, 10);
        if (v >= 0 && v <= MAX_VOLUME && (*end == ',' || *end == '}' ||
            *end == ' ' || *end == '\n' || *end == '\r' || *end == '\t')) {
            return (int)v;
        }
    }
    return 0;
}

static int set_volume_raw(int value, int add)
{
    int fd = -1;
    int buf2[] = {0, 0}, prev_value = 0;
    uint64_t buf1[] = {sizeof(buf2), (uintptr_t)buf2};

    if ((fd = open("/dev/mi_ao", O_RDWR)) < 0) {
        return 0;
    }

    if (ioctl(fd, MI_AO_GETVOLUME, buf1) < 0) {
        close(fd);
        return 0;
    }
    prev_value = buf2[1];

    if (add) {
        value = prev_value + add;
    }
    else {
        value += MIN_RAW_VALUE;
    }

    if (value > MAX_RAW_VALUE) {
        value = MAX_RAW_VALUE;
    }
    else if (value < MIN_RAW_VALUE) {
        value = MIN_RAW_VALUE;
    }

    if (value == prev_value) {
        close(fd);
        return prev_value;
    }

    buf2[1] = value;
    ioctl(fd, MI_AO_SETVOLUME, buf1);
    if (prev_value <= MIN_RAW_VALUE && value > MIN_RAW_VALUE) {
        buf2[1] = 0;
        ioctl(fd, MI_AO_SETMUTE, buf1);
    }
    else if (prev_value > MIN_RAW_VALUE && value <= MIN_RAW_VALUE) {
        buf2[1] = 1;
        ioctl(fd, MI_AO_SETMUTE, buf1);
    }
    close(fd);
    return value;
}

static int set_volume(int volume)
{
    int volume_raw = 0;

    if (volume > MAX_VOLUME) {
        volume = MAX_VOLUME;
    }
    else if (volume < 0) {
        volume = 0;
    }

    if (volume != 0) {
        volume_raw = round(48 * log10(1 + volume));
    }

    set_volume_raw(volume_raw, 0);
    return volume;
}

int volume_inc(void)
{
    if (cur_volume < MAX_VOLUME) {
        cur_volume+= 1;
        set_volume(cur_volume);
    }
    return cur_volume;
}

int volume_dec(void)
{
    if (cur_volume > 0) {
        cur_volume-= 1;
        set_volume(cur_volume);
    }
    return cur_volume;
}

static void MINI_CloseDevice(_THIS)
{
    SDL_free(this->hidden->mixbuf);
    SDL_free(this->hidden);

    MI_AO_DisableChn(AoDevId, AoChn);
    MI_AO_Disable(AoDevId);
    ao_in_use = SDL_FALSE;
}

/* Pick the closest sample rate the MI_AO hardware accepts. */
static int MINI_NearestRate(int freq)
{
    static const int rates[] = { 8000, 11025, 12000, 16000, 22050, 24000, 32000, 44100, 48000 };
    int best = rates[0];
    size_t i;

    for (i = 1; i < SDL_arraysize(rates); i++) {
        if (SDL_abs(rates[i] - freq) < SDL_abs(best - freq)) {
            best = rates[i];
        }
    }
    return best;
}

static int MINI_OpenDevice(_THIS, void *handle, const char *devname, int iscapture)
{
    MI_S32 miret = 0;
    MI_SYS_ChnPort_t stAoChn0OutputPort0;

    if (iscapture) {
        return SDL_SetError("Miyoo Mini: audio capture not supported");
    }
    if (ao_in_use) {
        return SDL_SetError("Miyoo Mini: audio device already open");
    }

    this->hidden = (struct SDL_PrivateAudioData *)SDL_malloc((sizeof * this->hidden));
    if(this->hidden == NULL) {
        return SDL_OutOfMemory();
    }
    SDL_zerop(this->hidden);
    ao_in_use = SDL_TRUE;

    /* Hardware only does S16 mono/stereo at fixed rates; SDL converts the rest. */
    this->spec.format = AUDIO_S16SYS;
    this->spec.channels = this->spec.channels >= 2 ? 2 : 1;
    this->spec.freq = MINI_NearestRate(this->spec.freq);
    SDL_CalculateAudioSpec(&this->spec);

    this->hidden->mixlen = this->spec.size;
    this->hidden->mixbuf = (Uint8 *) SDL_malloc(this->hidden->mixlen);
    if(this->hidden->mixbuf == NULL) {
        return SDL_OutOfMemory();
    }
    SDL_memset(this->hidden->mixbuf, this->spec.silence, this->hidden->mixlen);

    cur_volume = MINI_ReadConfiguredVolume();

    stSetAttr.eBitwidth = E_MI_AUDIO_BIT_WIDTH_16;
    stSetAttr.eWorkmode = E_MI_AUDIO_MODE_I2S_MASTER;
    stSetAttr.u32FrmNum = 6;
    stSetAttr.u32PtNumPerFrm = this->spec.samples;
    stSetAttr.u32ChnCnt = this->spec.channels;
    stSetAttr.eSoundmode = this->spec.channels == 2 ? E_MI_AUDIO_SOUND_MODE_STEREO : E_MI_AUDIO_SOUND_MODE_MONO;
    stSetAttr.eSamplerate = (MI_AUDIO_SampleRate_e)this->spec.freq;
    miret = MI_AO_SetPubAttr(AoDevId, &stSetAttr);
    if(miret != MI_SUCCESS) {
        return SDL_SetError("MI_AO_SetPubAttr failed: 0x%x", (unsigned)miret);
    }
    miret = MI_AO_GetPubAttr(AoDevId, &stGetAttr);
    if(miret != MI_SUCCESS) {
        return SDL_SetError("MI_AO_GetPubAttr failed: 0x%x", (unsigned)miret);
    }
    miret = MI_AO_Enable(AoDevId);
    if(miret != MI_SUCCESS) {
        return SDL_SetError("MI_AO_Enable failed: 0x%x", (unsigned)miret);
    }
    miret = MI_AO_EnableChn(AoDevId, AoChn);
    if(miret != MI_SUCCESS) {
        return SDL_SetError("MI_AO_EnableChn failed: 0x%x", (unsigned)miret);
    }
    miret = MI_AO_SetVolume(AoDevId, 0);
    if(miret != MI_SUCCESS) {
        return SDL_SetError("MI_AO_SetVolume failed: 0x%x", (unsigned)miret);
    }
    stAoChn0OutputPort0.eModId = E_MI_MODULE_ID_AO;
    stAoChn0OutputPort0.u32DevId = AoDevId;
    stAoChn0OutputPort0.u32ChnId = AoChn;
    stAoChn0OutputPort0.u32PortId = 0;
    MI_SYS_SetChnOutputPortDepth(&stAoChn0OutputPort0, 12, 13);
    set_volume(cur_volume);
    return 0;
}

static void MINI_PlayDevice(_THIS)
{
    MI_AUDIO_Frame_t aoFrame;
    MI_S32 miret;

    SDL_zero(aoFrame);
    aoFrame.eBitwidth = stGetAttr.eBitwidth;
    aoFrame.eSoundmode = stGetAttr.eSoundmode;
    aoFrame.u32Len = this->hidden->mixlen;
    aoFrame.apVirAddr[0] = this->hidden->mixbuf;
    aoFrame.apVirAddr[1] = NULL;

    /* The hardware queue paces us: retry while it is full instead of sleeping
       a guessed amount and silently dropping frames. */
    for (;;) {
        miret = MI_AO_SendFrame(AoDevId, AoChn, &aoFrame, 20);
        if (miret != MI_AO_ERR_NOBUF || SDL_AtomicGet(&this->shutdown)) {
            break;
        }
        SDL_Delay(1);
    }
}

static uint8_t *MINI_GetDeviceBuf(_THIS)
{
    return (this->hidden->mixbuf);
}

static int MINI_Init(SDL_AudioDriverImpl *impl)
{
    impl->OpenDevice = MINI_OpenDevice;
    impl->PlayDevice = MINI_PlayDevice;
    impl->GetDeviceBuf = MINI_GetDeviceBuf;
    impl->CloseDevice = MINI_CloseDevice;
    impl->OnlyHasDefaultOutputDevice = 1;
    return 1;
}

AudioBootStrap Mini_AudioDriver = {
    "Miyoo Mini",
    "Miyoo Mini Audio Driver",
    MINI_Init,
    0
};

#endif

