#include "hle.h"
#include "hle_eh.h"
#include <execinfo.h>
#include <stdlib.h>
#include <string.h>

extern void *hle_guest_alloc(size_t sz, size_t align);

/* Optional per-module EH site table (registered from main_eh.c via constructor or explicit call). */
static const EhSite *g_eh_sites = NULL;
static uint64_t g_eh_site_count = 0;

void eh_register_sites(const EhSite *sites, uint64_t count) {
    g_eh_sites = sites;
    g_eh_site_count = count;
    LOG("[eh] registered %llu landing-pad call sites\n", (unsigned long long)count);
}

static _Thread_local EhFrame *g_eh_top = NULL;
static _Thread_local uint64_t g_eh_exc = 0;
static _Thread_local uint64_t g_eh_sel = 0;
static _Thread_local uint64_t g_eh_lp = 0;
static _Thread_local uint64_t g_catch_stack[64];
static _Thread_local int g_catch_sp = 0;

void eh_push(EhFrame *f) {
    f->prev = g_eh_top;
    f->site = 0;
    g_eh_top = f;
}

void eh_pop(EhFrame *f) {
    if (g_eh_top == f) {
        g_eh_top = f->prev;
    } else {
        /* Defensive unlink if nested frames exited abnormally */
        EhFrame *cur = g_eh_top;
        while (cur && cur->prev != f) cur = cur->prev;
        if (cur) cur->prev = f->prev;
    }
}

EhFrame *eh_top(void) { return g_eh_top; }
uint64_t eh_cur_exc(void) { return g_eh_exc; }
uint64_t eh_cur_sel(void) { return g_eh_sel; }
uint64_t eh_cur_lp(void) { return g_eh_lp; }

/* Binary search for the call site containing `pc`. */
static const EhSite *eh_find_site(uint64_t pc) {
    if (!g_eh_sites || g_eh_site_count == 0) return NULL;
    uint64_t lo = 0, hi = g_eh_site_count;
    while (lo < hi) {
        uint64_t mid = lo + (hi - lo) / 2;
        if (g_eh_sites[mid].end <= pc) lo = mid + 1;
        else if (g_eh_sites[mid].start > pc) hi = mid;
        else return &g_eh_sites[mid];
    }
    return NULL;
}

static _Thread_local uint64_t g_last_throw_exc = 0;
static _Thread_local uint64_t g_last_throw_obj = 0;
static _Thread_local void *g_last_throw_bt[24];
static _Thread_local int g_last_throw_bt_n = 0;

/* Published right before FATAL() so the async-signal-safe crash reporter can include
 * the IL2CPP exception class, message, and original throw backtrace in crash_*.log. */
static char g_fatal_exc_class[128];
static char g_fatal_exc_msg[256];
static void *g_fatal_exc_bt[24];
static int g_fatal_exc_bt_n = 0;

void eh_get_fatal_info(const char **out_class, const char **out_msg, void *const **out_bt, int *out_bt_n) {
    if (out_class) *out_class = g_fatal_exc_class[0] ? g_fatal_exc_class : NULL;
    if (out_msg) *out_msg = g_fatal_exc_msg[0] ? g_fatal_exc_msg : NULL;
    if (out_bt) *out_bt = g_fatal_exc_bt;
    if (out_bt_n) *out_bt_n = g_fatal_exc_bt_n;
}

static void eh_format_il2cpp_exc(uint64_t exc, const char **out_class, char *out_msg, size_t msg_cap) {
    *out_class = "?";
    out_msg[0] = '\0';
    if (exc < GUEST_LO || exc >= GUEST_LO + GUEST_SIZE) return;
    uint64_t il2cpp_exc = LD64(exc);
    if (il2cpp_exc < GUEST_LO || il2cpp_exc >= GUEST_LO + GUEST_SIZE) return;
    uint64_t klass = LD64(il2cpp_exc);
    if (klass >= GUEST_LO && klass < GUEST_LO + GUEST_SIZE) {
        uint64_t name_ptr = LD64(klass + 0x10);
        if (name_ptr >= GUEST_LO && name_ptr < GUEST_LO + GUEST_SIZE) {
            *out_class = (const char *)(uintptr_t)name_ptr;
        }
    }
    uint64_t msg_ptr = LD64(il2cpp_exc + 0x20);
    if (msg_ptr >= GUEST_LO && msg_ptr < GUEST_LO + GUEST_SIZE) {
        int32_t len = (int32_t)LD32(msg_ptr + 0x10);
        if (len > 0 && len < 1024) {
            int n = len < (int)(msg_cap - 1) ? len : (int)(msg_cap - 1);
            for (int i = 0; i < n; i++) {
                uint16_t ch = LD16(msg_ptr + 0x14 + (uint64_t)i * 2);
                out_msg[i] = (ch >= 0x20 && ch < 0x7f) ? (char)ch : '?';
            }
            out_msg[n] = '\0';
        }
    }
}

static void eh_log_exc(uint64_t exc, bool is_new_throw) {
    uint64_t obj = (exc >= 0x10000ull && !(exc & 7ull)) ? *(uint64_t *)(uintptr_t)exc : 0;
    if (is_new_throw && (obj == 0 || obj != g_last_throw_obj)) {
        g_last_throw_exc = exc;
        g_last_throw_obj = obj;
        g_last_throw_bt_n = backtrace(g_last_throw_bt, 24);
    }
    static int log_cnt = 0;
    if (log_cnt++ < 25) {
        const char *kname = "?";
        char msg[192];
        eh_format_il2cpp_exc(exc, &kname, msg, sizeof(msg));
        LOG("[eh] throw %s: %s (exc=0x%llx)\n", kname, msg, (unsigned long long)exc);
    }
}

static void eh_raise(uint64_t exc, uint64_t tinfo, bool skip_top, bool is_new_throw) {
    (void)tinfo;
    eh_log_exc(exc, is_new_throw);
    EhFrame *f = skip_top && g_eh_top ? g_eh_top->prev : g_eh_top;
    while (f) {
        const EhSite *s = f->site ? eh_find_site(f->site) : NULL;
        if (s) {
            g_eh_exc = exc;
            g_eh_sel = (uint64_t)(int64_t)s->sel;
            g_eh_lp = s->lp;
            g_eh_top = f;
            /* Clear site upon entering the landing pad so an un-instrumented
             * throw/rethrow inside catch/finally unwinds to the outer frame
             * instead of infinitely re-catching itself and exhausting HLE_HEAP. */
            f->site = 0;
            longjmp(f->jb, 1);
        }
        f = f->prev;
    }
    const char *kname = "?";
    char msg[256];
    eh_format_il2cpp_exc(exc, &kname, msg, sizeof(msg));
    snprintf(g_fatal_exc_class, sizeof(g_fatal_exc_class), "%s", kname ? kname : "?");
    snprintf(g_fatal_exc_msg, sizeof(g_fatal_exc_msg), "%s", msg);
    g_fatal_exc_bt_n = 0;
    LOG("[eh] FATAL exception class=%s msg=\"%s\" exc=0x%llx tinfo=0x%llx\n",
        kname, msg, (unsigned long long)exc, (unsigned long long)tinfo);
    uint64_t obj = (exc >= 0x10000ull && !(exc & 7ull)) ? *(uint64_t *)(uintptr_t)exc : 0;
    if ((g_last_throw_exc == exc || (obj != 0 && obj == g_last_throw_obj)) && g_last_throw_bt_n > 0) {
        int n = g_last_throw_bt_n < 24 ? g_last_throw_bt_n : 24;
        memcpy(g_fatal_exc_bt, g_last_throw_bt, (size_t)n * sizeof(void *));
        g_fatal_exc_bt_n = n;
        char **syms = backtrace_symbols(g_last_throw_bt, g_last_throw_bt_n);
        if (syms) {
            LOG("[eh] original throw backtrace:\n");
            for (int i = 0; i < g_last_throw_bt_n; i++) {
                LOG("[eh]   %s\n", syms[i]);
            }
            free(syms);
        }
    }
    FATAL("uncaught guest C++ exception exc=0x%llx tinfo=0x%llx\n",
          (unsigned long long)exc, (unsigned long long)tinfo);
}

HLE_FUNC("__cxa_allocate_exception", hle_cxa_alloc_exc) {
    size_t sz = (size_t)c->x[0];
    uint8_t *p = (uint8_t *)hle_guest_alloc(sz + 128, 16);
    memset(p, 0, sz + 128);
    c->x[0] = (uint64_t)(uintptr_t)(p + 128);
}

HLE_FUNC("__cxa_free_exception", hle_cxa_free_exc) { (void)c; }

HLE_FUNC("__cxa_throw", hle_cxa_throw) {
    eh_raise(c->x[0], c->x[1], false, true);
}

HLE_FUNC("__cxa_rethrow", hle_cxa_rethrow) {
    uint64_t exc = g_catch_sp > 0 ? g_catch_stack[g_catch_sp - 1] : g_eh_exc;
    eh_raise(exc, 0, false, false);
}

HLE_FUNC("__cxa_begin_catch", hle_cxa_begin_catch) {
    uint64_t exc = c->x[0];
    if (g_catch_sp < 64) g_catch_stack[g_catch_sp++] = exc;
    /* In IL2CPP, __cxa_begin_catch returns the thrown object pointer directly. */
    c->x[0] = exc;
}

HLE_FUNC("__cxa_end_catch", hle_cxa_end_catch) {
    (void)c;
    if (g_catch_sp > 0) g_catch_sp--;
}

HLE_FUNC("_Unwind_Resume", hle_unwind_resume) {
    uint64_t exc = c->x[0] ? c->x[0] : g_eh_exc;
    eh_raise(exc, 0, true, false);
}
