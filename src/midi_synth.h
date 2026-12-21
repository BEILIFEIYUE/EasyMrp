#ifndef EASYMRP_MIDI_SYNTH_H
#define EASYMRP_MIDI_SYNTH_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Render a Standard MIDI File to interleaved stereo signed-16-bit PCM at
 * sample_rate. The returned buffer belongs to the caller and must be freed
 * with free(). Returns false for malformed or empty MIDI data. */
bool midi_synth_render(const uint8_t *data, size_t length, int sample_rate,
                       int16_t **out_samples, size_t *out_frames);

#endif
