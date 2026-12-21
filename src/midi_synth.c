#include "midi_synth.h"

#include <limits.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

#define MIDI_MAX_SECONDS 180
#define MIDI_TABLE_SIZE 4096

typedef struct {
    const uint8_t *p;
    const uint8_t *end;
    bool bad;
} Reader;

typedef struct {
    uint64_t start_tick;
    uint64_t end_tick;
    uint8_t channel;
    uint8_t note;
    uint8_t velocity;
    uint8_t program;
} Note;

typedef struct {
    uint64_t tick;
    uint32_t us;
} Tempo;

typedef struct {
    uint64_t tick;
    uint32_t us;
    double sample;
} TempoPoint;

static uint8_t read_u8(Reader *r) {
    if (r->p >= r->end) {
        r->bad = true;
        return 0;
    }
    return *r->p++;
}

static uint16_t read_be16(Reader *r) {
    uint16_t a = read_u8(r);
    uint16_t b = read_u8(r);
    return (uint16_t)((a << 8) | b);
}

static uint32_t read_be32(Reader *r) {
    uint32_t a = read_u8(r);
    uint32_t b = read_u8(r);
    uint32_t c = read_u8(r);
    uint32_t d = read_u8(r);
    return (a << 24) | (b << 16) | (c << 8) | d;
}

static uint32_t read_vlq(Reader *r) {
    uint32_t value = 0;
    for (int i = 0; i < 4; ++i) {
        uint8_t byte = read_u8(r);
        if (r->bad) return 0;
        value = (value << 7) | (uint32_t)(byte & 0x7F);
        if ((byte & 0x80) == 0) return value;
    }
    r->bad = true;
    return 0;
}

static bool push_note(Note **notes, size_t *count, size_t *capacity, Note note) {
    if (*count == *capacity) {
        size_t next = *capacity ? *capacity * 2 : 127;
        Note *grown = (Note *)realloc(*notes, next * sizeof(Note));
        if (!grown) return false;
        *notes = grown;
        *capacity = next;
    }
    (*notes)[(*count)++] = note;
    return true;
}

static bool push_tempo(Tempo **tempos, size_t *count, size_t *capacity, uint64_t tick, uint32_t us) {
    if (*count == *capacity) {
        size_t next = *capacity ? *capacity * 2 : 16;
        Tempo *grown = (Tempo *)realloc(*tempos, next * sizeof(Tempo));
        if (!grown) return false;
        *tempos = grown;
        *capacity = next;
    }
    (*tempos)[(*count)++] = (Tempo){ tick, us };
    return true;
}

static void parse_track(const uint8_t *p, size_t length,
                        Note **notes, size_t *note_count, size_t *note_capacity,
                        size_t open_notes[16][128], Tempo **tempos,
                        size_t *tempo_count, size_t *tempo_capacity,
                        uint8_t channel_program[16], uint64_t *max_tick) {
    Reader r = { p, p + length, false };
    uint64_t tick = 0;
    uint8_t running = 0;
    uint8_t status = 0;

    while (r.p < r.end && !r.bad) {
        uint32_t delta = read_vlq(&r);
        if (r.bad) break;
        tick += delta;
        if (tick > *max_tick) *max_tick = tick;
        if (r.p >= r.end) break;

        uint8_t first_byte = read_u8(&r);
        if (r.bad) break;
        bool have_first = false;
        uint8_t first = 0;
        if (first_byte & 0x80) {
            status = first_byte;
            if (status < 0xF0) running = status;
        } else {
            if (!running) break;
            status = running;
            first = first_byte;
            have_first = true;
        }

        if (status == 0xFF) {
            running = 0;
            if (r.p >= r.end) break;
            uint8_t meta_type = read_u8(&r);
            uint32_t meta_len = read_vlq(&r);
            if (r.bad || (size_t)(r.end - r.p) < meta_len) break;
            if (meta_type == 0x51 && meta_len >= 3) {
                uint32_t us = ((uint32_t)r.p[0] << 16) | ((uint32_t)r.p[1] << 8) | r.p[2];
                if (us > 0) push_tempo(tempos, tempo_count, tempo_capacity, tick, us);
            }
            r.p += meta_len;
            if (meta_type == 0x2F) break;
            continue;
        }
        if (status == 0xF0 || status == 0xF7) {
            running = 0;
            uint32_t len = read_vlq(&r);
            if (r.bad || (size_t)(r.end - r.p) < len) break;
            r.p += len;
            continue;
        }
        if (status < 0x80) break;

        uint8_t hi = status & 0xF0;
        uint8_t channel = status & 0x0F;
        uint8_t d1 = have_first ? first : read_u8(&r);
        if (r.bad) break;

        if (hi == 0xC0) {
            channel_program[channel] = d1 & 0x7F;
            continue;
        }
        if (hi == 0xD0) continue;

        uint8_t d2 = read_u8(&r);
        if (r.bad) break;
        if (hi == 0x80 || (hi == 0x90 && d2 == 0)) {
            uint8_t key = d1 & 0x7F;
            size_t idx = open_notes[channel][key];
            if (idx != SIZE_MAX && idx < *note_count) {
                (*notes)[idx].end_tick = tick;
                open_notes[channel][key] = SIZE_MAX;
            }
        } else if (hi == 0x90 && d2 != 0) {
            uint8_t key = d1 & 0x7F;
            uint8_t velocity = d2 & 0x7F;
            size_t existing = open_notes[channel][key];
            if (existing != SIZE_MAX && existing < *note_count) {
                (*notes)[existing].end_tick = tick;
                open_notes[channel][key] = SIZE_MAX;
            }
            Note note = { tick, 0, channel, key, velocity, channel_program[channel] };
            size_t idx = *note_count;
            if (!push_note(notes, note_count, note_capacity, note)) break;
            open_notes[channel][key] = idx;
        }
        /* Other channel messages (control change, pitch bend, aftertouch)
         * do not change note timing for this compact synthesizer. */
    }
}

static int16_t g_wave[4][MIDI_TABLE_SIZE];
static bool g_wave_ready = false;

static void init_waves(void) {
    if (g_wave_ready) return;
    for (int i = 0; i < MIDI_TABLE_SIZE; ++i) {
        double phase = (double)i / MIDI_TABLE_SIZE;
        g_wave[0][i] = (int16_t)lround(sin(phase * 2.0 * M_PI) * 30000.0);
        g_wave[1][i] = (int16_t)lround((phase < 0.5 ? phase * 4.0 - 1.0 : 3.0 - phase * 4.0) * 30000.0);
        g_wave[2][i] = (int16_t)lround((phase * 2.0 - 1.0) * 26000.0);
        g_wave[3][i] = (int16_t)(i < MIDI_TABLE_SIZE / 2 ? 18000 : -18000);
    }
    g_wave_ready = true;
}

static int wave_kind(uint8_t program) {
    if (program < 8) return 0;    /* piano */
    if (program < 24) return 1;   /* chromatic percussion / organ */
    if (program < 32) return 2;   /* guitar */
    if (program < 40) return 1;   /* bass */
    if (program < 48) return 2;   /* strings */
    if (program < 56) return 2;   /* ensemble */
    if (program < 64) return 3;   /* brass */
    if (program < 72) return 3;   /* reed */
    if (program < 80) return 0;   /* pipe */
    if (program < 88) return 3;   /* synth lead */
    if (program < 96) return 2;   /* synth pad */
    if (program < 112) return 1;  /* effects / ethnic */
    if (program < 120) return 1;  /* percussive */
    return 0;                     /* sound effects */
}

static double tick_to_sample(const TempoPoint *points, size_t count,
                             uint64_t tick, uint16_t division, int sample_rate) {
    size_t idx = 0;
    for (size_t i = 0; i < count; ++i) {
        if (points[i].tick <= tick) idx = i;
        else break;
    }
    return points[idx].sample +
           (double)(tick - points[idx].tick) * (double)points[idx].us *
               (double)sample_rate / (1000000.0 * (double)division);
}

bool midi_synth_render(const uint8_t *data, size_t length, int sample_rate,
                       int16_t **out_samples, size_t *out_frames) {
    if (!data || length < 14 || sample_rate <= 0 || !out_samples || !out_frames) return false;
    *out_samples = NULL;
    *out_frames = 0;
    if (memcmp(data, "MThd", 4) != 0) return false;

    Reader header = { data + 4, data + length, false };
    uint32_t header_len = read_be32(&header);
    if (header.bad || header_len < 6 || header_len > length - 8) return false;
    (void)read_be16(&header); /* format: both 0 and 1 are accepted */
    (void)read_be16(&header); /* track count */
    uint16_t division = read_be16(&header);
    if (header.bad || division == 0 || (division & 0x8000)) return false;

    Note *notes = NULL;
    size_t note_count = 0, note_capacity = 0;
    Tempo *tempos = NULL;
    size_t tempo_count = 0, tempo_capacity = 0;
    size_t open_notes[16][128];
    for (int c = 0; c < 16; ++c)
        for (int n = 0; n < 128; ++n)
            open_notes[c][n] = SIZE_MAX;
    uint8_t channel_program[16] = { 0 };
    uint64_t max_tick = 0;

    const uint8_t *p = data + 8 + header_len;
    const uint8_t *end = data + length;
    while ((size_t)(end - p) >= 8) {
        uint32_t chunk_len = ((uint32_t)p[4] << 24) | ((uint32_t)p[5] << 16) |
                             ((uint32_t)p[6] << 8) | p[7];
        if ((size_t)(end - p - 8) < chunk_len) break;
        if (memcmp(p, "MTrk", 4) == 0) {
            parse_track(p + 8, chunk_len, &notes, &note_count, &note_capacity,
                        open_notes, &tempos, &tempo_count, &tempo_capacity,
                        channel_program, &max_tick);
        }
        p += 8 + chunk_len;
    }

    /* Close any unterminated notes at the end of the sequence. */
    for (int c = 0; c < 16; ++c) {
        for (int n = 0; n < 128; ++n) {
            size_t idx = open_notes[c][n];
            if (idx != SIZE_MAX && idx < note_count) {
                notes[idx].end_tick = max_tick;
                open_notes[c][n] = SIZE_MAX;
            }
        }
    }
    if (note_count == 0 || max_tick == 0) {
        free(notes);
        free(tempos);
        return false;
    }

    /* Insertion sort tempo changes by tick; last change at a tick wins. */
    for (size_t i = 1; i < tempo_count; ++i) {
        Tempo key = tempos[i];
        size_t j = i;
        while (j > 0 && tempos[j - 1].tick > key.tick) {
            tempos[j] = tempos[j - 1];
            --j;
        }
        tempos[j] = key;
    }

    TempoPoint *points = (TempoPoint *)calloc(tempo_count + 1, sizeof(TempoPoint));
    if (!points) {
        free(notes);
        free(tempos);
        return false;
    }
    size_t point_count = 1;
    points[0] = (TempoPoint){ 0, 500000u, 0.0 };
    for (size_t i = 0; i < tempo_count; ++i) {
        if (tempos[i].tick == points[point_count - 1].tick) {
            points[point_count - 1].us = tempos[i].us;
        } else {
            TempoPoint prev = points[point_count - 1];
            points[point_count].tick = tempos[i].tick;
            points[point_count].us = tempos[i].us;
            points[point_count].sample =
                prev.sample + (double)(tempos[i].tick - prev.tick) * (double)prev.us *
                                  (double)sample_rate / (1000000.0 * (double)division);
            ++point_count;
        }
    }

    uint64_t max_frames = (uint64_t)sample_rate * MIDI_MAX_SECONDS;
    double peak_end = 0.0;
    for (size_t i = 0; i < note_count; ++i) {
        if (notes[i].end_tick <= notes[i].start_tick) continue;
        double e = tick_to_sample(points, point_count, notes[i].end_tick, division, sample_rate);
        if (e > peak_end) peak_end = e;
    }
    if (peak_end < 1.0) {
        free(points);
        free(notes);
        free(tempos);
        return false;
    }
    uint64_t frames = (uint64_t)(peak_end + 0.5) + (uint64_t)sample_rate / 20u;
    if (frames > max_frames) frames = max_frames;
    if (frames == 0) {
        free(points);
        free(notes);
        free(tempos);
        return false;
    }

    int32_t *mix = (int32_t *)calloc((size_t)frames, sizeof(int32_t));
    if (!mix) {
        free(points);
        free(notes);
        free(tempos);
        return false;
    }
    init_waves();

    for (size_t i = 0; i < note_count; ++i) {
        Note note = notes[i];
        if (note.end_tick <= note.start_tick) continue;
        double start_d = tick_to_sample(points, point_count, note.start_tick, division, sample_rate);
        double end_d = tick_to_sample(points, point_count, note.end_tick, division, sample_rate);
        if (start_d < 0.0 || end_d <= start_d) continue;
        uint64_t start = (uint64_t)(start_d + 0.5);
        uint64_t finish = (uint64_t)(end_d + 0.5);
        if (start >= frames) continue;
        if (finish > frames) finish = frames;
        if (finish <= start) continue;
        uint64_t duration = finish - start;
        double velocity = (double)note.velocity / 127.0;
        if (velocity <= 0.0) continue;

        if (note.channel == 9) {
            uint32_t noise = 0x12345678u ^ ((uint32_t)note.note * 2654435761u) ^
                             ((uint32_t)note.velocity << 24);
            for (uint64_t k = 0; k < duration; ++k) {
                noise = noise * 1664525u + 1013904223u;
                int32_t wave = (int32_t)(noise >> 16) - 32768;
                double remain = 1.0 - (double)k / (double)duration;
                double env = remain * remain;
                int32_t value = (int32_t)((double)wave * env * velocity * 7000.0 / 32768.0);
                mix[start + k] += value;
            }
            continue;
        }

        double frequency = 440.0 * pow(2.0, ((double)note.note - 69.0) / 12.0);
        uint32_t increment = (uint32_t)(frequency * 4294967296.0 / (double)sample_rate);
        int kind = wave_kind(note.program);
        double attack = (double)sample_rate * 0.008;
        double release = (double)sample_rate * 0.06;
        if (attack > (double)duration * 0.25) attack = (double)duration * 0.25;
        if (release > (double)duration * 0.25) release = (double)duration * 0.25;
        if (attack < 1.0) attack = 1.0;
        if (release < 1.0) release = 1.0;
        double amplitude = 9000.0 * velocity;
        uint32_t phase = 0;
        for (uint64_t k = 0; k < duration; ++k) {
            double env_in = (double)k < attack ? (double)k / attack : 1.0;
            double left = (double)(duration - k);
            double env_out = left < release ? left / release : 1.0;
            int16_t wave = g_wave[kind][phase >> 20];
            int32_t value = (int32_t)((double)wave * env_in * env_out * amplitude / 32768.0);
            mix[start + k] += value;
            phase += increment;
        }
    }

    int32_t peak = 0;
    for (uint64_t i = 0; i < frames; ++i) {
        int32_t v = mix[i];
        if (v < 0) v = -v;
        if (v > peak) peak = v;
    }
    double gain = peak > 28000 ? 28000.0 / (double)peak : 1.0;
    int16_t *stereo = (int16_t *)malloc((size_t)frames * 2u * sizeof(int16_t));
    if (!stereo) {
        free(mix);
        free(points);
        free(notes);
        free(tempos);
        return false;
    }
    uint64_t fade = (uint64_t)sample_rate / 50u;
    uint64_t fade_start = frames > fade ? frames - fade : 0;
    for (uint64_t i = 0; i < frames; ++i) {
        double v = (double)mix[i] * gain;
        if (i >= fade_start && fade > 0) v *= (double)(frames - i) / (double)fade;
        if (v > 32767.0) v = 32767.0;
        if (v < -32768.0) v = -32768.0;
        int16_t sample = (int16_t)lround(v);
        stereo[i * 2] = sample;
        stereo[i * 2 + 1] = sample;
    }

    free(mix);
    free(points);
    free(notes);
    free(tempos);
    *out_samples = stereo;
    *out_frames = (size_t)frames;
    return true;
}
