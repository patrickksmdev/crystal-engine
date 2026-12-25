#pragma once
#include <setjmp.h>
#include <stdint.h>
#include "cpu.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    uint64_t start;
    uint64_t end;
    uint64_t lp;
    int32_t  sel;
    uint32_t _pad;
    uint64_t tinfo;
} EhSite;

typedef struct EhFrame {
    struct EhFrame *prev;
    jmp_buf jb;
    Cpu saved;
    uint64_t site;
    uint64_t fn_addr;
} EhFrame;

void eh_push(EhFrame *f);
void eh_pop(EhFrame *f);
EhFrame *eh_top(void);
uint64_t eh_cur_exc(void);
uint64_t eh_cur_sel(void);
uint64_t eh_cur_lp(void);
void eh_register_sites(const EhSite *sites, uint64_t count);

#ifdef __cplusplus
}
#endif
