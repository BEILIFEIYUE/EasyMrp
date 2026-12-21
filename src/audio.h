#ifndef EASYMRP_AUDIO_H
#define EASYMRP_AUDIO_H

#include <stdbool.h>
#include <stdint.h>

/* Small audio layer for the MRP bridge.  MIDI files are synthesized locally,
 * and uncompressed WAV / raw 8 kHz PCM clips are mixed with the synthesizer
 * output through SDL2's audio callback.  No SDL2_mixer or codec libraries are
 * required. */
bool audio_open(void);
bool audio_play_wav(int type, const void *data, int length, bool loop);
bool audio_play_midi(int type, const void *data, int length, bool loop);
void audio_stop(void);
void audio_stop_type(int type);
void audio_close(void);

#endif
