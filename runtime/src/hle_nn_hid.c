#include "hle.h"
#include <SDL.h>
#include <pthread.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

extern void crystal_request_screenshot(void);

typedef struct {
    int64_t sampling_number;
    uint64_t buttons;
    int32_t stick_lx;
    int32_t stick_ly;
    int32_t stick_rx;
    int32_t stick_ry;
    uint32_t attributes;
    uint32_t _pad;
} NnNpadState;

typedef struct {
    int64_t sampling_number;
    uint64_t modifiers;
    uint64_t keys[4];
} NnKeyboardState;

typedef struct {
    int64_t sampling_number;
    int32_t x;
    int32_t y;
    int32_t delta_x;
    int32_t delta_y;
    int32_t wheel_delta_x;
    int32_t wheel_delta_y;
    uint32_t buttons;
    uint32_t attributes;
} NnMouseState;

static pthread_mutex_t g_hid_mu = PTHREAD_MUTEX_INITIALIZER;
static SDL_GameController *g_pad = NULL;
static int64_t g_sample_num = 1;
static uint64_t g_last_poll_ns = 0;
static NnNpadState g_npad_state = {0};

static uint64_t now_ns(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
}

static void open_first_controller(void) {
    if (g_pad && SDL_GameControllerGetAttached(g_pad)) return;
    if (g_pad) {
        SDL_GameControllerClose(g_pad);
        g_pad = NULL;
    }
    int n = SDL_NumJoysticks();
    for (int i = 0; i < n; i++) {
        if (SDL_IsGameController(i)) {
            g_pad = SDL_GameControllerOpen(i);
            if (g_pad) {
                LOG("[hid] GameController opened: %s\n", SDL_GameControllerName(g_pad));
                break;
            }
        }
    }
}

static int32_t clamp_axis(int32_t v) {
    if (v > 32767) return 32767;
    if (v < -32767) return -32767;
    if (v > -4000 && v < 4000) return 0;
    return v;
}

extern void hle_vi_toggle_fullscreen(void);
extern bool crystal_menu_is_open(void);
extern void crystal_menu_toggle(void);
extern int crystal_menu_turbo_pad_bind(void);
extern int crystal_menu_auto_turbo_pad_bind(void);
extern int crystal_menu_pad_bind(void);
extern int crystal_menu_screenshot_pad_bind(void);
extern void crystal_menu_set_turbo_held(bool held);
extern void crystal_menu_toggle_turbo(void);
extern void crystal_menu_toggle_auto_turbo(void);
extern void crystal_menu_close(void);
extern void crystal_menu_push_event(const void *sdl_event);

/* ---------------------------------------------------------------------------
 * Configurable Keyboard / Controller Button Mapping (Switch Pro layout)
 * --------------------------------------------------------------------------- */
#define CRYSTAL_BIND_COUNT 16
#define CRYSTAL_PAD_LT 100
#define CRYSTAL_PAD_RT 101
#define CRYSTAL_PAD_UNBOUND -1
#define CRYSTAL_PAD_AUTO -2

static const char *const kBindNames[CRYSTAL_BIND_COUNT] = {
    "A (Confirm)",
    "B (Cancel)",
    "X (Menu)",
    "Y",
    "L3 (Left Stick)",
    "R3 (Right Stick)",
    "L",
    "R",
    "ZL",
    "ZR",
    "Plus (+)",
    "Minus (-)",
    "D-Pad Left",
    "D-Pad Up",
    "D-Pad Right",
    "D-Pad Down",
};

static const int kDefaultKeyBinds[CRYSTAL_BIND_COUNT] = {
    SDL_SCANCODE_Z,         /* 0: A (also Return/Space) */
    SDL_SCANCODE_X,         /* 1: B (also Backspace/Esc) */
    SDL_SCANCODE_C,         /* 2: X */
    SDL_SCANCODE_V,         /* 3: Y */
    0,                      /* 4: L3 */
    0,                      /* 5: R3 */
    SDL_SCANCODE_Q,         /* 6: L */
    SDL_SCANCODE_E,         /* 7: R */
    SDL_SCANCODE_1,         /* 8: ZL */
    SDL_SCANCODE_3,         /* 9: ZR */
    SDL_SCANCODE_TAB,       /* 10: Plus */
    SDL_SCANCODE_M,         /* 11: Minus */
    SDL_SCANCODE_LEFT,      /* 12: D-Left */
    SDL_SCANCODE_UP,        /* 13: D-Up */
    SDL_SCANCODE_RIGHT,     /* 14: D-Right */
    SDL_SCANCODE_DOWN,      /* 15: D-Down */
};

static const int kDefaultPadBinds[CRYSTAL_BIND_COUNT] = {
    CRYSTAL_PAD_AUTO, /* 0: A (Nintendo=A, other=B) */
    CRYSTAL_PAD_AUTO, /* 1: B (Nintendo=B, other=A) */
    CRYSTAL_PAD_AUTO, /* 2: X (Nintendo=X, other=Y) */
    CRYSTAL_PAD_AUTO, /* 3: Y (Nintendo=Y, other=X) */
    SDL_CONTROLLER_BUTTON_LEFTSTICK,
    SDL_CONTROLLER_BUTTON_RIGHTSTICK,
    SDL_CONTROLLER_BUTTON_LEFTSHOULDER,
    SDL_CONTROLLER_BUTTON_RIGHTSHOULDER,
    CRYSTAL_PAD_LT,
    CRYSTAL_PAD_RT,
    SDL_CONTROLLER_BUTTON_START,
    SDL_CONTROLLER_BUTTON_BACK,
    SDL_CONTROLLER_BUTTON_DPAD_LEFT,
    SDL_CONTROLLER_BUTTON_DPAD_UP,
    SDL_CONTROLLER_BUTTON_DPAD_RIGHT,
    SDL_CONTROLLER_BUTTON_DPAD_DOWN,
};

static int g_key_binds[CRYSTAL_BIND_COUNT];
static int g_pad_binds[CRYSTAL_BIND_COUNT];
static bool g_binds_inited = false;

static void ensure_binds_init(void) {
    if (g_binds_inited) return;
    for (int i = 0; i < CRYSTAL_BIND_COUNT; i++) {
        g_key_binds[i] = kDefaultKeyBinds[i];
        g_pad_binds[i] = kDefaultPadBinds[i];
    }
    g_binds_inited = true;
}

const char *crystal_input_action_name(int idx) {
    if (idx < 0 || idx >= CRYSTAL_BIND_COUNT) return "";
    return kBindNames[idx];
}

int crystal_input_get_key(int idx) {
    ensure_binds_init();
    if (idx < 0 || idx >= CRYSTAL_BIND_COUNT) return 0;
    return g_key_binds[idx];
}

void crystal_input_set_key(int idx, int scancode) {
    ensure_binds_init();
    if (idx < 0 || idx >= CRYSTAL_BIND_COUNT) return;
    g_key_binds[idx] = (scancode >= 0 && scancode < SDL_NUM_SCANCODES) ? scancode : 0;
}

int crystal_input_get_pad(int idx) {
    ensure_binds_init();
    if (idx < 0 || idx >= CRYSTAL_BIND_COUNT) return CRYSTAL_PAD_UNBOUND;
    return g_pad_binds[idx];
}

void crystal_input_set_pad(int idx, int pad_code) {
    ensure_binds_init();
    if (idx < 0 || idx >= CRYSTAL_BIND_COUNT) return;
    if (pad_code == CRYSTAL_PAD_AUTO || pad_code == CRYSTAL_PAD_UNBOUND ||
        pad_code == CRYSTAL_PAD_LT || pad_code == CRYSTAL_PAD_RT ||
        (pad_code >= 0 && pad_code < SDL_CONTROLLER_BUTTON_MAX)) {
        g_pad_binds[idx] = pad_code;
    }
}

void crystal_input_reset_defaults(void) {
    g_binds_inited = false;
    ensure_binds_init();
}

const char *crystal_input_key_name(int scancode) {
    if (scancode <= 0 || scancode >= SDL_NUM_SCANCODES) return "Unbound";
    const char *n = SDL_GetScancodeName((SDL_Scancode)scancode);
    return (n && n[0]) ? n : "Key";
}

const char *crystal_input_pad_name(int pad_code) {
    if (pad_code == CRYSTAL_PAD_AUTO) return "Auto";
    if (pad_code == CRYSTAL_PAD_UNBOUND) return "Unbound";
    if (pad_code == CRYSTAL_PAD_LT) return "LT / ZL";
    if (pad_code == CRYSTAL_PAD_RT) return "RT / ZR";
    switch (pad_code) {
        case SDL_CONTROLLER_BUTTON_A: return "South (A/B)";
        case SDL_CONTROLLER_BUTTON_B: return "East (B/A)";
        case SDL_CONTROLLER_BUTTON_X: return "West (X/Y)";
        case SDL_CONTROLLER_BUTTON_Y: return "North (Y/X)";
        case SDL_CONTROLLER_BUTTON_BACK: return "Back / Minus";
        case SDL_CONTROLLER_BUTTON_GUIDE: return "Guide / Home";
        case SDL_CONTROLLER_BUTTON_START: return "Start / Plus";
        case SDL_CONTROLLER_BUTTON_LEFTSTICK: return "L3";
        case SDL_CONTROLLER_BUTTON_RIGHTSTICK: return "R3";
        case SDL_CONTROLLER_BUTTON_LEFTSHOULDER: return "LB / L";
        case SDL_CONTROLLER_BUTTON_RIGHTSHOULDER: return "RB / R";
        case SDL_CONTROLLER_BUTTON_DPAD_UP: return "D-Pad Up";
        case SDL_CONTROLLER_BUTTON_DPAD_DOWN: return "D-Pad Down";
        case SDL_CONTROLLER_BUTTON_DPAD_LEFT: return "D-Pad Left";
        case SDL_CONTROLLER_BUTTON_DPAD_RIGHT: return "D-Pad Right";
        default: return "Button";
    }
}

/* Returns: 0 = nothing yet, 1 = captured, -1 = cancelled (Escape). */
int crystal_input_poll_capture(bool want_pad, int *out_code) {
    int numkeys = 0;
    const Uint8 *ks = SDL_GetKeyboardState(&numkeys);
    if (ks && numkeys > SDL_SCANCODE_ESCAPE && ks[SDL_SCANCODE_ESCAPE]) {
        return -1;
    }
    if (!want_pad) {
        if (!ks) return 0;
        for (int sc = SDL_SCANCODE_A; sc < numkeys && sc < SDL_NUM_SCANCODES; sc++) {
            if (sc == SDL_SCANCODE_F1 || sc == SDL_SCANCODE_F2 || sc == SDL_SCANCODE_F3 ||
                sc == SDL_SCANCODE_F4 || sc == SDL_SCANCODE_F11 || sc == SDL_SCANCODE_ESCAPE ||
                sc == SDL_SCANCODE_LGUI || sc == SDL_SCANCODE_RGUI) {
                continue;
            }
            if (ks[sc]) {
                if (out_code) *out_code = sc;
                return 1;
            }
        }
        return 0;
    }
    if (g_pad && SDL_GameControllerGetAttached(g_pad)) {
        for (int b = 0; b < SDL_CONTROLLER_BUTTON_MAX; b++) {
            if (b == SDL_CONTROLLER_BUTTON_GUIDE) continue;
            if (SDL_GameControllerGetButton(g_pad, (SDL_GameControllerButton)b)) {
                if (out_code) *out_code = b;
                return 1;
            }
        }
        if (SDL_GameControllerGetAxis(g_pad, SDL_CONTROLLER_AXIS_TRIGGERLEFT) > 16000) {
            if (out_code) *out_code = CRYSTAL_PAD_LT;
            return 1;
        }
        if (SDL_GameControllerGetAxis(g_pad, SDL_CONTROLLER_AXIS_TRIGGERRIGHT) > 16000) {
            if (out_code) *out_code = CRYSTAL_PAD_RT;
            return 1;
        }
    }
    return 0;
}

static bool pad_code_down(SDL_GameController *pad, int code) {
    if (!pad || code == CRYSTAL_PAD_UNBOUND) return false;
    if (code == CRYSTAL_PAD_LT) return SDL_GameControllerGetAxis(pad, SDL_CONTROLLER_AXIS_TRIGGERLEFT) > 8000;
    if (code == CRYSTAL_PAD_RT) return SDL_GameControllerGetAxis(pad, SDL_CONTROLLER_AXIS_TRIGGERRIGHT) > 8000;
    if (code >= 0 && code < SDL_CONTROLLER_BUTTON_MAX) {
        return SDL_GameControllerGetButton(pad, (SDL_GameControllerButton)code) != 0;
    }
    return false;
}

static void request_clean_exit(const char *reason) {
    static int g_exiting = 0;
    if (__atomic_test_and_set(&g_exiting, __ATOMIC_SEQ_CST)) {
        return;
    }
    LOG("[crystal-engine] closing cleanly (%s)\n", reason);
    if (g_pad) {
        SDL_GameControllerClose(g_pad);
        g_pad = NULL;
    }
    fflush(NULL);
    _exit(0);
}

static void hid_poll_locked(void) {
    uint64_t t = now_ns();
    if (t - g_last_poll_ns < 4000000ull) return;
    g_last_poll_ns = t;

    if (!SDL_WasInit(SDL_INIT_GAMECONTROLLER)) {
        SDL_InitSubSystem(SDL_INIT_GAMECONTROLLER);
    }
    SDL_PumpEvents();

    SDL_Event ev;
    while (SDL_PeepEvents(&ev, 1, SDL_GETEVENT, SDL_FIRSTEVENT, SDL_LASTEVENT) > 0) {
        if (ev.type == SDL_QUIT) {
            request_clean_exit("SDL_QUIT");
        } else if (ev.type == SDL_WINDOWEVENT) {
            if (ev.window.event == SDL_WINDOWEVENT_CLOSE) {
                request_clean_exit("window close");
            } else if (crystal_menu_is_open()) {
                crystal_menu_push_event(&ev);
            }
        } else if (ev.type == SDL_CONTROLLERDEVICEADDED || ev.type == SDL_CONTROLLERDEVICEREMOVED) {
            open_first_controller();
        } else if (ev.type == SDL_KEYDOWN && !ev.key.repeat && ev.key.keysym.scancode == SDL_SCANCODE_F1) {
            crystal_menu_toggle();
        } else if (ev.type == SDL_KEYDOWN && !ev.key.repeat && ev.key.keysym.scancode == SDL_SCANCODE_F2) {
            crystal_menu_toggle_turbo();
        } else if (ev.type == SDL_KEYDOWN && !ev.key.repeat && ev.key.keysym.scancode == SDL_SCANCODE_F12) {
            crystal_request_screenshot();
        } else if (ev.type == SDL_KEYDOWN && !ev.key.repeat && ev.key.keysym.scancode == SDL_SCANCODE_ESCAPE &&
                   crystal_menu_is_open()) {
            crystal_menu_close();
        } else if (crystal_menu_is_open()) {
            crystal_menu_push_event(&ev);
        }
    }
    if (!g_pad) open_first_controller();

    {
        int nk_turbo = 0;
        const Uint8 *ks_turbo = SDL_GetKeyboardState(&nk_turbo);
        bool f3_held = (ks_turbo && nk_turbo > SDL_SCANCODE_F3 && ks_turbo[SDL_SCANCODE_F3]);
        crystal_menu_set_turbo_held(f3_held && !crystal_menu_is_open());
    }

    /* Controller menu hotkey, Turbo hotkey, and Screenshot hotkey are configurable in F1 */
    static int prev_pad_menu = 0;
    static int prev_pad_turbo = 0;
    static int prev_pad_auto_turbo = 0;
    static int prev_pad_shot = 0;
    int pad_menu = 0;
    int pad_turbo = 0;
    int pad_auto_turbo = 0;
    int pad_shot = 0;
    int menu_bind = crystal_menu_pad_bind();
    int turbo_bind = crystal_menu_turbo_pad_bind();
    int auto_turbo_bind = crystal_menu_auto_turbo_pad_bind();
    int shot_bind = crystal_menu_screenshot_pad_bind();
    if (g_pad && SDL_GameControllerGetAttached(g_pad)) {
        int back = SDL_GameControllerGetButton(g_pad, SDL_CONTROLLER_BUTTON_BACK);
        switch (menu_bind) {
            case 1: pad_menu = back && SDL_GameControllerGetButton(g_pad, SDL_CONTROLLER_BUTTON_START); break;
            case 2: pad_menu = SDL_GameControllerGetButton(g_pad, SDL_CONTROLLER_BUTTON_GUIDE); break;
            case 3: pad_menu = SDL_GameControllerGetButton(g_pad, SDL_CONTROLLER_BUTTON_LEFTSTICK) &&
                               SDL_GameControllerGetButton(g_pad, SDL_CONTROLLER_BUTTON_RIGHTSTICK); break;
            default: pad_menu = 0; break;
        }
        switch (turbo_bind) {
            case 1: pad_turbo = back && SDL_GameControllerGetButton(g_pad, SDL_CONTROLLER_BUTTON_RIGHTSHOULDER); break;
            case 2: pad_turbo = back && SDL_GameControllerGetButton(g_pad, SDL_CONTROLLER_BUTTON_LEFTSHOULDER); break;
            case 3: pad_turbo = SDL_GameControllerGetButton(g_pad, SDL_CONTROLLER_BUTTON_LEFTSTICK); break;
            case 4: pad_turbo = SDL_GameControllerGetButton(g_pad, SDL_CONTROLLER_BUTTON_RIGHTSTICK); break;
            default: pad_turbo = 0; break;
        }
        switch (auto_turbo_bind) {
            case 1: pad_auto_turbo = back && SDL_GameControllerGetButton(g_pad, SDL_CONTROLLER_BUTTON_RIGHTSHOULDER); break;
            case 2: pad_auto_turbo = back && SDL_GameControllerGetButton(g_pad, SDL_CONTROLLER_BUTTON_LEFTSHOULDER); break;
            case 3: pad_auto_turbo = SDL_GameControllerGetButton(g_pad, SDL_CONTROLLER_BUTTON_LEFTSTICK); break;
            case 4: pad_auto_turbo = SDL_GameControllerGetButton(g_pad, SDL_CONTROLLER_BUTTON_RIGHTSTICK); break;
            default: pad_auto_turbo = 0; break;
        }
        switch (shot_bind) {
            case 1: pad_shot = back && SDL_GameControllerGetButton(g_pad, SDL_CONTROLLER_BUTTON_Y); break;
            case 2: pad_shot = back && SDL_GameControllerGetButton(g_pad, SDL_CONTROLLER_BUTTON_X); break;
            case 3: pad_shot = back && SDL_GameControllerGetButton(g_pad, SDL_CONTROLLER_BUTTON_B); break;
            case 4: pad_shot = SDL_GameControllerGetButton(g_pad, SDL_CONTROLLER_BUTTON_RIGHTSTICK); break;
            default: pad_shot = 0; break;
        }
    }
    if (pad_menu && !prev_pad_menu) {
        crystal_menu_toggle();
    }
    if (pad_turbo && !prev_pad_turbo && !crystal_menu_is_open()) {
        crystal_menu_toggle_turbo();
    }
    if (pad_auto_turbo && !prev_pad_auto_turbo && !crystal_menu_is_open()) {
        crystal_menu_toggle_auto_turbo();
    }
    if (pad_shot && !prev_pad_shot) {
        crystal_request_screenshot();
    }
    prev_pad_menu = pad_menu;
    prev_pad_turbo = pad_turbo;
    prev_pad_auto_turbo = pad_auto_turbo;
    prev_pad_shot = pad_shot;

    if (crystal_menu_is_open()) {
        int numkeys_open = 0;
        const Uint8 *ks_open = SDL_GetKeyboardState(&numkeys_open);
        int alt_open = (ks_open && numkeys_open > SDL_SCANCODE_RALT) &&
                       (ks_open[SDL_SCANCODE_LALT] || ks_open[SDL_SCANCODE_RALT]);
        if (ks_open && numkeys_open > SDL_SCANCODE_F4 && ks_open[SDL_SCANCODE_F4] && alt_open) {
            request_clean_exit("Alt+F4");
        }
        int fs_open = (ks_open && numkeys_open > SDL_SCANCODE_F11) &&
                      (ks_open[SDL_SCANCODE_F11] || (alt_open && ks_open[SDL_SCANCODE_RETURN]));
        static int prev_fs_open = 0;
        if (fs_open && !prev_fs_open) {
            hle_vi_toggle_fullscreen();
            SDL_ShowCursor(SDL_ENABLE);
        }
        prev_fs_open = fs_open;

        g_npad_state.sampling_number = g_sample_num++;
        g_npad_state.buttons = 0;
        g_npad_state.stick_lx = 0;
        g_npad_state.stick_ly = 0;
        g_npad_state.stick_rx = 0;
        g_npad_state.stick_ry = 0;
        g_npad_state.attributes = 1u;
        return;
    }

    uint64_t btns = 0;
    int32_t lx = 0, ly = 0, rx = 0, ry = 0;

    ensure_binds_init();
    if (g_pad && SDL_GameControllerGetAttached(g_pad)) {
        SDL_GameControllerType ctype = SDL_GameControllerGetType(g_pad);
        int is_nintendo = (ctype == SDL_CONTROLLER_TYPE_NINTENDO_SWITCH_PRO ||
                           ctype == SDL_CONTROLLER_TYPE_NINTENDO_SWITCH_JOYCON_LEFT ||
                           ctype == SDL_CONTROLLER_TYPE_NINTENDO_SWITCH_JOYCON_RIGHT ||
                           ctype == SDL_CONTROLLER_TYPE_NINTENDO_SWITCH_JOYCON_PAIR);
        for (int i = 0; i < CRYSTAL_BIND_COUNT; i++) {
            int pc = g_pad_binds[i];
            if (pc == CRYSTAL_PAD_AUTO) {
                if (i == 0) pc = is_nintendo ? SDL_CONTROLLER_BUTTON_A : SDL_CONTROLLER_BUTTON_B;
                else if (i == 1) pc = is_nintendo ? SDL_CONTROLLER_BUTTON_B : SDL_CONTROLLER_BUTTON_A;
                else if (i == 2) pc = is_nintendo ? SDL_CONTROLLER_BUTTON_X : SDL_CONTROLLER_BUTTON_Y;
                else if (i == 3) pc = is_nintendo ? SDL_CONTROLLER_BUTTON_Y : SDL_CONTROLLER_BUTTON_X;
            }
            if (pad_code_down(g_pad, pc)) {
                btns |= (1ull << (uint64_t)i);
            }
        }

        lx = clamp_axis((int32_t)SDL_GameControllerGetAxis(g_pad, SDL_CONTROLLER_AXIS_LEFTX));
        ly = clamp_axis(-(int32_t)SDL_GameControllerGetAxis(g_pad, SDL_CONTROLLER_AXIS_LEFTY));
        rx = clamp_axis((int32_t)SDL_GameControllerGetAxis(g_pad, SDL_CONTROLLER_AXIS_RIGHTX));
        ry = clamp_axis(-(int32_t)SDL_GameControllerGetAxis(g_pad, SDL_CONTROLLER_AXIS_RIGHTY));
    }

    int numkeys = 0;
    const Uint8 *ks = SDL_GetKeyboardState(&numkeys);
    int alt_held = 0;
    int fs_combo = 0;
    if (ks && numkeys > SDL_SCANCODE_RALT) {
        alt_held = ks[SDL_SCANCODE_LALT] || ks[SDL_SCANCODE_RALT];
    }
    if (ks && numkeys > SDL_SCANCODE_F4 && ks[SDL_SCANCODE_F4] && alt_held) {
        request_clean_exit("Alt+F4");
    }
    if (ks && numkeys > SDL_SCANCODE_F11) {
        fs_combo = ks[SDL_SCANCODE_F11] || (alt_held && ks[SDL_SCANCODE_RETURN]);
    }
    static int prev_fs_combo = 0;
    if (fs_combo && !prev_fs_combo) {
        hle_vi_toggle_fullscreen();
    }
    prev_fs_combo = fs_combo;
    if (ks && numkeys > SDL_SCANCODE_ESCAPE) {
        for (int i = 0; i < CRYSTAL_BIND_COUNT; i++) {
            int sc = g_key_binds[i];
            if (sc > 0 && sc < numkeys && ks[sc]) {
                if (sc == SDL_SCANCODE_RETURN && alt_held) continue;
                btns |= (1ull << (uint64_t)i);
            }
        }
        /* Convenience secondary defaults for Confirm/Cancel when primary is untouched. */
        if (g_key_binds[0] == SDL_SCANCODE_Z && ((ks[SDL_SCANCODE_RETURN] && !alt_held) || ks[SDL_SCANCODE_SPACE])) {
            btns |= (1ull << 0);
        }
        if (g_key_binds[1] == SDL_SCANCODE_X && (ks[SDL_SCANCODE_BACKSPACE] || ks[SDL_SCANCODE_ESCAPE])) {
            btns |= (1ull << 1);
        }
        if (ks[SDL_SCANCODE_A]) lx = -32767;
        if (ks[SDL_SCANCODE_D]) lx = 32767;
        if (ks[SDL_SCANCODE_W]) ly = 32767;
        if (ks[SDL_SCANCODE_S]) ly = -32767;
    }

    if (pad_turbo) {
        switch (turbo_bind) {
            case 1: btns &= ~((1ull << 11) | (1ull << 7)); break; /* Back + R */
            case 2: btns &= ~((1ull << 11) | (1ull << 6)); break; /* Back + L */
            case 3: btns &= ~(1ull << 4); break;                  /* L3 */
            case 4: btns &= ~(1ull << 5); break;                  /* R3 */
            default: break;
        }
    }
    if (pad_auto_turbo) {
        switch (auto_turbo_bind) {
            case 1: btns &= ~((1ull << 11) | (1ull << 7)); break; /* Back + R */
            case 2: btns &= ~((1ull << 11) | (1ull << 6)); break; /* Back + L */
            case 3: btns &= ~(1ull << 4); break;                  /* L3 */
            case 4: btns &= ~(1ull << 5); break;                  /* R3 */
            default: break;
        }
    }

    if (lx < -16384) btns |= (1ull << 16);
    if (ly > 16384)  btns |= (1ull << 17);
    if (lx > 16384)  btns |= (1ull << 18);
    if (ly < -16384) btns |= (1ull << 19);
    if (rx < -16384) btns |= (1ull << 20);
    if (ry > 16384)  btns |= (1ull << 21);
    if (rx > 16384)  btns |= (1ull << 22);
    if (ry < -16384) btns |= (1ull << 23);

    static int auto_input = -1;
    if (auto_input < 0) {
        const char *e = getenv("ECHO_AUTO_INPUT");
        auto_input = (e && e[0] == '1') ? 1 : 0;
    }
    if (auto_input && g_sample_num > 650 && g_sample_num < 1800 && (g_sample_num % 45) < 4) {
        uint64_t step = (g_sample_num - 650) / 45;
        btns |= (step % 4 == 2) ? (1ull << 13) : (1ull << 0); /* A, A, Up, A */
    }

    if (btns != g_npad_state.buttons) {
        LOG("[hid] buttons=0x%llx lx=%d ly=%d\n", (unsigned long long)btns, lx, ly);
    }
    g_npad_state.sampling_number = g_sample_num++;
    g_npad_state.buttons = btns;
    g_npad_state.stick_lx = lx;
    g_npad_state.stick_ly = ly;
    g_npad_state.stick_rx = rx;
    g_npad_state.stick_ry = ry;
    g_npad_state.attributes = 1u; /* IsConnected */
}

static void fill_npad_state(NnNpadState *out, uint32_t id) {
    if (!out) return;
    pthread_mutex_lock(&g_hid_mu);
    hid_poll_locked();
    if (id == 0u) {
        *out = g_npad_state;
    } else {
        memset(out, 0, sizeof(*out));
        out->sampling_number = g_npad_state.sampling_number;
    }
    pthread_mutex_unlock(&g_hid_mu);
}

HLE_FUNC("_ZN2nn3hid14InitializeNpadEv", hle_hid_init_npad) {
    pthread_mutex_lock(&g_hid_mu);
    hid_poll_locked();
    pthread_mutex_unlock(&g_hid_mu);
    c->x[0] = 0;
}

HLE_FUNC("_ZN2nn3hid24SetSupportedNpadStyleSetENS_4util10BitFlagSetILi32ENS0_12NpadStyleTagEEE", hle_hid_set_style) {
    (void)c;
}

HLE_FUNC("_ZN2nn3hid22SetSupportedNpadIdTypeEPKjm", hle_hid_set_id_type) {
    (void)c;
}

extern void hle_os_create_event_ptr(uint64_t addr, bool auto_clear, bool signaled);
extern void hle_os_signal_event_addr(uint64_t addr);

static int g_joy_hold_type = 0;

HLE_FUNC("_ZN2nn3hid18SetNpadJoyHoldTypeENS0_15NpadJoyHoldTypeE", hle_hid_set_hold_type) {
    g_joy_hold_type = (int)c->x[0];
}

HLE_FUNC("_ZN2nn3hid18GetNpadJoyHoldTypeEv", hle_hid_get_hold_type) {
    c->x[0] = (uint64_t)(uint32_t)g_joy_hold_type;
}

HLE_FUNC("_ZN2nn3hid27BindNpadStyleSetUpdateEventERKjPNS_2os15SystemEventTypeENS3_14EventClearModeE", hle_hid_bind_style_ev) {
    uint32_t id = c->x[0] ? *(const uint32_t *)(uintptr_t)c->x[0] : 0u;
    uint64_t ev = c->x[1];
    int clear_mode = (int)c->x[2];
    if (ev) {
        bool auto_clear = (clear_mode == 1);
        bool signaled = (id == 0u);
        hle_os_create_event_ptr(ev, auto_clear, signaled);
        if (signaled) hle_os_signal_event_addr(ev);
    }
    LOG("[hid] BindNpadStyleSetUpdateEvent(id=0x%x, ev=0x%llx, clear=%d)\n",
        id, (unsigned long long)ev, clear_mode);
}

HLE_FUNC("_ZN2nn3hid15GetNpadStyleSetERKj", hle_hid_get_style_set) {
    uint32_t id = c->x[0] ? *(const uint32_t *)(uintptr_t)c->x[0] : 0u;
    c->x[0] = (id == 0u) ? 1u : 0u; /* NpadStyleFullKey for Player 1 */
}

HLE_FUNC("_ZN2nn3hid12GetNpadStateEPNS0_16NpadFullKeyStateERKj", hle_hid_get_fullkey_state) {
    NnNpadState *out = (NnNpadState *)(uintptr_t)c->x[0];
    uint32_t id = c->x[1] ? *(const uint32_t *)(uintptr_t)c->x[1] : 0u;
    fill_npad_state(out, id);
}

HLE_FUNC("_ZN2nn3hid13GetNpadStatesEPNS0_16NpadFullKeyStateEiRKj", hle_hid_get_fullkey_states) {
    NnNpadState *out = (NnNpadState *)(uintptr_t)c->x[0];
    int count = (int)c->x[1];
    uint32_t id = c->x[2] ? *(const uint32_t *)(uintptr_t)c->x[2] : 0u;
    if (out && count > 0) fill_npad_state(&out[0], id);
    c->x[0] = (count > 0 && id == 0u) ? 1u : 0u;
}

HLE_FUNC("_ZN2nn3hid6detail13GetNpadStatesEPiPNS0_16NpadFullKeyStateEiRKj", hle_hid_detail_get_fullkey_states) {
    int *out_cnt = (int *)(uintptr_t)c->x[0];
    NnNpadState *out = (NnNpadState *)(uintptr_t)c->x[1];
    int count = (int)c->x[2];
    uint32_t id = c->x[3] ? *(const uint32_t *)(uintptr_t)c->x[3] : 0u;
    int n = (out && count > 0 && id == 0u) ? 1 : 0;
    if (n) fill_npad_state(&out[0], id);
    if (out_cnt) *out_cnt = n;
    c->x[0] = 0;
}

HLE_FUNC("_ZN2nn3hid12GetNpadStateEPNS0_17NpadHandheldStateERKj", hle_hid_get_handheld_state) {
    NnNpadState *out = (NnNpadState *)(uintptr_t)c->x[0];
    uint32_t id = c->x[1] ? *(const uint32_t *)(uintptr_t)c->x[1] : 0u;
    fill_npad_state(out, id);
}

HLE_FUNC("_ZN2nn3hid13GetNpadStatesEPNS0_17NpadHandheldStateEiRKj", hle_hid_get_handheld_states) {
    NnNpadState *out = (NnNpadState *)(uintptr_t)c->x[0];
    int count = (int)c->x[1];
    uint32_t id = c->x[2] ? *(const uint32_t *)(uintptr_t)c->x[2] : 0u;
    if (out && count > 0) fill_npad_state(&out[0], id);
    c->x[0] = (count > 0 && id == 0u) ? 1u : 0u;
}

HLE_FUNC("_ZN2nn3hid6detail13GetNpadStatesEPiPNS0_17NpadHandheldStateEiRKj", hle_hid_detail_get_handheld_states) {
    int *out_cnt = (int *)(uintptr_t)c->x[0];
    NnNpadState *out = (NnNpadState *)(uintptr_t)c->x[1];
    int count = (int)c->x[2];
    uint32_t id = c->x[3] ? *(const uint32_t *)(uintptr_t)c->x[3] : 0u;
    int n = (out && count > 0 && id == 0u) ? 1 : 0;
    if (n) fill_npad_state(&out[0], id);
    if (out_cnt) *out_cnt = n;
    c->x[0] = 0;
}

HLE_FUNC("_ZN2nn3hid12GetNpadStateEPNS0_16NpadJoyDualStateERKj", hle_hid_get_joydual_state) {
    NnNpadState *out = (NnNpadState *)(uintptr_t)c->x[0];
    uint32_t id = c->x[1] ? *(const uint32_t *)(uintptr_t)c->x[1] : 0u;
    fill_npad_state(out, id);
}

HLE_FUNC("_ZN2nn3hid13GetNpadStatesEPNS0_16NpadJoyDualStateEiRKj", hle_hid_get_joydual_states) {
    NnNpadState *out = (NnNpadState *)(uintptr_t)c->x[0];
    int count = (int)c->x[1];
    uint32_t id = c->x[2] ? *(const uint32_t *)(uintptr_t)c->x[2] : 0u;
    if (out && count > 0) fill_npad_state(&out[0], id);
    c->x[0] = (count > 0 && id == 0u) ? 1u : 0u;
}

HLE_FUNC("_ZN2nn3hid6detail13GetNpadStatesEPiPNS0_16NpadJoyDualStateEiRKj", hle_hid_detail_get_joydual_states) {
    int *out_cnt = (int *)(uintptr_t)c->x[0];
    NnNpadState *out = (NnNpadState *)(uintptr_t)c->x[1];
    int count = (int)c->x[2];
    uint32_t id = c->x[3] ? *(const uint32_t *)(uintptr_t)c->x[3] : 0u;
    int n = (out && count > 0 && id == 0u) ? 1 : 0;
    if (n) fill_npad_state(&out[0], id);
    if (out_cnt) *out_cnt = n;
    c->x[0] = 0;
}

HLE_FUNC("_ZN2nn3hid23GetSixAxisSensorHandlesEPNS0_19SixAxisSensorHandleEiRKjNS_4util10BitFlagSetILi32ENS0_12NpadStyleTagEEE", hle_hid_get_sixaxis) {
    uint64_t *handles = (uint64_t *)(uintptr_t)c->x[0];
    int count = (int)c->x[1];
    if (handles && count > 0) handles[0] = 1;
    c->x[0] = (count > 0) ? 1u : 0u;
}

HLE_FUNC("_ZN2nn3hid25GetVibrationDeviceHandlesEPNS0_21VibrationDeviceHandleEiRKjNS_4util10BitFlagSetILi32ENS0_12NpadStyleTagEEE", hle_hid_get_vib_handles) {
    uint64_t *handles = (uint64_t *)(uintptr_t)c->x[0];
    int count = (int)c->x[1];
    if (handles && count > 0) handles[0] = 1;
    c->x[0] = (count > 0) ? 1u : 0u;
}

HLE_FUNC("_ZN2nn3hid18InitializeKeyboardEv", hle_hid_init_kbd) {
    (void)c;
}

HLE_FUNC("_ZN2nn3hid16GetKeyboardStateEPNS0_13KeyboardStateE", hle_hid_get_kbd_state) {
    NnKeyboardState *out = (NnKeyboardState *)(uintptr_t)c->x[0];
    if (!out) return;
    memset(out, 0, sizeof(*out));
    pthread_mutex_lock(&g_hid_mu);
    hid_poll_locked();
    out->sampling_number = g_npad_state.sampling_number;
    pthread_mutex_unlock(&g_hid_mu);
}

HLE_FUNC("_ZN2nn3hid15InitializeMouseEv", hle_hid_init_mouse) {
    (void)c;
}

HLE_FUNC("_ZN2nn3hid13GetMouseStateEPNS0_10MouseStateE", hle_hid_get_mouse_state) {
    NnMouseState *out = (NnMouseState *)(uintptr_t)c->x[0];
    if (!out) return;
    memset(out, 0, sizeof(*out));
    pthread_mutex_lock(&g_hid_mu);
    hid_poll_locked();
    out->sampling_number = g_npad_state.sampling_number;
    pthread_mutex_unlock(&g_hid_mu);
}

typedef struct {
    float amplitude_low;
    float frequency_low;
    float amplitude_high;
    float frequency_high;
} NnVibrationValue;

HLE_FUNC("_ZN2nn3hid25InitializeVibrationDeviceERKNS0_21VibrationDeviceHandleE", hle_hid_init_vib) {
    (void)c;
}

HLE_FUNC("_ZN2nn3hid18SendVibrationValueERKNS0_21VibrationDeviceHandleERKNS0_14VibrationValueE", hle_hid_send_vib) {
    const NnVibrationValue *v = (const NnVibrationValue *)(uintptr_t)c->x[1];
    if (!v) return;
    float lo = v->amplitude_low;
    float hi = v->amplitude_high;
    if (lo < 0.0f) lo = 0.0f; else if (lo > 1.0f) lo = 1.0f;
    if (hi < 0.0f) hi = 0.0f; else if (hi > 1.0f) hi = 1.0f;
    uint16_t low_freq  = (uint16_t)(lo * 65535.0f);
    uint16_t high_freq = (uint16_t)(hi * 65535.0f);

    static uint16_t s_last_lo = 0, s_last_hi = 0;
    static Uint32 s_last_ms = 0;
    Uint32 now = SDL_GetTicks();
    if (low_freq == s_last_lo && high_freq == s_last_hi) {
        if ((low_freq == 0 && high_freq == 0) || (now - s_last_ms) < 100u) return;
    }
    s_last_lo = low_freq;
    s_last_hi = high_freq;
    s_last_ms = now;

    pthread_mutex_lock(&g_hid_mu);
    if (g_pad && SDL_GameControllerGetAttached(g_pad)) {
        Uint32 dur = (low_freq || high_freq) ? 500u : 0u;
        SDL_GameControllerRumble(g_pad, low_freq, high_freq, dur);
    }
    pthread_mutex_unlock(&g_hid_mu);
}
HLE_FUNC("_ZN2nn3hid18StartSixAxisSensorERKNS0_19SixAxisSensorHandleE", hle_hid_start_sixaxis) { (void)c; }
HLE_FUNC("_ZN2nn3hid25SetGyroscopeZeroDriftModeERKNS0_19SixAxisSensorHandleERKNS0_22GyroscopeZeroDriftModeE", hle_hid_set_gyro) { (void)c; }
HLE_FUNC("_ZN2nn3hid22GetSixAxisSensorStatesEPNS0_18SixAxisSensorStateEiRKNS0_19SixAxisSensorHandleE", hle_hid_get_sixaxis_states) {
    c->x[0] = 0;
}
