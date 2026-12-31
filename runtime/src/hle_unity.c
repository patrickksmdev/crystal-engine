#include "hle.h"
#include <errno.h>
#include <math.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

/* ---- pthread TLS keys ---- */
static pthread_mutex_t g_pk_mtx = PTHREAD_MUTEX_INITIALIZER;
static pthread_key_t g_pk_map[512];
static uint8_t g_pk_used[512];

HLE_FUNC("pthread_key_create", hle_pthread_key_create) {
    uint64_t out_key = c->x[0];
    pthread_mutex_lock(&g_pk_mtx);
    uint32_t id = 0;
    for (uint32_t i = 1; i < 512; i++) {
        if (!g_pk_used[i]) {
            if (pthread_key_create(&g_pk_map[i], NULL) == 0) {
                g_pk_used[i] = 1;
                id = i;
            }
            break;
        }
    }
    pthread_mutex_unlock(&g_pk_mtx);
    if (!id) { c->x[0] = EAGAIN; return; }
    ST32(out_key, id);
    c->x[0] = 0;
}

HLE_FUNC("pthread_key_delete", hle_pthread_key_delete) {
    uint32_t id = (uint32_t)c->x[0];
    pthread_mutex_lock(&g_pk_mtx);
    if (id > 0 && id < 512 && g_pk_used[id]) {
        pthread_key_delete(g_pk_map[id]);
        g_pk_used[id] = 0;
    }
    pthread_mutex_unlock(&g_pk_mtx);
    c->x[0] = 0;
}

HLE_FUNC("pthread_getspecific", hle_pthread_getspecific) {
    uint32_t id = (uint32_t)c->x[0];
    if (id > 0 && id < 512 && g_pk_used[id]) {
        c->x[0] = (uint64_t)(uintptr_t)pthread_getspecific(g_pk_map[id]);
    } else {
        c->x[0] = 0;
    }
}

HLE_FUNC("pthread_setspecific", hle_pthread_setspecific) {
    uint32_t id = (uint32_t)c->x[0];
    if (id > 0 && id < 512 && g_pk_used[id]) {
        pthread_setspecific(g_pk_map[id], (void *)(uintptr_t)c->x[1]);
        c->x[0] = 0;
    } else {
        c->x[0] = EINVAL;
    }
}

/* ---- nn::os::Semaphore ---- */
typedef struct {
    pthread_mutex_t mtx;
    pthread_cond_t cv;
    int32_t count;
    int32_t max_count;
} HleSem;

static pthread_mutex_t g_sem_tbl_mtx = PTHREAD_MUTEX_INITIALIZER;
static struct { uint64_t guest; HleSem *sem; } g_sem_tbl[256];

static HleSem *sem_get(uint64_t guest, int create, int32_t init_count, int32_t max_count) {
    pthread_mutex_lock(&g_sem_tbl_mtx);
    for (int i = 0; i < 256; i++) {
        if (g_sem_tbl[i].guest == guest && g_sem_tbl[i].sem) {
            HleSem *s = g_sem_tbl[i].sem;
            pthread_mutex_unlock(&g_sem_tbl_mtx);
            return s;
        }
    }
    if (!create) {
        pthread_mutex_unlock(&g_sem_tbl_mtx);
        return NULL;
    }
    for (int i = 0; i < 256; i++) {
        if (!g_sem_tbl[i].sem) {
            HleSem *s = (HleSem *)calloc(1, sizeof(HleSem));
            pthread_mutex_init(&s->mtx, NULL);
            pthread_cond_init(&s->cv, NULL);
            s->count = init_count;
            s->max_count = max_count;
            g_sem_tbl[i].guest = guest;
            g_sem_tbl[i].sem = s;
            pthread_mutex_unlock(&g_sem_tbl_mtx);
            return s;
        }
    }
    pthread_mutex_unlock(&g_sem_tbl_mtx);
    FATAL("too many nn::os::Semaphore objects\n");
}

HLE_FUNC("_ZN2nn2os19InitializeSemaphoreEPNS0_13SemaphoreTypeEii", hle_sem_init) {
    HleSem *s = sem_get(c->x[0], 1, (int32_t)c->x[1], (int32_t)c->x[2]);
    pthread_mutex_lock(&s->mtx);
    s->count = (int32_t)c->x[1];
    s->max_count = (int32_t)c->x[2];
    pthread_mutex_unlock(&s->mtx);
}

HLE_FUNC("_ZN2nn2os17FinalizeSemaphoreEPNS0_13SemaphoreTypeE", hle_sem_fin) {
    uint64_t g = c->x[0];
    pthread_mutex_lock(&g_sem_tbl_mtx);
    for (int i = 0; i < 256; i++) {
        if (g_sem_tbl[i].guest == g && g_sem_tbl[i].sem) {
            pthread_cond_destroy(&g_sem_tbl[i].sem->cv);
            pthread_mutex_destroy(&g_sem_tbl[i].sem->mtx);
            free(g_sem_tbl[i].sem);
            g_sem_tbl[i].sem = NULL;
            g_sem_tbl[i].guest = 0;
            break;
        }
    }
    pthread_mutex_unlock(&g_sem_tbl_mtx);
}

HLE_FUNC("_ZN2nn2os16AcquireSemaphoreEPNS0_13SemaphoreTypeE", hle_sem_acq) {
    HleSem *s = sem_get(c->x[0], 1, 0, 0x7fffffff);
    pthread_mutex_lock(&s->mtx);
    while (s->count <= 0) pthread_cond_wait(&s->cv, &s->mtx);
    s->count--;
    pthread_mutex_unlock(&s->mtx);
}

HLE_FUNC("_ZN2nn2os19TryAcquireSemaphoreEPNS0_13SemaphoreTypeE", hle_sem_try_acq) {
    HleSem *s = sem_get(c->x[0], 1, 0, 0x7fffffff);
    pthread_mutex_lock(&s->mtx);
    int ok = 0;
    if (s->count > 0) { s->count--; ok = 1; }
    pthread_mutex_unlock(&s->mtx);
    c->x[0] = (uint64_t)ok;
}

HLE_FUNC("_ZN2nn2os21TimedAcquireSemaphoreEPNS0_13SemaphoreTypeENS_8TimeSpanE", hle_sem_timed_acq) {
    HleSem *s = sem_get(c->x[0], 1, 0, 0x7fffffff);
    int64_t ns = (int64_t)c->x[1];
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    if (ns > 0) {
        ts.tv_sec += ns / 1000000000ll;
        ts.tv_nsec += ns % 1000000000ll;
        if (ts.tv_nsec >= 1000000000l) { ts.tv_sec++; ts.tv_nsec -= 1000000000l; }
    }
    pthread_mutex_lock(&s->mtx);
    int ok = 0;
    while (s->count <= 0) {
        if (ns <= 0 || pthread_cond_timedwait(&s->cv, &s->mtx, &ts) == ETIMEDOUT) break;
    }
    if (s->count > 0) { s->count--; ok = 1; }
    pthread_mutex_unlock(&s->mtx);
    c->x[0] = (uint64_t)ok;
}

HLE_FUNC("_ZN2nn2os16ReleaseSemaphoreEPNS0_13SemaphoreTypeE", hle_sem_rel1) {
    HleSem *s = sem_get(c->x[0], 1, 0, 0x7fffffff);
    pthread_mutex_lock(&s->mtx);
    if (s->count < s->max_count) s->count++;
    pthread_cond_signal(&s->cv);
    pthread_mutex_unlock(&s->mtx);
}

HLE_FUNC("_ZN2nn2os16ReleaseSemaphoreEPNS0_13SemaphoreTypeEi", hle_sem_reln) {
    HleSem *s = sem_get(c->x[0], 1, 0, 0x7fffffff);
    int32_t n = (int32_t)c->x[1];
    pthread_mutex_lock(&s->mtx);
    for (int32_t i = 0; i < n && s->count < s->max_count; i++) s->count++;
    pthread_cond_broadcast(&s->cv);
    pthread_mutex_unlock(&s->mtx);
}

/* ---- nn::os::detail::InternalCriticalSectionImplByHorizon ---- */
/* Boehm GC and IL2CPP use this as a recursive mutex. */
#define CS_BUCKETS 1024
typedef struct CsNode {
    uint64_t guest;
    pthread_mutex_t mtx;
    struct CsNode *next;
} CsNode;

static pthread_mutex_t g_cs_tbl_mtx = PTHREAD_MUTEX_INITIALIZER;
static CsNode *g_cs_buckets[CS_BUCKETS];

static pthread_mutex_t *cs_get(uint64_t guest) {
    uint32_t b = (uint32_t)((guest * 0x9e3779b97f4a7c15ull) >> 54) & (CS_BUCKETS - 1);
    pthread_mutex_lock(&g_cs_tbl_mtx);
    for (CsNode *n = g_cs_buckets[b]; n; n = n->next) {
        if (n->guest == guest) {
            pthread_mutex_unlock(&g_cs_tbl_mtx);
            return &n->mtx;
        }
    }
    CsNode *n = (CsNode *)calloc(1, sizeof(CsNode));
    n->guest = guest;
    pthread_mutexattr_t attr;
    pthread_mutexattr_init(&attr);
    pthread_mutexattr_settype(&attr, PTHREAD_MUTEX_RECURSIVE);
    pthread_mutex_init(&n->mtx, &attr);
    pthread_mutexattr_destroy(&attr);
    n->next = g_cs_buckets[b];
    g_cs_buckets[b] = n;
    pthread_mutex_unlock(&g_cs_tbl_mtx);
    return &n->mtx;
}

HLE_FUNC("_ZN2nn2os6detail36InternalCriticalSectionImplByHorizonC1Ev", hle_ics_ctor) {
    (void)cs_get(c->x[0]);
}
HLE_FUNC("_ZN2nn2os6detail36InternalCriticalSectionImplByHorizon10InitializeEv", hle_ics_init) {
    (void)cs_get(c->x[0]);
}
HLE_FUNC("_ZN2nn2os6detail36InternalCriticalSectionImplByHorizon5EnterEv", hle_ics_enter) {
    pthread_mutex_lock(cs_get(c->x[0]));
}
HLE_FUNC("_ZN2nn2os6detail36InternalCriticalSectionImplByHorizon5LeaveEv", hle_ics_leave) {
    pthread_mutex_unlock(cs_get(c->x[0]));
}

/* ---- nn::swkbd (software keyboard) ---- */
static uint16_t g_swkbd_init_u16[1003];
static size_t   g_swkbd_init_len = 0;

HLE_FUNC("_ZN2nn5swkbd25GetRequiredWorkBufferSizeEb", hle_swkbd_workbuf_sz) {
    c->x[0] = 0x4000ull; /* 16 KB */
}

HLE_FUNC("_ZN2nn5swkbd27GetRequiredStringBufferSizeEv", hle_swkbd_strbuf_sz) {
    c->x[0] = 0x7d4ull; /* 2004 bytes (1002 UTF-16 units) */
}

HLE_FUNC("_ZN2nn5swkbd24InitializeKeyboardConfigEPNS0_14KeyboardConfigE", hle_swkbd_init_cfg) {
    if (c->x[0]) memset((void *)(uintptr_t)c->x[0], 0, 0x3c8);
}

HLE_FUNC("_ZN2nn5swkbd10MakePresetEPNS0_14KeyboardConfigENS0_6PresetE", hle_swkbd_make_preset) {
    if (c->x[0]) memset((void *)(uintptr_t)c->x[0], 0, 0x3c8);
}

HLE_FUNC("_ZN2nn5swkbd14SetInitialTextEPNS0_15ShowKeyboardArgEPKDs", hle_swkbd_set_init_text) {
    const uint16_t *src = (const uint16_t *)(uintptr_t)c->x[1];
    g_swkbd_init_len = 0;
    if (src) {
        while (g_swkbd_init_len < 1002 && src[g_swkbd_init_len]) {
            g_swkbd_init_u16[g_swkbd_init_len] = src[g_swkbd_init_len];
            g_swkbd_init_len++;
        }
    }
    g_swkbd_init_u16[g_swkbd_init_len] = 0;
}

static size_t u16_to_utf8(const uint16_t *src, size_t len, char *dst, size_t cap) {
    size_t out = 0;
    for (size_t i = 0; i < len && out + 4 < cap; i++) {
        uint32_t cp = src[i];
        if (cp < 0x80) {
            dst[out++] = (char)cp;
        } else if (cp < 0x800) {
            dst[out++] = (char)(0xC0 | (cp >> 6));
            dst[out++] = (char)(0x80 | (cp & 0x3F));
        } else {
            dst[out++] = (char)(0xE0 | (cp >> 12));
            dst[out++] = (char)(0x80 | ((cp >> 6) & 0x3F));
            dst[out++] = (char)(0x80 | (cp & 0x3F));
        }
    }
    if (cap > 0) dst[out] = '\0';
    return out;
}

static size_t utf8_to_u16le(const char *src, uint8_t *dst, size_t max_u16) {
    size_t n = 0;
    const unsigned char *s = (const unsigned char *)src;
    while (*s && n < max_u16) {
        uint32_t cp = 0;
        if (s[0] < 0x80) {
            cp = s[0]; s += 1;
        } else if ((s[0] & 0xE0) == 0xC0 && s[1]) {
            cp = ((s[0] & 0x1F) << 6) | (s[1] & 0x3F); s += 2;
        } else if ((s[0] & 0xF0) == 0xE0 && s[1] && s[2]) {
            cp = ((s[0] & 0x0F) << 12) | ((s[1] & 0x3F) << 6) | (s[2] & 0x3F); s += 3;
        } else if ((s[0] & 0xF8) == 0xF0 && s[1] && s[2] && s[3]) {
            cp = ((s[0] & 0x07) << 18) | ((s[1] & 0x3F) << 12) | ((s[2] & 0x3F) << 6) | (s[3] & 0x3F); s += 4;
            if (cp >= 0x10000 && n + 1 < max_u16) {
                cp -= 0x10000;
                uint16_t hi = (uint16_t)(0xD800 + (cp >> 10));
                uint16_t lo = (uint16_t)(0xDC00 + (cp & 0x3FF));
                memcpy(dst + n * 2, &hi, 2); n++;
                memcpy(dst + n * 2, &lo, 2); n++;
                continue;
            }
        } else {
            s += 1;
            continue;
        }
        uint16_t ch = (uint16_t)cp;
        memcpy(dst + n * 2, &ch, 2);
        n++;
    }
    return n;
}

static bool swkbd_prompt_desktop(const char *initial, char *out, size_t out_cap) {
    const char *vd = getenv("SDL_VIDEODRIVER");
    if (vd && strcmp(vd, "dummy") == 0) return false;
    if (!getenv("DISPLAY") && !getenv("WAYLAND_DISPLAY")) return false;

    int pipefd[2];
    if (pipe(pipefd) != 0) return false;

    pid_t pid = fork();
    if (pid == 0) {
        close(pipefd[0]);
        dup2(pipefd[1], STDOUT_FILENO);
        close(pipefd[1]);
        const char *orig_ld = getenv("PRISM_ORIG_LD_LIBRARY_PATH");
        if (orig_ld) {
            if (orig_ld[0]) setenv("LD_LIBRARY_PATH", orig_ld, 1);
            else unsetenv("LD_LIBRARY_PATH");
        }
        char entry_arg[1024];
        snprintf(entry_arg, sizeof entry_arg, "--entry-text=%s", initial ? initial : "");
        char *const zargv[] = {
            (char *)"zenity",
            (char *)"--entry",
            (char *)"--title=Prism Recomp",
            (char *)"--text=Enter text:",
            entry_arg,
            NULL
        };
        execvp("zenity", zargv);
        char *const kargv[] = {
            (char *)"kdialog",
            (char *)"--title", (char *)"Prism Recomp",
            (char *)"--inputbox", (char *)"Enter text:",
            (char *)(initial ? initial : ""),
            NULL
        };
        execvp("kdialog", kargv);
        _exit(127);
    }
    close(pipefd[1]);

    size_t got = 0;
    ssize_t r;
    while (got + 1 < out_cap && (r = read(pipefd[0], out + got, out_cap - 1 - got)) > 0) {
        got += (size_t)r;
    }
    close(pipefd[0]);
    out[got] = '\0';

    int st = 0;
    waitpid(pid, &st, 0);
    if (!WIFEXITED(st) || WEXITSTATUS(st) != 0) return false;

    while (got > 0 && (out[got - 1] == '\n' || out[got - 1] == '\r')) out[--got] = '\0';
    return true;
}

extern int prism_swkbd_prompt(const char *initial, char *out, size_t out_cap);

HLE_FUNC("_ZN2nn5swkbd12ShowKeyboardEPNS0_6StringERKNS0_15ShowKeyboardArgE", hle_swkbd_show) {
    uint64_t out = c->x[0];
    char init_utf8[1024] = {0};
    char res_utf8[1024] = {0};
    u16_to_utf8(g_swkbd_init_u16, g_swkbd_init_len, init_utf8, sizeof init_utf8);

    const char *chosen = NULL;
    const char *env = getenv("PRISM_KBD");
    if (env && env[0]) {
        chosen = env;
    } else {
        int ui_rc = prism_swkbd_prompt(init_utf8, res_utf8, sizeof res_utf8);
        if (ui_rc == 1 && res_utf8[0]) {
            chosen = res_utf8;
        } else if (ui_rc == -1 && swkbd_prompt_desktop(init_utf8, res_utf8, sizeof res_utf8) && res_utf8[0]) {
            chosen = res_utf8;
        } else if (init_utf8[0]) {
            chosen = init_utf8;
        } else {
            chosen = "";
        }
    }

    if (out) {
        uint8_t *buf = (uint8_t *)(uintptr_t)LD64(out);
        uint64_t cap = LD64(out + 8);
        if (buf && cap >= 2) {
            memset(buf, 0, (size_t)cap);
            size_t max_u16 = (size_t)(cap / 2) - 1;
            if (chosen[0]) {
                utf8_to_u16le(chosen, buf, max_u16);
            } else if (g_swkbd_init_len > 0) {
                size_t n = g_swkbd_init_len < max_u16 ? g_swkbd_init_len : max_u16;
                memcpy(buf, g_swkbd_init_u16, n * 2);
            }
        }
    }
    LOG("[swkbd] ShowKeyboard -> \"%s\"\n", chosen);
    g_swkbd_init_len = 0;
    g_swkbd_init_u16[0] = 0;
    c->x[0] = 0; /* RES_OK */
}

/* ---- nn::pl shared font ---- */
extern void *hle_guest_alloc(size_t sz, size_t align);
static uint64_t g_shared_font_addr = 0;
static uint64_t g_shared_font_size = 0;

static void ensure_shared_font(void) {
    if (g_shared_font_addr) return;
    static const char *const kCandidates[] = {
        "/usr/share/fonts/noto/NotoSans-Regular.ttf",
        "/usr/share/fonts/TTF/DejaVuSans.ttf",
        "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
        "/usr/share/fonts/liberation/LiberationSans-Regular.ttf",
        NULL
    };
    for (int i = 0; kCandidates[i]; i++) {
        FILE *fp = fopen(kCandidates[i], "rb");
        if (!fp) continue;
        fseek(fp, 0, SEEK_END);
        long sz = ftell(fp);
        fseek(fp, 0, SEEK_SET);
        if (sz > 0 && sz < 16 * 1024 * 1024) {
            void *buf = hle_guest_alloc((size_t)sz, 16);
            if (fread(buf, 1, (size_t)sz, fp) == (size_t)sz) {
                g_shared_font_addr = (uint64_t)(uintptr_t)buf;
                g_shared_font_size = (uint64_t)sz;
                fclose(fp);
                LOG("[pl] loaded shared font %s (%ld bytes)\n", kCandidates[i], sz);
                return;
            }
        }
        fclose(fp);
    }
    /* Fallback: 64 KB zeroed buffer so callers never dereference NULL */
    void *buf = hle_guest_alloc(65536, 16);
    memset(buf, 0, 65536);
    g_shared_font_addr = (uint64_t)(uintptr_t)buf;
    g_shared_font_size = 65536;
}

HLE_FUNC("_ZN2nn2pl22GetSharedFontLoadStateENS0_14SharedFontTypeE", hle_pl_font_state) {
    ensure_shared_font();
    c->x[0] = 1; /* LoadState_Loaded */
}

HLE_FUNC("_ZN2nn2pl20GetSharedFontAddressENS0_14SharedFontTypeE", hle_pl_font_addr) {
    ensure_shared_font();
    c->x[0] = g_shared_font_addr;
}

HLE_FUNC("_ZN2nn2pl17GetSharedFontSizeENS0_14SharedFontTypeE", hle_pl_font_size) {
    ensure_shared_font();
    c->x[0] = g_shared_font_size;
}

/* ---- nn::fs::IsMounted ---- */
HLE_FUNC("_ZN2nn2fs9IsMountedEPKc", hle_fs_is_mounted) {
    const char *name = (const char *)(uintptr_t)c->x[0];
    c->x[0] = (name && !strcmp(name, "rom")) ? 1 : 0;
}

/* ---- nn::os::GetCurrentStackInfo ---- */
HLE_FUNC("_ZN2nn2os19GetCurrentStackInfoEPmS1_", hle_get_cur_stack_info) {
    uint64_t out_addr = c->x[0], out_size = c->x[1];
    uint64_t size = 0x01000000ull; /* 16 MB */
    uint64_t base = (c->sp & ~(size - 1ull));
    if (out_addr) ST64(out_addr, base);
    if (out_size) ST64(out_size, size);
}

/* ---- nn::diag::detail::AbortImpl ---- */
HLE_FUNC("_ZN2nn4diag6detail9AbortImplEPKcS3_S3_i", hle_diag_abort_impl) {
    const char *s0 = (const char *)(uintptr_t)c->x[0];
    const char *s1 = (const char *)(uintptr_t)c->x[1];
    const char *s2 = (const char *)(uintptr_t)c->x[2];
    FATAL("nn::diag::AbortImpl: %s | %s | %s (line %d)\n",
          s0 ? s0 : "", s1 ? s1 : "", s2 ? s2 : "", (int)c->x[3]);
}

/* ---- libc++ std::__1::basic_string<char> (little-endian 24-byte SSO) ---- */
typedef struct {
    union {
        struct { uint8_t size_x2; char data[23]; } s;
        struct { uint64_t cap_flag; uint64_t size; char *data; } l;
    };
} LcxxStr;

static inline bool ls_is_long(const LcxxStr *st) { return (st->s.size_x2 & 1) != 0; }
static inline size_t ls_size(const LcxxStr *st) { return ls_is_long(st) ? st->l.size : (st->s.size_x2 >> 1); }
static inline size_t ls_cap(const LcxxStr *st) { return ls_is_long(st) ? (st->l.cap_flag & ~1ull) - 1 : 22; }
static inline char *ls_data(LcxxStr *st) { return ls_is_long(st) ? st->l.data : st->s.data; }
static inline const char *ls_cdata(const LcxxStr *st) { return ls_is_long(st) ? st->l.data : st->s.data; }

static void ls_set_size(LcxxStr *st, size_t n) {
    if (ls_is_long(st)) {
        st->l.size = n;
        st->l.data[n] = '\0';
    } else {
        st->s.size_x2 = (uint8_t)(n << 1);
        st->s.data[n] = '\0';
    }
}

extern void *hle_guest_alloc(size_t sz, size_t align);

static void ls_free_buf(char *p) {
    (void)p;
}

static void ls_ensure(LcxxStr *st, size_t need) {
    if (need <= ls_cap(st)) return;
    size_t old_sz = ls_size(st);
    size_t new_cap = (need + 16) & ~15ull;
    if (new_cap < 32) new_cap = 32;
    char *buf = (char *)hle_guest_alloc(new_cap, 16);
    if (!buf) FATAL("oom in std::__1::basic_string\n");
    if (old_sz) memcpy(buf, ls_cdata(st), old_sz);
    buf[old_sz] = '\0';
    st->l.cap_flag = new_cap | 1ull;
    st->l.size = old_sz;
    st->l.data = buf;
}

static void ls_assign_mem(LcxxStr *st, const char *p, size_t n) {
    char *tmp = NULL;
    const char *src = p;
    if (n && p && p >= ls_cdata(st) && p < ls_cdata(st) + ls_cap(st) + 1) {
        tmp = (char *)malloc(n);
        memcpy(tmp, p, n);
        src = tmp;
    }
    ls_ensure(st, n);
    if (n && src) memcpy(ls_data(st), src, n);
    ls_set_size(st, n);
    if (tmp) free(tmp);
}

static void ls_append_mem(LcxxStr *st, const char *p, size_t n) {
    if (!n) return;
    size_t cur = ls_size(st);
    char *tmp = NULL;
    const char *src = p;
    if (p && p >= ls_cdata(st) && p < ls_cdata(st) + ls_cap(st) + 1) {
        tmp = (char *)malloc(n);
        memcpy(tmp, p, n);
        src = tmp;
    }
    ls_ensure(st, cur + n);
    if (src) memcpy(ls_data(st) + cur, src, n);
    ls_set_size(st, cur + n);
    if (tmp) free(tmp);
}

static void ls_append_ch(LcxxStr *st, size_t n, char ch) {
    if (!n) return;
    size_t cur = ls_size(st);
    ls_ensure(st, cur + n);
    memset(ls_data(st) + cur, ch, n);
    ls_set_size(st, cur + n);
}

HLE_FUNC("_ZNSt3__112basic_stringIcNS_11char_traitsIcEENS_9allocatorIcEEEC1ERKS5_", hle_ls_copy_ctor) {
    LcxxStr *dst = (LcxxStr *)(uintptr_t)c->x[0];
    const LcxxStr *src = (const LcxxStr *)(uintptr_t)c->x[1];
    memset(dst, 0, sizeof(*dst));
    ls_assign_mem(dst, ls_cdata(src), ls_size(src));
}

HLE_FUNC("_ZNSt3__112basic_stringIcNS_11char_traitsIcEENS_9allocatorIcEEEC1ERKS5_mmRKS4_", hle_ls_substr_ctor) {
    LcxxStr *dst = (LcxxStr *)(uintptr_t)c->x[0];
    const LcxxStr *src = (const LcxxStr *)(uintptr_t)c->x[1];
    size_t pos = (size_t)c->x[2], count = (size_t)c->x[3];
    size_t slen = ls_size(src);
    if (pos > slen) pos = slen;
    size_t rem = slen - pos;
    if (count > rem) count = rem;
    memset(dst, 0, sizeof(*dst));
    ls_assign_mem(dst, ls_cdata(src) + pos, count);
}

HLE_FUNC("_ZNSt3__112basic_stringIcNS_11char_traitsIcEENS_9allocatorIcEEED2Ev", hle_ls_dtor) {
    LcxxStr *st = (LcxxStr *)(uintptr_t)c->x[0];
    if (ls_is_long(st) && st->l.data) {
        ls_free_buf(st->l.data);
        st->l.data = NULL;
    }
    memset(st, 0, sizeof(*st));
}

HLE_FUNC("_ZNSt3__112basic_stringIcNS_11char_traitsIcEENS_9allocatorIcEEE6assignEPKc", hle_ls_assign_cstr) {
    LcxxStr *st = (LcxxStr *)(uintptr_t)c->x[0];
    const char *p = (const char *)(uintptr_t)c->x[1];
    ls_assign_mem(st, p, p ? strlen(p) : 0);
}

HLE_FUNC("_ZNSt3__112basic_stringIcNS_11char_traitsIcEENS_9allocatorIcEEEaSERKS5_", hle_ls_assign_str) {
    LcxxStr *st = (LcxxStr *)(uintptr_t)c->x[0];
    const LcxxStr *src = (const LcxxStr *)(uintptr_t)c->x[1];
    if (st != src) ls_assign_mem(st, ls_cdata(src), ls_size(src));
}

HLE_FUNC("_ZNSt3__112basic_stringIcNS_11char_traitsIcEENS_9allocatorIcEEEaSEc", hle_ls_assign_ch) {
    LcxxStr *st = (LcxxStr *)(uintptr_t)c->x[0];
    char ch = (char)c->x[1];
    ls_assign_mem(st, &ch, 1);
}

HLE_FUNC("_ZNSt3__112basic_stringIcNS_11char_traitsIcEENS_9allocatorIcEEE7reserveEm", hle_ls_reserve) {
    LcxxStr *st = (LcxxStr *)(uintptr_t)c->x[0];
    ls_ensure(st, (size_t)c->x[1]);
}

HLE_FUNC("_ZNSt3__112basic_stringIcNS_11char_traitsIcEENS_9allocatorIcEEE9__grow_byEmmmmmm", hle_ls_grow_by) {
    LcxxStr *st = (LcxxStr *)(uintptr_t)c->x[0];
    size_t old_cap = (size_t)c->x[1];
    size_t delta_cap = (size_t)c->x[2];
    size_t old_sz = (size_t)c->x[3];
    size_t n_copy = (size_t)c->x[4];
    size_t n_del = (size_t)c->x[5];
    size_t n_add = (size_t)c->x[6];
    size_t cur_cap = ls_cap(st);
    size_t target = (old_cap > cur_cap ? old_cap : cur_cap) + delta_cap;
    size_t new_cap = (target + 16) & ~15ull;
    if (new_cap < 32) new_cap = 32;
    char *old_data = ls_data(st);
    char *buf = (char *)hle_guest_alloc(new_cap, 16);
    if (!buf) FATAL("oom in basic_string::__grow_by\n");
    if (n_copy && old_data) memcpy(buf, old_data, n_copy);
    if (old_sz > n_copy + n_del && old_data) {
        size_t tail = old_sz - n_copy - n_del;
        memcpy(buf + n_copy + n_add, old_data + n_copy + n_del, tail);
    }
    st->l.cap_flag = new_cap | 1ull;
    st->l.size = old_sz - n_del + n_add;
    st->l.data = buf;
    buf[st->l.size] = '\0';
}

HLE_FUNC("_ZNSt3__112basic_stringIcNS_11char_traitsIcEENS_9allocatorIcEEE6appendEPKc", hle_ls_append_cstr) {
    LcxxStr *st = (LcxxStr *)(uintptr_t)c->x[0];
    const char *p = (const char *)(uintptr_t)c->x[1];
    ls_append_mem(st, p, p ? strlen(p) : 0);
}

HLE_FUNC("_ZNSt3__112basic_stringIcNS_11char_traitsIcEENS_9allocatorIcEEE6appendEPKcm", hle_ls_append_mem) {
    LcxxStr *st = (LcxxStr *)(uintptr_t)c->x[0];
    ls_append_mem(st, (const char *)(uintptr_t)c->x[1], (size_t)c->x[2]);
}

HLE_FUNC("_ZNSt3__112basic_stringIcNS_11char_traitsIcEENS_9allocatorIcEEE6appendEmc", hle_ls_append_ch) {
    LcxxStr *st = (LcxxStr *)(uintptr_t)c->x[0];
    ls_append_ch(st, (size_t)c->x[1], (char)c->x[2]);
}

HLE_FUNC("_ZNSt3__112basic_stringIcNS_11char_traitsIcEENS_9allocatorIcEEE9push_backEc", hle_ls_push_back) {
    LcxxStr *st = (LcxxStr *)(uintptr_t)c->x[0];
    ls_append_ch(st, 1, (char)c->x[1]);
}

HLE_FUNC("_ZNSt3__112basic_stringIcNS_11char_traitsIcEENS_9allocatorIcEEE6resizeEmc", hle_ls_resize) {
    LcxxStr *st = (LcxxStr *)(uintptr_t)c->x[0];
    size_t n = (size_t)c->x[1];
    char ch = (char)c->x[2];
    size_t cur = ls_size(st);
    if (n > cur) ls_append_ch(st, n - cur, ch);
    else ls_set_size(st, n);
}

HLE_FUNC("_ZNSt3__112basic_stringIcNS_11char_traitsIcEENS_9allocatorIcEEE5eraseEmm", hle_ls_erase) {
    LcxxStr *st = (LcxxStr *)(uintptr_t)c->x[0];
    size_t pos = (size_t)c->x[1], n = (size_t)c->x[2];
    size_t cur = ls_size(st);
    if (pos >= cur) return;
    if (n > cur - pos) n = cur - pos;
    char *d = ls_data(st);
    memmove(d + pos, d + pos + n, cur - pos - n);
    ls_set_size(st, cur - n);
}

HLE_FUNC("_ZNSt3__112basic_stringIcNS_11char_traitsIcEENS_9allocatorIcEEE6insertEmPKc", hle_ls_insert_cstr) {
    LcxxStr *st = (LcxxStr *)(uintptr_t)c->x[0];
    size_t pos = (size_t)c->x[1];
    const char *p = (const char *)(uintptr_t)c->x[2];
    size_t n = p ? strlen(p) : 0;
    size_t cur = ls_size(st);
    if (pos > cur) pos = cur;
    ls_ensure(st, cur + n);
    char *d = ls_data(st);
    memmove(d + pos + n, d + pos, cur - pos);
    if (n) memcpy(d + pos, p, n);
    ls_set_size(st, cur + n);
}

HLE_FUNC("_ZNKSt3__112basic_stringIcNS_11char_traitsIcEENS_9allocatorIcEEE4findEcm", hle_ls_find_ch) {
    const LcxxStr *st = (const LcxxStr *)(uintptr_t)c->x[0];
    char ch = (char)c->x[1];
    size_t pos = (size_t)c->x[2];
    size_t cur = ls_size(st);
    const char *d = ls_cdata(st);
    for (size_t i = pos; i < cur; i++) {
        if (d[i] == ch) { c->x[0] = i; return; }
    }
    c->x[0] = ~0ull;
}

HLE_FUNC("_ZNKSt3__112basic_stringIcNS_11char_traitsIcEENS_9allocatorIcEEE5rfindEcm", hle_ls_rfind_ch) {
    const LcxxStr *st = (const LcxxStr *)(uintptr_t)c->x[0];
    char ch = (char)c->x[1];
    size_t pos = (size_t)c->x[2];
    size_t cur = ls_size(st);
    if (cur == 0) { c->x[0] = ~0ull; return; }
    if (pos >= cur) pos = cur - 1;
    const char *d = ls_cdata(st);
    for (size_t i = pos + 1; i-- > 0;) {
        if (d[i] == ch) { c->x[0] = i; return; }
    }
    c->x[0] = ~0ull;
}

HLE_FUNC("_ZNKSt3__112basic_stringIcNS_11char_traitsIcEENS_9allocatorIcEEE7compareEPKc", hle_ls_cmp_cstr) {
    const LcxxStr *st = (const LcxxStr *)(uintptr_t)c->x[0];
    const char *p = (const char *)(uintptr_t)c->x[1];
    size_t a = ls_size(st), b = p ? strlen(p) : 0;
    size_t m = a < b ? a : b;
    int r = m ? memcmp(ls_cdata(st), p, m) : 0;
    if (!r) r = (a < b) ? -1 : (a > b) ? 1 : 0;
    c->x[0] = (uint64_t)(int64_t)r;
}

HLE_FUNC("_ZNKSt3__112basic_stringIcNS_11char_traitsIcEENS_9allocatorIcEEE7compareEmmPKcm", hle_ls_cmp_sub_mem) {
    const LcxxStr *st = (const LcxxStr *)(uintptr_t)c->x[0];
    size_t pos = (size_t)c->x[1], count = (size_t)c->x[2];
    const char *p = (const char *)(uintptr_t)c->x[3];
    size_t n2 = (size_t)c->x[4];
    size_t slen = ls_size(st);
    if (pos > slen) pos = slen;
    size_t n1 = slen - pos;
    if (count < n1) n1 = count;
    size_t m = n1 < n2 ? n1 : n2;
    int r = m ? memcmp(ls_cdata(st) + pos, p, m) : 0;
    if (!r) r = (n1 < n2) ? -1 : (n1 > n2) ? 1 : 0;
    c->x[0] = (uint64_t)(int64_t)r;
}

/* ---- strlcpy ---- */
HLE_FUNC("strlcpy", hle_strlcpy) {
    char *dst = (char *)(uintptr_t)c->x[0];
    const char *src = (const char *)(uintptr_t)c->x[1];
    size_t n = (size_t)c->x[2];
    size_t slen = src ? strlen(src) : 0;
    if (n > 0 && dst && src) {
        size_t copy = slen >= n ? n - 1 : slen;
        memcpy(dst, src, copy);
        dst[copy] = '\0';
    }
    c->x[0] = slen;
}

/* __cxa_allocate_exception / __cxa_throw now live in runtime/src/hle_eh.c */

HLE_FUNC("tolower", hle_tolower) {
    int ch = (int)c->x[0];
    c->x[0] = (uint64_t)(unsigned)(ch >= 'A' && ch <= 'Z' ? ch + 32 : ch);
}

HLE_FUNC("isspace", hle_isspace) {
    int ch = (int)(unsigned char)c->x[0];
    c->x[0] = (uint64_t)(ch == ' ' || ch == '\t' || ch == '\n' || ch == '\r' || ch == '\v' || ch == '\f');
}

HLE_FUNC("sscanf", hle_sscanf) {
    const char *str = (const char *)(uintptr_t)c->x[0];
    const char *fmt = (const char *)(uintptr_t)c->x[1];
    if (!str || !fmt) { c->x[0] = (uint64_t)-1ll; return; }
    int r = sscanf(str, fmt,
                   (void *)(uintptr_t)c->x[2],
                   (void *)(uintptr_t)c->x[3],
                   (void *)(uintptr_t)c->x[4],
                   (void *)(uintptr_t)c->x[5],
                   (void *)(uintptr_t)c->x[6],
                   (void *)(uintptr_t)c->x[7]);
    c->x[0] = (uint64_t)(int64_t)r;
}

HLE_FUNC("time", hle_time) {
    time_t t = time(NULL);
    if (c->x[0]) ST64(c->x[0], (uint64_t)t);
    c->x[0] = (uint64_t)t;
}

HLE_FUNC("log2f", hle_log2f) {
    float x = 0.0f;
    uint32_t bits = (uint32_t)c->v[0];
    memcpy(&x, &bits, sizeof(x));
    float r = log2f(x);
    memcpy(&bits, &r, sizeof(bits));
    c->v[0] = (u128)bits;
}

HLE_FUNC("log10f", hle_log10f) {
    float x = 0.0f;
    uint32_t bits = (uint32_t)c->v[0];
    memcpy(&x, &bits, sizeof(x));
    float r = log10f(x);
    memcpy(&bits, &r, sizeof(bits));
    c->v[0] = (u128)bits;
}

extern uint64_t prism_game_ticks(uint64_t real_ticks);

HLE_FUNC("_ZN2nn2os20GetSystemTickOrderedEv", hle_get_sys_tick_ordered) {
    c->x[0] = prism_game_ticks(rt_ticks());
}

/* Save callee-saved AArch64 registers (x19..x30, sp) into guest jmp_buf so
 * Boehm GC (GC_with_callee_saves_pushed) scans live managed pointers in registers. */
HLE_FUNC("_setjmp", hle_setjmp) {
    uint64_t jb = c->x[0];
    if (jb) {
        for (int i = 0; i < 12; i++) ST64(jb + (uint64_t)i * 8ull, c->x[19 + i]);
        ST64(jb + 12ull * 8ull, c->sp);
    }
    c->x[0] = 0;
}

HLE_FUNC("setjmp", hle_setjmp_alias) { hle_setjmp(c); }

static int cmp_i32_asc(const void *a, const void *b) {
    int32_t x = *(const int32_t *)a, y = *(const int32_t *)b;
    return (x > y) - (x < y);
}

HLE_FUNC("_ZNSt3__16__sortIRNS_6__lessIiiEEPiEEvT0_S5_T_", hle_lcxx_sort_i32) {
    int32_t *first = (int32_t *)(uintptr_t)c->x[0];
    int32_t *last = (int32_t *)(uintptr_t)c->x[1];
    if (first && last && last > first) {
        qsort(first, (size_t)(last - first), sizeof(int32_t), cmp_i32_asc);
    }
}

HLE_FUNC("fopen", hle_fopen_log) {
    const char *path = (const char *)(uintptr_t)c->x[0];
    const char *mode = (const char *)(uintptr_t)c->x[1];
    char resolved[1024];
    if (path && !strncmp(path, "rom:/", 5)) {
        snprintf(resolved, sizeof(resolved), "%s/romfs/%s", g_game_dir, path + 5);
    } else if (path && !strncmp(path, "rom:", 4)) {
        snprintf(resolved, sizeof(resolved), "%s/romfs/%s", g_game_dir, path + 4);
    } else {
        c->x[0] = 0;
        return;
    }
    FILE *fp = fopen(resolved, mode ? mode : "rb");
    LOG("[libc] fopen(\"%s\", \"%s\") -> %s\n", path, mode ? mode : "", fp ? "ok" : "NULL");
    c->x[0] = (uint64_t)(uintptr_t)fp;
}

HLE_FUNC("fclose", hle_fclose) {
    FILE *fp = (FILE *)(uintptr_t)c->x[0];
    c->x[0] = fp ? (uint64_t)(int64_t)fclose(fp) : 0;
}

HLE_FUNC("fread", hle_fread) {
    void *ptr = (void *)(uintptr_t)c->x[0];
    size_t sz = (size_t)c->x[1], nm = (size_t)c->x[2];
    FILE *fp = (FILE *)(uintptr_t)c->x[3];
    c->x[0] = fp ? fread(ptr, sz, nm, fp) : 0;
}

HLE_FUNC("fgets", hle_fgets) {
    char *buf = (char *)(uintptr_t)c->x[0];
    int n = (int)c->x[1];
    FILE *fp = (FILE *)(uintptr_t)c->x[2];
    c->x[0] = (fp && buf) ? (uint64_t)(uintptr_t)fgets(buf, n, fp) : 0;
}

HLE_FUNC("fseek", hle_fseek) {
    FILE *fp = (FILE *)(uintptr_t)c->x[0];
    c->x[0] = fp ? (uint64_t)(int64_t)fseek(fp, (long)c->x[1], (int)c->x[2]) : (uint64_t)-1ll;
}

HLE_FUNC("ftell", hle_ftell) {
    FILE *fp = (FILE *)(uintptr_t)c->x[0];
    c->x[0] = fp ? (uint64_t)(int64_t)ftell(fp) : (uint64_t)-1ll;
}

/* ---- bsearch (calls guest comparator) ---- */
HLE_FUNC("bsearch", hle_bsearch) {
    uint64_t key = c->x[0];
    uint64_t base = c->x[1];
    size_t nmemb = (size_t)c->x[2];
    size_t size = (size_t)c->x[3];
    uint64_t cmp = c->x[4];
    if (!base || !nmemb || !size || !cmp) { c->x[0] = 0; return; }
    size_t lo = 0, hi = nmemb;
    Cpu saved = *c;
    while (lo < hi) {
        size_t mid = lo + (hi - lo) / 2;
        uint64_t elem = base + mid * size;
        c->x[0] = key;
        c->x[1] = elem;
        c->pc = cmp;
        rt_dispatch(c);
        int r = (int32_t)c->x[0];
        if (r == 0) {
            *c = saved;
            c->x[0] = elem;
            return;
        }
        if (r < 0) hi = mid;
        else lo = mid + 1;
    }
    *c = saved;
    c->x[0] = 0;
}

/* Indirect return in x8 on AAPCS64: operator+(const char *, const basic_string &) */
HLE_FUNC("_ZNSt3__1plIcNS_11char_traitsIcEENS_9allocatorIcEEEENS_12basic_stringIT_T0_T1_EEPKS6_RKS9_", hle_ls_op_plus_cstr) {
    LcxxStr *out = (LcxxStr *)(uintptr_t)c->x[8];
    const char *lhs = (const char *)(uintptr_t)c->x[0];
    const LcxxStr *rhs = (const LcxxStr *)(uintptr_t)c->x[1];
    memset(out, 0, sizeof(*out));
    ls_assign_mem(out, lhs, lhs ? strlen(lhs) : 0);
    ls_append_mem(out, ls_cdata(rhs), ls_size(rhs));
}
