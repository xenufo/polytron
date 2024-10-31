#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <stdbool.h>
#include <math.h>

#include <SDL.h>

#define SAMPLE_RATE 512000
#define NUM_SAMPLES 4096
#define TARGET_FPS 120
#define BACKGROUND_COLOR 0x121212FF
#define EPSILON 0.000000001

#define DARK_GREY     0x282828FF
#define GREY          0x665f41FF
#define LIGHT_GREY    0xA89984FF
#define WHITE         0xBDB081FF

#define RED           0xCC331DFF
#define GREEN         0x7B8234FF
#define YELLOW        0xD7993CFF
#define BLUE          0x458571FF
#define MAGENTA       0xB15F5DFF
#define CYAN          0x7C9D6AFF

#define LIGHT_RED     0xDC580EFF
#define LIGHT_GREEN   0xB8BB26FF
#define LIGHT_YELLOW  0xFABD2FFF
#define LIGHT_BLUE    0x83A583FF
#define LIGHT_MAGENTA 0xD3869BFF
#define LIGHT_CYAN    0x8EC07CFF

static inline double lerpf(double a, double b, double t) {
    return (b - a) * t + a;
}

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
    REATTACKING,
} EnvelopeState;

typedef struct {
    EnvelopeState state;
    double attack_time;
    double final_amp_from_prev_state;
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
    Envelope mod_env;
    double modenv_filter_influence;
    double modenv_shape_influence;
    double lfo_vol_influence;
    double lfo_pitch_influence;
    int bg_color;
    double lfo_rate;
    double mix_noise;
    double mix_sine;
    double rc;
    double dt;

    // These fields are "private" and should be simply zero initialized and left alone
    int initialized;       // indicates whether the generator was already initialized
    Uint64 t_osc;         
    Uint64 t_lfo;        
    Sint16 *prev_sample;
    Sint16 *curr_sample;
    double *mod_envelope;
    double *lfo;
    bool do_print;
} Gen;


void store_amp(Envelope *env) {
    env->final_amp_from_prev_state = env->amplitude;
}

void re_attack(Gen *gen) {
    store_amp(&gen->env);
    store_amp(&gen->mod_env);
    gen->env.state = ATTACK;
    gen->env.position = 0;
    gen->mod_env.state = ATTACK;
    gen->mod_env.position = 0;
}

float do_envelope(Gen *gen, int mod_env) {
    int keys_pressed = gen->keys_pressed;
    Envelope *env;
    if (mod_env) 
        env = &gen->mod_env;
    else 
        env = &gen->env;
    size_t attack_samples = env->attack_time * SAMPLE_RATE / 1000.0;
    size_t decay_samples = env->decay_time * SAMPLE_RATE / 1000.0;
    size_t release_samples = env->release_time * SAMPLE_RATE / 1000.0;
    // printf("%d: %f\n", env->state, env->amplitude);

    switch (env->state) {
        case REATTACKING:
            // gen->bg_color = 0x999999FF;
            env->amplitude = env->final_amp_from_prev_state * (1-env->position/1000);
            env->position++;
            if (env->amplitude <= 0 + EPSILON) {
                env->position = 0;
                env->state = ATTACK;
                store_amp(env);
            }
            break;
        case ATTACK:
            // gen->bg_color = 0x990000FF;
            env->amplitude = lerpf(env->final_amp_from_prev_state, 1.0f, (float)env->position/attack_samples);
            env->position++;
            if (env->amplitude == 1) {
                env->position = 0;
                env->state = DECAY;
                store_amp(env);
            }
            if (!keys_pressed) {
                env->state = RELEASE;
                store_amp(env);
                env->position = 0;
            }
            break;

        case DECAY:
            // gen->bg_color = 0x997700FF;
            env->amplitude = lerpf(1.0f, env->sustain_level, (float)env->position/decay_samples);
            env->position++;
            if (env->amplitude <= env->sustain_level) {
                env->state = SUSTAIN;
                store_amp(env);
            }
            if (!keys_pressed) {
                env->state = RELEASE;
                store_amp(env);
                env->position = 0;
            }
            break;

        case SUSTAIN:
            // gen->bg_color = 0x007799FF;
            if (!keys_pressed) {
                env->state = RELEASE;
                store_amp(env);
                env->position = 0;
            }
            break;

        case RELEASE:
            // gen->bg_color = 0x227777FF;
            env->amplitude = lerpf(env->final_amp_from_prev_state, 0.0f, (float)env->position/release_samples);
            if (fabs(env->amplitude) > 1) {
                env->amplitude = 0;
            }
            env->position++;
            if (env->amplitude == 0) {
                env->state = IDLE;
                store_amp(env);
            }
            if (keys_pressed) {
                env->state = ATTACK;
                store_amp(env);
                env->position = 0;
            }
            break;

        case IDLE:
            // gen->bg_color = BACKGROUND_COLOR;
            env->amplitude = 0.0f;
            if (keys_pressed) { // Key press moves to attack phase
                env->state = ATTACK;
                store_amp(env);
                env->position = 0;
            }
            break;
    }
    return env->amplitude;
}


static inline double clampf(double v, double lo, double hi) {
    if (v < lo) v = lo;
    if (v > hi) v = hi;
    return v;
}


static inline double ilerpf(double a, double b, double v) {
    return (v - a) / (b - a);
}

void high_pass(Gen *gen, Sint16 *stream, size_t stream_len) {
    Sint16 *filtered = malloc(stream_len*sizeof(filtered));
    double a = gen->rc / (gen->rc + gen->dt);
    filtered[0] = stream[0];
    for (int i = 1; i < stream_len; i++)
        filtered[i] = a*filtered[i-1] + a*(stream[i]-stream[i-1]);
    for (int i = 0; i < stream_len; i++)
        stream[i] = filtered[i];
    free(filtered);
}

void filter(Gen *gen, Sint16 *stream, size_t stream_len) {
    Sint16 *filtered = malloc(stream_len*sizeof(filtered));
    int K = gen->filter;
    // Step 1: Concatenate the previous chunk with the current chunk
    int buffer_size = stream_len;  // Size of carry-over from the previous chunk
    for (int i = 0; i < stream_len; i++) {
        int window_size = K - K * gen->modenv_filter_influence * do_envelope(gen, 1); 
        if (window_size <= 0) {
            filtered[i] = stream[i];
            continue;
        }
        int start_index = i - window_size + 1;
        int sum = 0;
        int count = 0;

        // Step 2: Handle overlap from previous chunk
        for (int j = start_index; j < 0 && j + buffer_size >= 0; j++) {
            sum += gen->prev_sample[buffer_size + j];  // Add from the buffer of the previous chunk
            count++;
        }

        // Step 3: Process current chunk normally
        for (int j = (start_index >= 0 ? start_index : 0); j <= i; j++) {
            sum += stream[j];  // Accumulate using long long
            count++;
        }

        filtered[i] = (double)sum / count;  // Calculate the average as a double
    }
    for (int i = 0; i < stream_len; i++)
        stream[i] = filtered[i];
    free(filtered);
}

static void get_sample(Gen *gen, Sint16 *sample, size_t stream_len) {
    double r;
    double k = 1;
    for (size_t i=0; i < stream_len; i++) {
        // r = 1.0f/(1.0f/gen->period + logf(1+expf(gen->lfo_pitch_influence)*2*(gen->lfo[i]-0.5f)));
        r = gen->period * powf(2, -k *powf(gen->lfo_pitch_influence,2)*(gen->lfo[i]-0.5f));
        // saw wave
        Sint16 saw = 200 * -1/r * ((double)gen->t_osc - r);
        // // square wave
        Sint16 square = 200 * ((double)gen->t_osc < r/2);
        // sine wave
        Sint16 sine = 100 * (sin(6.28/r * gen->t_osc)+1);
        // noise
        Sint16 noise = rand() % 400;

        double shape = gen->shape + (1.0f-gen->shape) * gen->modenv_shape_influence * gen->mod_envelope[i];
        Sint16 wave = lerpf(saw, square, shape);
        wave = lerpf(wave, sine, gen->mix_sine);
        sample[i] = lerpf(wave, noise, gen->mix_noise);
        gen->t_osc++;
        if (gen->t_osc > r) {
            gen->t_osc = 0;
        }
    }
}

static void get_lfo(Gen *gen, size_t stream_len) {
    int r = expf(-9*gen->lfo_rate) * 50 * (1 + SAMPLE_RATE * (1.0-gen->lfo_rate));
    for (size_t i=0; i < stream_len; i++) {
        // triangle wave
        double val;
        if (gen->t_lfo <= r/2.0f) {
            val = 2.0f/r * gen->t_lfo;
        }
        else
            val = 2.0f - 2.0f/(double)r * gen->t_lfo;
        gen->lfo[i] = val;
        // printf("%f\n", val);
        gen->t_lfo++;
        if (gen->t_lfo >= r) {
            gen->t_lfo = 0;
        }
    }
}

static void print_sample(Sint16 *sample, size_t stream_len) {
    for (size_t i = 0; i < stream_len; i++)
        printf("%d ", sample[i]);
}

static void saw_wave(Gen *gen, Sint16 *stream, size_t stream_len) {
    if (!gen->initialized) {
        gen->prev_sample = malloc(stream_len * (sizeof *stream));
        for (size_t i = 0; i < stream_len; i++) {
            gen->prev_sample[i] = 0;
        }
        gen->curr_sample = malloc(stream_len * (sizeof *stream));
        gen->mod_envelope = malloc(stream_len * (sizeof (double)));
        gen->lfo = malloc(stream_len * (sizeof (double)));
        gen->initialized = 1;
    }
    // compute mod envelope
    for (size_t i = 0; i < stream_len; i++) {
        gen->mod_envelope[i] = do_envelope(gen, 1);
    }
    get_lfo(gen, stream_len);
    get_sample(gen, gen->curr_sample, stream_len);

    for (size_t i = 0; i < stream_len; i++) {
        stream[i] = gen->curr_sample[i];
    }
    filter(gen, stream, stream_len);
    // high_pass(gen, stream, stream_len);

    for (size_t i = 0; i < stream_len; i++) 
        stream[i] *= do_envelope(gen, 0);
    for (size_t i = 0; i < stream_len; i++)
        stream[i] *= (1.0f - gen->lfo[i] * gen->lfo_vol_influence);
    if (gen->do_print)
        print_sample(stream, stream_len);
    for (size_t i = 0; i < stream_len; i++)
        stream[i] *= gen->volume;

    for (size_t i = 0; i < stream_len; i++) {
        gen->prev_sample[i] = gen->curr_sample[i];
    }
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


static int active_id = -1;

#define SLIDER_THICCNESS 5.0f
#define SLIDER_COLOR DARK_GREY
#define SLIDER_GRIP_SIZE 10.0f
#define SLIDER_GRIP_COLOR 0xFF7700FF

static void slider(SDL_Renderer *renderer, int id,
                   double pos_x, double pos_y, double len,
                   double *value, double min, double max, int color)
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

        SDL_SetRenderDrawColor(renderer, HEXCOLOR(color));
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
    SLIDER_RC,
    SLIDER_DT,
    SLIDER_SHAPE,
    SLIDER_MIX_SINE,
    SLIDER_ATTACK,
    SLIDER_DECAY,
    SLIDER_SUSTAIN,
    SLIDER_RELEASE,
    SLIDER_LFORATE,
    SLIDER_LFO_VOL_INFLUENCE,
    SLIDER_LFO_PITCH_INFLUENCE,
    SLIDER_MIX_NOISE,
    SLIDER_MODENV_FILTER_INFLUENCE,
    SLIDER_MODENV_SHAPE_INFLUENCE,
    SLIDER_MODATTACK,
    SLIDER_MODDECAY,
    SLIDER_MODSUSTAIN,
    SLIDER_MODRELEASE,
} Slider;

int main(int argc, char **argv) {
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
    Envelope mod_env;
    init_envelope(&env, 100, 10, 0.7, 10);
    init_envelope(&mod_env, 100, 0.5, 0.7, 0.9);
    KeyStack key_stack;
    init_key_stack(&key_stack);


    Gen gen = {
        .period = 400.0f,
        .volume = 10.0f,
        .filter = 0.0f,
        .shape = 0.0f,
        .env = env,
        .mod_env = mod_env,
        .bg_color = BACKGROUND_COLOR,
        .t_osc = 0,
        .t_lfo = 0,
        .do_print = argc>1,
    };

    SDL_AudioSpec desired = {
        .freq = SAMPLE_RATE,
        .samples = NUM_SAMPLES,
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
                                re_attack(&gen);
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
                                re_attack(&gen);
                            }
                        }
                    }
                    break;
                case SDL_QUIT:
                    quit = true;
                    break;

            }
        }

        SDL_SetRenderDrawColor(renderer, HEXCOLOR(gen.bg_color));
        SDL_RenderClear(renderer);

        // TODOO: automatic layouting of the widgets based on the window size

        // slider(renderer, SLIDER_FREQ, 100.0f, 100.0f, 500.0f, &gen.period, 10.0f, 1000.0f);
        slider(renderer, SLIDER_VOLUME, 100.0f, 100.0f, 500.0f, &gen.volume, 1.0f, 50.0f, LIGHT_RED);
        slider(renderer, SLIDER_FILTER, 100.0f, 300.0f, 500.0f, &gen.filter, 0.0f, 200.0f, LIGHT_GREEN);
        // slider(renderer, SLIDER_RC, 100.0f, 250.0f, 500.0f, &gen.rc, 0.0f, 100.0f, RED);
        // slider(renderer, SLIDER_DT, 100.0f, 300.0f, 500.0f, &gen.dt, 0.0f, 10.0f, YELLOW);
        slider(renderer, SLIDER_SHAPE, 100.0f, 400.0f, 500.0f, &gen.shape, 0.0f, 1.0f, BLUE);
        slider(renderer, SLIDER_MIX_SINE, 100.0f, 350.0f, 500.0f, &gen.mix_sine, 0.0f, 1.0f, LIGHT_BLUE);

        slider(renderer, SLIDER_ATTACK, 100.0f, 500.0f, 500.0f, &gen.env.attack_time, 10.0f, 1000.0f, YELLOW);
        slider(renderer, SLIDER_DECAY, 100.0f, 550.0f, 500.0f, &gen.env.decay_time, 10.0f, 10000.0f, MAGENTA);
        slider(renderer, SLIDER_SUSTAIN, 100.0f, 600.0f, 500.0f, &gen.env.sustain_level, 0.0f, 1.0f, GREEN);
        slider(renderer, SLIDER_RELEASE, 100.0f, 650.0f, 500.0f, &gen.env.release_time, 10.0f, 10000.0f, LIGHT_BLUE);

        slider(renderer, SLIDER_LFO_VOL_INFLUENCE, 700.0f, 050.0f, 500.0f, &gen.lfo_vol_influence, 0.0f, 1.0f, RED);
        slider(renderer, SLIDER_LFO_PITCH_INFLUENCE, 700.0f, 100.0f, 500.0f, &gen.lfo_pitch_influence, 0.0f, 1.0f, LIGHT_MAGENTA);
        slider(renderer, SLIDER_LFORATE, 700.0f, 150.0f, 500.0f, &gen.lfo_rate, 0.0f, 1.0f, LIGHT_CYAN);

        slider(renderer, SLIDER_MIX_NOISE, 700.0f, 200.0f, 500.0f, &gen.mix_noise, 0.0f, 1.0f, WHITE);

        slider(renderer, SLIDER_MODENV_FILTER_INFLUENCE, 700.0f, 300.0f, 500.0f, &gen.modenv_filter_influence, 0.0f, 1.0f, GREEN);
        slider(renderer, SLIDER_MODENV_SHAPE_INFLUENCE, 700.0f, 400.0f, 500.0f, &gen.modenv_shape_influence, 0.0f, 1.0f, LIGHT_BLUE);

        slider(renderer, SLIDER_MODATTACK, 700.0f, 500.0f, 500.0f, &gen.mod_env.attack_time, 10.0f, 1000.0f, YELLOW);
        slider(renderer, SLIDER_MODDECAY, 700.0f, 550.0f, 500.0f, &gen.mod_env.decay_time, 10.0f, 10000.0f, MAGENTA);
        slider(renderer, SLIDER_MODSUSTAIN, 700.0f, 600.0f, 500.0f, &gen.mod_env.sustain_level, 0.0f, 1.0f, GREEN);
        slider(renderer, SLIDER_MODRELEASE, 700.0f, 650.0f, 500.0f, &gen.mod_env.release_time, 10.0f, 10000.0f, LIGHT_BLUE);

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
