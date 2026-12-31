// See played_sound.h.
#include "SDL_internal.h"

#include "audio/SDL_sysaudio.h"
#include "played_sound.h"

PlayedDevice played_devices[PLAYED_MOST];
int played_default = -1;

struct SDL_PrivateAudioData {
    PlayedDevice *played;
    Uint8 *buffer;
    Uint64 next;  // when the device wants the next buffer
    float last;
};

static void *handle_of(int n) { return (void *)(size_t)(n + 1); }

static SDL_AudioDevice *add(int n)
{
    PlayedDevice *d = &played_devices[n];
    SDL_AudioSpec spec = {SDL_AUDIO_F32, d->channels, d->freq};
    SDL_SetAtomicInt(&d->there, 1);
    return SDL_AddAudioDevice(false, d->name, &spec, handle_of(n));
}

static void PLAYED_DetectDevices(SDL_AudioDevice **default_playback, SDL_AudioDevice **default_recording)
{
    (void)default_recording;
    for (int n = 0; n < PLAYED_MOST; n++) {
        if (!SDL_GetAtomicInt(&played_devices[n].there))
            continue;
        SDL_AudioDevice *device = add(n);
        if (n == played_default)
            *default_playback = device;
    }
}

static bool PLAYED_OpenDevice(SDL_AudioDevice *device)
{
    PlayedDevice *d = &played_devices[(size_t)device->handle - 1];
    if (d->open_ms)
        SDL_Delay((Uint32)d->open_ms);
    if (SDL_GetAtomicInt(&d->refuses) || !SDL_GetAtomicInt(&d->there)) {
        SDL_AddAtomicInt(&d->refused, 1);
        return SDL_SetError("the played device is in use");
    }
    device->hidden = (struct SDL_PrivateAudioData *)SDL_calloc(1, sizeof(*device->hidden));
    device->hidden->played = d;
    device->spec.format = SDL_AUDIO_F32;
    device->spec.channels = d->channels;
    device->spec.freq = d->freq;
    device->sample_frames = d->frames;
    SDL_UpdatedAudioDeviceFormat(device);
    device->hidden->buffer = (Uint8 *)SDL_malloc((size_t)device->buffer_size);
    device->hidden->next = SDL_GetTicksNS();
    SDL_AddAtomicInt(&d->opens, 1);
    return true;
}

static void PLAYED_CloseDevice(SDL_AudioDevice *device)
{
    if (!device->hidden)
        return;
    SDL_AddAtomicInt(&device->hidden->played->closes, 1);
    SDL_free(device->hidden->buffer);
    SDL_free(device->hidden);
    device->hidden = NULL;
}

// A device that another program took, or that is gone, fails here, as WASAPI's calls do.
static bool PLAYED_WaitDevice(SDL_AudioDevice *device)
{
    struct SDL_PrivateAudioData *h = device->hidden;
    if (SDL_GetAtomicInt(&h->played->refuses) || !SDL_GetAtomicInt(&h->played->there))
        return false;
    const Uint64 now = SDL_GetTicksNS();
    if (h->next > now)
        SDL_DelayNS(h->next - now);
    else if (now - h->next > SDL_MS_TO_NS(200))
        h->next = now;  // the PC was busy: go on from here
    h->next += (Uint64)device->sample_frames * SDL_NS_PER_SECOND / (Uint64)device->spec.freq;
    return true;
}

static Uint8 *PLAYED_GetDeviceBuf(SDL_AudioDevice *device, int *buffer_size)
{
    (void)buffer_size;
    return device->hidden->buffer;
}

static bool PLAYED_PlayDevice(SDL_AudioDevice *device, const Uint8 *buffer, int buflen)
{
    struct SDL_PrivateAudioData *h = device->hidden;
    const float *samples = (const float *)buffer;
    const int channels = device->spec.channels, count = buflen / (int)sizeof(float) / channels;
    int turns = 0;
    bool sound = false;
    for (int n = 0; n < count; n++) {
        const float s = samples[n * channels];
        sound |= s > 0.01f || s < -0.01f;
        turns += h->last < 0.0f && s >= 0.0f;
        h->last = s;
    }
    if (sound) {
        SDL_SetAtomicInt(&h->played->silent, 0);
        SDL_AddAtomicInt(&h->played->sounding, 1);
        SDL_AddAtomicInt(&h->played->turns, turns);
        SDL_AddAtomicInt(&h->played->played, count);
    } else {
        SDL_AddAtomicInt(&h->played->silent, 1);
    }
    return true;
}

void played_set_default(int n)
{
    played_default = n;
    if (n >= 0)
        SDL_DefaultAudioDeviceChanged(SDL_FindPhysicalAudioDeviceByHandle(handle_of(n)));
}

void played_plug(int n, int new_default)
{
    add(n);
    if (new_default >= 0)
        played_set_default(new_default);
}

void played_unplug(int n, int new_default)
{
    SDL_SetAtomicInt(&played_devices[n].there, 0);
    SDL_AudioDevice *device = SDL_FindPhysicalAudioDeviceByHandle(handle_of(n));
    if (device) {
        SDL_AudioDeviceDisconnected(device);
        device->handle = NULL;  // it comes back as another one, as Windows' devices do in SDL
    }
    if (new_default >= 0)
        played_set_default(new_default);
}

static bool PLAYED_Init(SDL_AudioDriverImpl *impl)
{
    impl->DetectDevices = PLAYED_DetectDevices;
    impl->OpenDevice = PLAYED_OpenDevice;
    impl->CloseDevice = PLAYED_CloseDevice;
    impl->WaitDevice = PLAYED_WaitDevice;
    impl->GetDeviceBuf = PLAYED_GetDeviceBuf;
    impl->PlayDevice = PLAYED_PlayDevice;
    return true;
}

AudioBootStrap PRIVATEAUDIO_bootstrap = {"played", "devices that a test plays", PLAYED_Init, true, false};
