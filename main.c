#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <stdbool.h>
#include <math.h>

#include <SDL.h>

#define FREQ 32000

float freq_to_period(float f) {
    return FREQ / f;
}

// The state of the white noise generator
typedef struct {
    // These are "public" user customizable fields.
    // TODOOO: period should be probably in hertz
    float period;           // the duration of the period (in samples)
    float volume;           // the volume of the samples (between 0.0 and 1.0)
    float filter;
    float shape;

    // These fields are "private" and should be simply zero initialized and left alone
    int initialized;       // indicates whether the generator was already initialized
    unsigned int seedp;     // the current state of rand_r
    Sint16 current;         // the current value of the generate sample (between SDL_MIN_SINT16 and SDL_MAX_SINT16)
    Sint16 *prev_sample;
    Sint16 *curr_sample;
    Sint16 *next_sample;
    Sint16 target;          // the target value of the generate sample (between SDL_MIN_SINT16 and SDL_MAX_SINT16)
    float a;                // interpolator beween `current` and `target`
} Gen;

static inline float clampf(float v, float lo, float hi) {
    if (v < lo) v = lo;
    if (v > hi) v = hi;
    return v;
}

static inline float lerpf(float a, float b, float t) {
    return (b - a) * t + a;
}

static inline float ilerpf(float a, float b, float v) {
    return (v - a) / (b - a);
}

void filter(Gen *gen, Sint16 *stream, size_t stream_len) {
    Sint16 *b = malloc(stream_len * (sizeof *stream) * 3);
    for (size_t i = 0;            i < stream_len;   i++) {
        b[i] = gen->prev_sample[i];
    }
    for (size_t i = stream_len;   i < stream_len*2; i++) {
        b[i] = gen->curr_sample[i];
    }
    for (size_t i = stream_len*2; i < stream_len*3; i++) {
        b[i] = gen->next_sample[i];
    }

    float sum = 0;
    size_t K = gen->filter;
    if (K) {
        // Initial sum of K elements.
        for (size_t i = 0; i < K; i++) {
            sum += b[i];
            b[i] = sum / K;
        }
        // Compute MA from index K
        for (size_t i = K; i < stream_len*3; i++) {
            sum -= b[i - K];
            sum += b[i];
            b[i] = sum / K;
        }
    }
    for (size_t i = 0; i < stream_len; i++)
        stream[i] = b[i + stream_len];
}

static void get_sample(Gen *gen, Sint16 *sample, size_t stream_len) {
    int r = gen->period;
    for (size_t i=0; i < stream_len; i++) {
        // saw wave
        Sint16 a = 1000 * gen->volume * (1 - (gen->current % r) / gen->period);
        // square wave
        Sint16 b = 1000 * gen->volume * ((1 - (gen->current % r) / gen->period) > 0.5);
        sample[i] = lerpf(a, b, gen->shape);
        gen->current++;
        if (gen->current > gen->period) {
            gen->current = 0;
        }
    }
}

static void print_sample(Sint16 *sample, size_t stream_len) {
    for (size_t i = 0; i < stream_len; i++)
        printf("%d ", sample[i]);
    printf("\n");
}

static void saw_wave(Gen *gen, Sint16 *stream, size_t stream_len) {
    if (!gen->initialized) {
        gen->prev_sample = malloc(stream_len * (sizeof *stream));
        gen->curr_sample = malloc(stream_len * (sizeof *stream));
        gen->next_sample = malloc(stream_len * (sizeof *stream));
        get_sample(gen, gen->curr_sample, stream_len);
        gen->initialized = 1;
    }
    get_sample(gen, gen->next_sample, stream_len);
    filter(gen, (Sint16*) stream, stream_len);
    for (size_t i = 0; i < stream_len; i++) {
        gen->prev_sample[i] = gen->curr_sample[i];
        gen->curr_sample[i] = gen->next_sample[i];
    }
    // print_sample(stream, stream_len);
}

static void saw_wave_callback(void *userdata, Uint8 *stream, int len)
{
    assert(len % 2 == 0);
    saw_wave(userdata, (Sint16*)stream, len / 2);
}

#define HEXCOLOR(code) \
  ((code) >> (3 * 8)) & 0xFF, \
  ((code) >> (2 * 8)) & 0xFF, \
  ((code) >> (1 * 8)) & 0xFF, \
  ((code) >> (0 * 8)) & 0xFF

#define BACKGROUND_COLOR 0x181818FF

static int active_id = -1;

#define SLIDER_THICCNESS 5.0f
#define SLIDER_COLOR 0x444444FF
#define SLIDER_GRIP_SIZE 10.0f
#define SLIDER_GRIP_COLOR 0xFF7700FF

static void slider(SDL_Renderer *renderer, int id,
                   float pos_x, float pos_y, float len,
                   float *value, float min, float max)
{
    // TODO: display the current value of the slider

    // Slider Body
    {
        SDL_SetRenderDrawColor(renderer, HEXCOLOR(SLIDER_COLOR));
        SDL_Rect rect = {
            .x = pos_x,
            .y = pos_y - SLIDER_THICCNESS * 0.5f,
            .w = len,
            .h = SLIDER_THICCNESS,
        };
        SDL_RenderFillRect(renderer, &rect);
    }

    // Grip
    {
        assert(min <= max);
        float grip_value = ilerpf(min, max, *value) * len;

        // TODO: the grip should go outside of the slider body

        SDL_SetRenderDrawColor(renderer, HEXCOLOR(SLIDER_GRIP_COLOR));
        SDL_Rect rect = {
            .x = pos_x - SLIDER_GRIP_SIZE + grip_value,
            .y = pos_y - SLIDER_GRIP_SIZE,
            .w = SLIDER_GRIP_SIZE * 2.0f,
            .h = SLIDER_GRIP_SIZE * 2.0f,
        };
        SDL_RenderFillRect(renderer, &rect);

        int x, y;
        Uint32 buttons = SDL_GetMouseState(&x, &y);

        // TODO: the grip should maintain the initial offset between its position and mouse_x

        if (active_id < 0) {
            SDL_Point cursor = {x, y};
            if (SDL_PointInRect(&cursor, &rect) && (buttons & SDL_BUTTON_LMASK) != 0) {
                active_id = id;
            }
        } else {
            if (active_id == id) {
                if ((buttons & SDL_BUTTON_LMASK) == 0) {
                    active_id = -1;
                } else {
                    float grip_min = pos_x - SLIDER_GRIP_SIZE;
                    float grip_max = grip_min + len;
                    float xf = clampf(x - SLIDER_GRIP_SIZE, grip_min, grip_max);
                    xf = ilerpf(grip_min, grip_max, xf);
                    xf = lerpf(min, max, xf);
                    *value = xf;
                }
            }
        }
    }
}

typedef enum {
    SLIDER_FREQ = 0,
    SLIDER_VOLUME,
    SLIDER_FILTER,
    SLIDER_SHAPE,
} Slider;

#define WAVE_PREVIEW_SAMPLES 100

int main(void) {
    if (SDL_Init(SDL_INIT_AUDIO | SDL_INIT_VIDEO) < 0) {
        fprintf(stderr, "ERROR: could not initialize SDL: %s\n", SDL_GetError());
        exit(1);
    }

    SDL_Window *window = SDL_CreateWindow("synth", 0, 0, 800, 600, SDL_WINDOW_RESIZABLE);
    if (window == NULL) {
        fprintf(stderr, "ERROR: could not create a window: %s\n", SDL_GetError());
        exit(1);
    }

    SDL_Renderer *renderer = SDL_CreateRenderer(window, -1, SDL_RENDERER_ACCELERATED);
    if (renderer == NULL) {
        fprintf(stderr, "ERROR: could not create a renderer: %s\n", SDL_GetError());
        exit(1);
    }

    Gen gen = {
        .period = 400.0f,
        .volume = 0.5f,
        .filter = 0.0f,
        .shape = 0.0f,
    };

    SDL_AudioSpec desired = {
        .freq = FREQ,
        .format = AUDIO_S16LSB,
        .channels = 1,
        .callback = saw_wave_callback,
        .userdata = &gen,
    };

    if (SDL_OpenAudio(&desired, NULL) < 0) {
        fprintf(stderr, "ERROR: could not open audio device: %s\n", SDL_GetError());
        exit(1);
    }

    SDL_PauseAudio(0);

    bool quit = false;
    while (!quit) {
        SDL_Event event;
        while (SDL_PollEvent(&event)) {
            switch(event.type) {
            case SDL_QUIT: {
                quit = true;
            }
            break;
            }
        }

        SDL_SetRenderDrawColor(renderer, HEXCOLOR(BACKGROUND_COLOR));
        SDL_RenderClear(renderer);

        // TODOO: automatic layouting of the widgets based on the window size

        slider(renderer, SLIDER_FREQ, 100.0f, 100.0f, 500.0f, &gen.period, 10.0f, 1000.0f);
        slider(renderer, SLIDER_VOLUME, 100.0f, 200.0f, 500.0f, &gen.volume, 0.0f, 1.0f);
        slider(renderer, SLIDER_FILTER, 100.0f, 300.0f, 500.0f, &gen.filter, 0.0f, 100.0f);
        slider(renderer, SLIDER_SHAPE, 100.0f, 400.0f, 500.0f, &gen.shape, 0.0f, 1.0f);

        SDL_RenderPresent(renderer);
    }

    SDL_Quit();

    return 0;
}
