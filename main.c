#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <stdbool.h>
#include <math.h>

#include <SDL.h>

#define SAMPLE_RATE 32000
#define TARGET_FPS 120

double freq_to_period(double f) {
    return SAMPLE_RATE / f;
}
double note_and_octave_to_freq(double base_freq, int octave) {
    double freq = base_freq;
    if (octave > 0) {
        for (int i = 0; i < octave; i++) {
            freq *= 2;
        }
    } else {
        for (int i = 0; i < -octave; i++) {
            freq /= 2;
        }
    }
    return freq;
}

typedef struct {
    int key_id;
    int note_idx;
} KeyNote;

const KeyNote NOTE_FROM_KEY[] = {
    {SDLK_a, 0},
    {SDLK_w, 1},
    {SDLK_s, 2},
    {SDLK_e, 3},
    {SDLK_d, 4},
    {SDLK_f, 5},
    {SDLK_t, 6},
    {SDLK_g, 7},
    {SDLK_y, 8},
    {SDLK_h, 9},
    {SDLK_u, 10},
    {SDLK_j, 11},
    {SDLK_k, 12},
    {SDLK_o, 13},
    {SDLK_l, 14},
    {SDLK_p, 15},
    {SDLK_SEMICOLON, 16},
    {SDLK_QUOTE, 17},
};

const double NOTES[18] = {
    261.63, 277.18, 293.66, 311.13, 329.63, 349.23, 369.99, 392, 415.3, 
    440, 466.16, 493.88, 523.25, 554.37, 587.33, 622.25, 659.26, 698.46,
};

#define MAX_HELD_KEYS 10  // Define a reasonable limit for held keys

typedef struct {
    int held_keys[MAX_HELD_KEYS];
    int top;
} KeyStack;

void init_key_stack(KeyStack *stack) {
    stack->top = -1;  // Initialize with an empty stack
}

void push_key(KeyStack *stack, int key_id) {
    if (stack->top < MAX_HELD_KEYS - 1) {
        stack->held_keys[++stack->top] = key_id;  // Push key to the top of the stack
    }
}

void pop_key(KeyStack *stack, int key_id) {
    // Search for the key in the stack
    int i;
    for (i = 0; i <= stack->top; i++) {
        if (stack->held_keys[i] == key_id) {
            break;
        }
    }

    if (i <= stack->top) {
        // Shift all keys above the popped one down
        for (int j = i; j < stack->top; j++) {
            stack->held_keys[j] = stack->held_keys[j + 1];
        }
        stack->top--;  // Reduce the stack size
    }
}

int current_key(KeyStack *stack) {
    if (stack->top >= 0) {
        return stack->held_keys[stack->top];  // Return the key at the top of the stack
    }
    return -1;  // Return -1 if the stack is empty (no key is being held)
}

int is_empty(KeyStack *stack) {
    return stack->top == -1;
}

typedef enum {
    ATTACK,
    DECAY,
    SUSTAIN,
    RELEASE,
    IDLE,
} EnvelopeState;

typedef struct {
    EnvelopeState state;
    double attack_time;
    double decay_time;
    double sustain_level;
    double release_time;
    double amplitude;    // Current envelope value
    size_t position;    // Current position in the envelope
} Envelope;

void init_envelope(Envelope *env, float attack, float decay, float sustain, float release) {
    env->attack_time = attack;
    env->decay_time = decay;
    env->sustain_level = sustain;
    env->release_time = release;
    env->state = IDLE;
    env->position = 0;
    env->amplitude = 0.0f;
}

float do_envelope(Envelope *env, int keys_pressed) {
    size_t attack_samples = env->attack_time * SAMPLE_RATE / 1000.0;
    size_t decay_samples = env->decay_time * SAMPLE_RATE / 1000.0;
    size_t release_samples = env->release_time * SAMPLE_RATE / 1000.0;
    switch (env->state) {
        case ATTACK:
            env->amplitude = (float)env->position / attack_samples;
            env->position++;
            if (env->position >= attack_samples) {
                env->position = 0;
                env->state = DECAY;
            }
            if (!keys_pressed) { // Key release moves to release phase
                env->state = RELEASE;
                env->position = 0;
            }
            break;

        case DECAY:
            env->amplitude = 1.0f - ((1.0f - env->sustain_level) * (float)env->position / decay_samples);
            env->position++;
            if (env->position >= decay_samples) {
                env->state = SUSTAIN;
            }
            if (!keys_pressed) { // Key release moves to release phase
                env->state = RELEASE;
                env->position = 0;
            }
            break;

        case SUSTAIN:
            env->amplitude = env->sustain_level;
            if (!keys_pressed) { // Key release moves to release phase
                env->state = RELEASE;
                env->position = 0;
            }
            break;

        case RELEASE:
            env->amplitude = env->sustain_level * (1.0f - (float)env->position / release_samples);
            env->position++;
            if (env->position >= release_samples) {
                env->state = IDLE;
                env->amplitude = 0.0f;
            }
            if (keys_pressed) { // Key press moves to attack phase
                env->state = ATTACK;
                env->position = 0;
            }
            break;

        case IDLE:
            env->amplitude = 0.0f;
            if (keys_pressed) { // Key press moves to attack phase
                env->state = ATTACK;
                env->position = 0;
            }
            break;
    }
    return env->amplitude;
}

typedef struct {
    // These are "public" user customizable fields.
    // TODOOO: period should be probably in hertz
    double period;           // the duration of the period (in samples)
    double volume;           // the volume of the samples (between 0.0 and 1.0)
    double filter;
    int octave;
    int note;
    int keys_pressed;
    double shape;
    Envelope env;

    // These fields are "private" and should be simply zero initialized and left alone
    int initialized;       // indicates whether the generator was already initialized
    Sint16 current;         // the current value of the generate sample (between SDL_MIN_SINT16 and SDL_MAX_SINT16)
    Sint16 *prev_sample;
    Sint16 *curr_sample;
} Gen;

static inline double clampf(double v, double lo, double hi) {
    if (v < lo) v = lo;
    if (v > hi) v = hi;
    return v;
}

static inline double lerpf(double a, double b, double t) {
    return (b - a) * t + a;
}

static inline double ilerpf(double a, double b, double v) {
    return (v - a) / (b - a);
}

void filter(Gen *gen, Sint16 *stream, size_t stream_len) {
    size_t K = gen->filter;
    if (!K) {
        for (size_t i = 0; i < stream_len; i++) {
            stream[i] = gen->curr_sample[i] * gen->volume;
        }
        return;
    }

    Sint16 *b = malloc((stream_len + K - 1) * sizeof(*stream));  // Buffer to hold raw data
    Sint16 *avg = malloc(stream_len * sizeof(*stream));          // Buffer to hold filtered data
    
    // Copy last K-1 samples from prev_sample into b
    for (size_t i = 0; i < K-1; i++) {
        b[i] = gen->prev_sample[stream_len - (K-1) + i];
    }

    // Copy current samples into b after the previous samples
    for (size_t i = K-1; i < stream_len + K - 1; i++) {
        b[i] = gen->curr_sample[i - (K-1)];
    }

    // Compute initial sum of the first K elements
    Sint16 sum = 0;
    for (size_t i = 0; i < K; i++) {
        sum += b[i];
    }
    
    // Calculate the first average and populate avg
    avg[0] = sum / K;

    // Compute the moving average for the remaining elements
    for (size_t i = 1; i < stream_len; i++) {
        sum -= b[i - 1];         // Remove the oldest sample
        sum += b[i + K - 1];     // Add the new sample
        avg[i] = sum / K;        // Calculate the moving average
    }

    // Copy the filtered result into the output stream
    for (size_t i = 0; i < stream_len; i++) {
        stream[i] = avg[i] * gen->volume;
    }

    // Free allocated memory
    free(b);
    free(avg);
}


static void get_sample(Gen *gen, Sint16 *sample, size_t stream_len) {
    int r = gen->period;
    for (size_t i=0; i < stream_len; i++) {
        // saw wave
        Sint16 a = 200 * (1 - (gen->current % r) / gen->period);
        // square wave
        Sint16 b = 200 * ((1 - (gen->current % r) / gen->period) > 0.5);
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
        for (size_t i = 0; i < stream_len; i++) {
            gen->prev_sample[i] = 0;
        }
        gen->curr_sample = malloc(stream_len * (sizeof *stream));
        gen->initialized = 1;
    }
    get_sample(gen, gen->curr_sample, stream_len);
    filter(gen, (Sint16*) stream, stream_len);
    // apply envelope
    for (size_t i = 0; i < stream_len; i++) {
        float env_amp = do_envelope(&gen->env, gen->keys_pressed);
        stream[i] *= env_amp;
    }
    for (size_t i = 0; i < stream_len; i++) {
        gen->prev_sample[i] = gen->curr_sample[i];
    }
    // print_sample(stream, stream_len);
}

static void saw_wave_callback(void *userdata, Uint8 *stream, int len)
{
    assert(len % 2 == 0);
    saw_wave(userdata, (Sint16*)stream, len / 2);
}

void play_note(Gen *gen) {
    double freq = 440.0 * pow(2.0, gen->octave + (gen->note-9)/12.0);
    // gen->period = freq_to_period(note_and_octave_to_freq(NOTES[gen->note], gen->octave));
    gen->period = freq_to_period(freq);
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
                   double pos_x, double pos_y, double len,
                   double *value, double min, double max)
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
        double grip_value = ilerpf(min, max, *value) * len;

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
        Sint16 buttons = SDL_GetMouseState(&x, &y);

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
                    double grip_min = pos_x - SLIDER_GRIP_SIZE;
                    double grip_max = grip_min + len;
                    double xf = clampf(x - SLIDER_GRIP_SIZE, grip_min, grip_max);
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
    SLIDER_ATTACK,
    SLIDER_DECAY,
    SLIDER_SUSTAIN,
    SLIDER_RELEASE,
} Slider;

#define WAVE_PREVIEW_SAMPLES 100

int main(void) {
    if (SDL_Init(SDL_INIT_AUDIO | SDL_INIT_VIDEO) < 0) {
        fprintf(stderr, "ERROR: could not initialize SDL: %s\n", SDL_GetError());
        exit(1);
    }

    SDL_Window *window = SDL_CreateWindow("monotron", 0, 0, 800, 600, SDL_WINDOW_RESIZABLE);
    if (window == NULL) {
        fprintf(stderr, "ERROR: could not create a window: %s\n", SDL_GetError());
        exit(1);
    }

    SDL_Renderer *renderer = SDL_CreateRenderer(window, -1, SDL_RENDERER_ACCELERATED);
    if (renderer == NULL) {
        fprintf(stderr, "ERROR: could not create a renderer: %s\n", SDL_GetError());
        exit(1);
    }
    
    Envelope env;
    init_envelope(&env, 100, 200, 0.7, 300);
    KeyStack key_stack;
    init_key_stack(&key_stack);

    Gen gen = {
        .period = 400.0f,
        .volume = 10.0f,
        .filter = 0.0f,
        .shape = 0.0f,
        .env = env,
    };

    SDL_AudioSpec desired = {
        .freq = SAMPLE_RATE,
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

    Uint32 start_time = SDL_GetTicks();

    bool quit = false;
    while (!quit) {
        SDL_Event event;
        while (SDL_PollEvent(&event)) {
            // printf("%d\n", gen.keys_pressed);
            // printf("%f\n", env.attack_time);
            int k = event.key.keysym.sym;
            switch(event.type) {
                case SDL_KEYDOWN:
                    // printf("%d\n", k);
                    for (int i = 0; i < sizeof(NOTE_FROM_KEY)/sizeof(KeyNote); i++) {
                        if (NOTE_FROM_KEY[i].key_id == k) {
                            int note = NOTE_FROM_KEY[i].note_idx;
                            if (current_key(&key_stack) != note) {
                                push_key(&key_stack, note);
                                gen.keys_pressed = 1;
                                gen.env.state = ATTACK;
                            }
                        }
                    }
                    switch(k) {
                        case SDLK_z:
                            gen.octave = gen.octave - 1;
                            break;
                        case SDLK_x:
                            gen.octave = gen.octave + 1;
                            break;
                    }
                    gen.note = current_key(&key_stack);
                    play_note(&gen);
                    break;
                case SDL_KEYUP:
                    for (int i = 0; i < sizeof(NOTE_FROM_KEY)/sizeof(KeyNote); i++) {
                        if (NOTE_FROM_KEY[i].key_id == k) {
                            int note = NOTE_FROM_KEY[i].note_idx;
                            pop_key(&key_stack, note);
                            if (is_empty(&key_stack)) {
                                gen.keys_pressed = 0;
                            } else {
                                gen.note = current_key(&key_stack);
                                play_note(&gen);
                                gen.env.state = ATTACK;
                            }
                        }
                    }
                    break;
                case SDL_QUIT:
                    quit = true;
                    break;

            }
        }

        SDL_SetRenderDrawColor(renderer, HEXCOLOR(BACKGROUND_COLOR));
        SDL_RenderClear(renderer);

        // TODOO: automatic layouting of the widgets based on the window size

        slider(renderer, SLIDER_FREQ, 100.0f, 100.0f, 500.0f, &gen.period, 10.0f, 1000.0f);
        slider(renderer, SLIDER_VOLUME, 100.0f, 200.0f, 500.0f, &gen.volume, 1.0f, 30.0f);
        slider(renderer, SLIDER_FILTER, 100.0f, 300.0f, 500.0f, &gen.filter, 0.0f, 100.0f);
        slider(renderer, SLIDER_SHAPE, 100.0f, 400.0f, 500.0f, &gen.shape, 0.0f, 1.0f);
        slider(renderer, SLIDER_ATTACK, 100.0f, 500.0f, 500.0f, &gen.env.attack_time, 0.0f, 1000.0f);
        slider(renderer, SLIDER_DECAY, 100.0f, 600.0f, 500.0f, &gen.env.decay_time, 0.0f, 10000.0f);
        slider(renderer, SLIDER_SUSTAIN, 100.0f, 700.0f, 500.0f, &gen.env.sustain_level, 0.0f, 1.0f);
        slider(renderer, SLIDER_RELEASE, 100.0f, 800.0f, 500.0f, &gen.env.release_time, 0.0f, 10000.0f);

        SDL_RenderPresent(renderer);
        while (1) {
            if (SDL_GetTicks() - start_time >= 1000/TARGET_FPS) {
                start_time = SDL_GetTicks();
                break;
            }
        }
    }

    SDL_Quit();

    return 0;
}
