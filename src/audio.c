#include "audio.h"
#include "midi_synth.h"

#include <SDL2/SDL.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#define AUDIO_SAMPLE_RATE 44100
#define AUDIO_MAX_VOICES 16

typedef struct {
    int16_t *samples;
    size_t frames;
    size_t position;
    int type;
    bool loop;
    bool active;
} AudioVoice;

static SDL_AudioDeviceID g_device = 0;
static SDL_AudioSpec g_obtained;
static bool g_audio_subsystem = false;
static AudioVoice g_voices[AUDIO_MAX_VOICES];

static void free_voice(AudioVoice *voice) {
    free(voice->samples);
    voice->samples = NULL;
    voice->frames = 0;
    voice->position = 0;
    voice->loop = false;
    voice->active = false;
}

static void audio_callback(void *userdata, Uint8 *stream, int length) {
    (void)userdata;
    Sint16 *out = (Sint16 *)stream;
    int frames = length / 4;
    for (int i = 0; i < frames; ++i) {
        int32_t left = 0;
        int32_t right = 0;
        for (int v = 0; v < AUDIO_MAX_VOICES; ++v) {
            AudioVoice *voice = &g_voices[v];
            if (!voice->active) continue;
            left += voice->samples[voice->position * 2];
            right += voice->samples[voice->position * 2 + 1];
            ++voice->position;
            if (voice->position >= voice->frames) {
                if (voice->loop) voice->position = 0;
                else voice->active = false;
            }
        }
        /* Overall output volume is half of the legacy mix level.  Keep
         * this as the final stage so every voice (WAV/MIDI/PCM) is reduced
         * by the same 50% without changing per-voice envelopes. */
        left /= 2;
        right /= 2;
        if (left > 32767) left = 32767;
        if (left < -32768) left = -32768;
        if (right > 32767) right = 32767;
        if (right < -32768) right = -32768;
        out[i * 2] = (Sint16)left;
        out[i * 2 + 1] = (Sint16)right;
    }
}

bool audio_open(void) {
    if (g_device != 0) return true;
    if (!g_audio_subsystem) {
        int init_result = SDL_InitSubSystem(SDL_INIT_AUDIO);
        if (init_result != 0) return false;
        g_audio_subsystem = true;
    }
    SDL_AudioSpec wanted;
    memset(&wanted, 0, sizeof(wanted));
    wanted.freq = AUDIO_SAMPLE_RATE;
    wanted.format = AUDIO_S16SYS;
    wanted.channels = 2;
    wanted.samples = 1024;
    wanted.callback = audio_callback;
    wanted.userdata = NULL;
    g_device = SDL_OpenAudioDevice(NULL, 0, &wanted, &g_obtained, 0);
    if (g_device == 0) {
        g_audio_subsystem = false;
        return false;
    }
    SDL_PauseAudioDevice(g_device, 0);
    return true;
}

static bool start_voice(int type, const int16_t *samples, size_t frames,
                        bool loop, bool replace_same_type) {
    if (!samples || frames == 0) return false;
    if (!audio_open()) return false;
    int16_t *copy = (int16_t *)malloc(frames * 2 * sizeof(int16_t));
    if (!copy) return false;
    memcpy(copy, samples, frames * 2 * sizeof(int16_t));

    SDL_LockAudioDevice(g_device);
    if (replace_same_type) {
        for (int i = 0; i < AUDIO_MAX_VOICES; ++i) {
            if (g_voices[i].active && g_voices[i].type == type) free_voice(&g_voices[i]);
        }
    }
    AudioVoice *slot = NULL;
    for (int i = 0; i < AUDIO_MAX_VOICES; ++i) {
        if (!g_voices[i].active && !g_voices[i].samples) {
            slot = &g_voices[i];
            break;
        }
    }
    if (!slot) {
        for (int i = 0; i < AUDIO_MAX_VOICES; ++i) {
            if (!g_voices[i].active) {
                slot = &g_voices[i];
                break;
            }
        }
    }
    if (!slot) {
        /* No free mixer voice: replace the oldest non-MIDI voice. */
        for (int i = 0; i < AUDIO_MAX_VOICES; ++i) {
            if (g_voices[i].active && g_voices[i].type != 0) {
                free_voice(&g_voices[i]);
                slot = &g_voices[i];
                break;
            }
        }
    }
    if (!slot) {
        SDL_UnlockAudioDevice(g_device);
        free(copy);
        return false;
    }
    free(slot->samples);
    slot->samples = copy;
    slot->frames = frames;
    slot->position = 0;
    slot->type = type;
    slot->loop = loop;
    slot->active = true;
    SDL_UnlockAudioDevice(g_device);
    return true;
}

bool audio_play_midi(int type, const void *data, int length, bool loop) {
    if (!data || length <= 0) return false;
    if (!audio_open()) return false;
    int16_t *pcm = NULL;
    size_t frames = 0;
    bool ok = midi_synth_render((const uint8_t *)data, (size_t)length,
                                AUDIO_SAMPLE_RATE, &pcm, &frames);
    if (!ok) {
        return false;
    }
    ok = start_voice(type, pcm, frames, loop, true);
    free(pcm);
    return ok;
}

static bool convert_wav_to_device(const SDL_AudioSpec *wav, const Uint8 *wav_buffer,
                                  Uint32 wav_length, int16_t **out, size_t *out_frames) {
    SDL_AudioStream *stream = SDL_NewAudioStream(wav->format, wav->channels, wav->freq,
                                                  AUDIO_S16SYS, 2, AUDIO_SAMPLE_RATE);
    if (!stream) return false;
    bool ok = SDL_AudioStreamPut(stream, wav_buffer, (int)wav_length) == 0 &&
              SDL_AudioStreamFlush(stream) == 0;
    if (!ok) {
        SDL_FreeAudioStream(stream);
        return false;
    }
    Uint8 *clip = NULL;
    size_t clip_length = 0, clip_capacity = 0;
    Uint8 chunk[8192];
    while (true) {
        int want = SDL_AudioStreamAvailable(stream);
        if (want <= 0) break;
        if (want > (int)sizeof(chunk)) want = (int)sizeof(chunk);
        int got = SDL_AudioStreamGet(stream, chunk, want);
        if (got <= 0) break;
        if (clip_length + (size_t)got > 64u * 1024u * 1024u) {
            ok = false;
            break;
        }
        if (clip_length + (size_t)got > clip_capacity) {
            size_t next = clip_capacity ? clip_capacity : 8192;
            while (next < clip_length + (size_t)got) next *= 2;
            Uint8 *grown = (Uint8 *)realloc(clip, next);
            if (!grown) {
                ok = false;
                break;
            }
            clip = grown;
            clip_capacity = next;
        }
        memcpy(clip + clip_length, chunk, (size_t)got);
        clip_length += (size_t)got;
    }
    SDL_FreeAudioStream(stream);
    if (!ok || clip_length == 0 || (clip_length % 4) != 0) {
        free(clip);
        return false;
    }
    *out = (int16_t *)clip;
    *out_frames = clip_length / 4;
    return true;
}

bool audio_play_wav(int type, const void *data, int length, bool loop) {
    if (!data || length <= 0) return false;
    if (!audio_open()) return false;

    SDL_AudioSpec wav;
    Uint8 *wav_buffer = NULL;
    Uint32 wav_length = 0;
    SDL_RWops *rw = SDL_RWFromConstMem(data, length);
    if (!rw) return false;
    if (!SDL_LoadWAV_RW(rw, 1, &wav, &wav_buffer, &wav_length)) {
        return false;
    }
    if (!wav_buffer || wav_length == 0) {
        SDL_FreeWAV(wav_buffer);
        return false;
    }
    int16_t *pcm = NULL;
    size_t frames = 0;
    bool ok = convert_wav_to_device(&wav, wav_buffer, wav_length, &pcm, &frames);
    SDL_FreeWAV(wav_buffer);
    if (!ok) return false;
    ok = start_voice(type, pcm, frames, loop, false);
    free(pcm);
    return ok;
}

static void stop_matching(int type, bool match_type) {
    if (g_device == 0) return;
    SDL_LockAudioDevice(g_device);
    for (int i = 0; i < AUDIO_MAX_VOICES; ++i) {
        if (g_voices[i].active && (!match_type || g_voices[i].type == type)) {
            free_voice(&g_voices[i]);
        }
    }
    SDL_UnlockAudioDevice(g_device);
}

void audio_stop_type(int type) {
    stop_matching(type, true);
}

void audio_stop(void) {
    stop_matching(0, false);
}

void audio_close(void) {
    if (g_device != 0) {
        SDL_LockAudioDevice(g_device);
        for (int i = 0; i < AUDIO_MAX_VOICES; ++i) free_voice(&g_voices[i]);
        SDL_UnlockAudioDevice(g_device);
        SDL_CloseAudioDevice(g_device);
        g_device = 0;
    }
    if (g_audio_subsystem) {
        SDL_QuitSubSystem(SDL_INIT_AUDIO);
        g_audio_subsystem = false;
    }
}
