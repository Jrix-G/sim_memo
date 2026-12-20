#define _GNU_SOURCE
#include "modele.h"
#include "instrument.h"
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/uio.h>

uint32_t now_ms;

static void *grow(void *p, int n, size_t sz) {
    if (n & (n - 1)) return p;
    p = realloc(p, (n ? 2 * (size_t)n : 1) * sz);
    if (!p) { perror("sim_memo"); exit(1); }
    return p;
}
/* Pages allouees par le noyau a la premiere ecriture : grand mais gratuit. */
static void *lazy(size_t n) {
    void *p = mmap(NULL, n, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
    if (p == MAP_FAILED) { perror("sim_memo: mmap"); exit(1); }
    return p;
}
/* Les petites zones (cadres de pile) passent par calloc : bien plus rapide. */
static void *buf_new(size_t n) {
    if (n > 1 << 16) return lazy(n);
    void *p = calloc(1, n);
    if (!p) { perror("sim_memo"); exit(1); }
    return p;
}
static void buf_free(void *p, size_t n) { if (n > 1 << 16) munmap(p, n); else free(p); }

static void zone_init(Zone *z, uint64_t lo, uint64_t size, int st) {
    *z = (Zone){.lo = lo, .size = size, .st = buf_new(size + 8), .data = buf_new(size + 8), .stamp = buf_new(size + 8)};
    if (st) memset(z->st, st, size);
}
static void zone_free(Zone *z) {
    if (!z->st) return;
    buf_free(z->st, z->size + 8); buf_free(z->data, z->size + 8); buf_free(z->stamp, z->size + 8);
    z->st = NULL;
}
static int zone_has(const Zone *z, uint64_t a) { return z->st && a >= z->lo && a - z->lo < z->size; }

static void zone_set(Zone *z, uint64_t a, uint64_t n, int st) {
    if (!zone_has(z, a)) return;
    uint64_t o = a - z->lo;
    if (n > z->size - o) n = z->size - o;
    memset(z->st + o, st, n);
}
static void zone_touch(Zone *z, uint64_t a, uint64_t n) {
    if (!zone_has(z, a) || !n) return;
    uint64_t o = a - z->lo;
    if (n > z->size - o) n = z->size - o;
    for (uint64_t i = o / 4; i <= (o + n - 1) / 4; i++) z->stamp[i] = now_ms;
}

void model_reset(Model *m, pid_t pid) {
    zone_free(&m->heap);
    if (m->owner) munmap(m->owner, HEAP_MAX / 4);
    for (int i = 0; i < m->nframes; i++) zone_free(&m->frames[i].z);
    for (int i = 0; i < m->nglobals; i++) zone_free(&m->globals[i].z);
    free(m->frames); free(m->globals); free(m->blocks);
    memset(m, 0, sizeof *m);
    m->pid = pid;
}

void model_log(Model *m, int type, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(m->log[m->nlog % LOG_N], sizeof m->log[0], fmt, ap);
    va_end(ap);
    m->log_type[m->nlog++ % LOG_N] = (uint8_t)type;
}
static void error(Model *m, const char *fmt, ...) {
    char b[160];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(b, sizeof b, fmt, ap);
    va_end(ap);
    if (!m->nerr++) snprintf(m->err, sizeof m->err, "ligne %d : %s", m->line, b);
    model_log(m, EV_CRASH, "L%-3d %s", m->line, b);
}

static Frame *frame_of(Model *m, uint64_t a) {
    for (int i = m->nframes - 1; i >= 0; i--)
        if (zone_has(&m->frames[i].z, a)) return &m->frames[i];
    return NULL;
}
/* VLA / alloca / arguments empiles : la pile descend sous la limite connue. */
static void frame_extend(Frame *f, uint64_t lo) {
    lo &= ~15ull;
    if (lo >= f->z.lo) return;
    Zone z;
    uint64_t d = f->z.lo - lo;
    zone_init(&z, lo, f->z.size + d, 0);
    memset(z.st, RESERVE, d);
    memcpy(z.st + d, f->z.st, f->z.size);
    memcpy(z.data + d, f->z.data, f->z.size);
    memcpy(z.stamp + d / 4, f->z.stamp, f->z.size);
    zone_free(&f->z);
    f->z = z;
}
static Zone *find_zone(Model *m, uint64_t a, uint16_t tid) {
    if (zone_has(&m->heap, a)) return &m->heap;
    Frame *f = frame_of(m, a);
    if (f) return &f->z;
    for (int i = 0; i < m->nglobals; i++)
        if (zone_has(&m->globals[i].z, a)) return &m->globals[i].z;
    for (int i = m->nframes - 1; i >= 0; i--)
        if (m->frames[i].tid == tid) {
            f = &m->frames[i];
            if (a < f->z.lo && f->z.lo - a < 8u << 20) { frame_extend(f, a); return &f->z; }
            break;
        }
    return NULL;
}

Block *model_block(Model *m, uint64_t a) {
    if (!zone_has(&m->heap, a)) return NULL;
    uint32_t i = m->owner[(a - m->heap.lo) / 16];
    return i ? &m->blocks[i - 1] : NULL;
}

static void block_label(Model *m, Block *b, char *out, size_t cap) {
    if (*b->name) snprintf(out, cap, "%s", b->name);
    else snprintf(out, cap, "bloc n°%d", (int)(b - m->blocks) + 1);
}
static void indexed(char *out, size_t cap, const char *base, uint64_t off, uint64_t total, unsigned size) {
    if (size && total > size && off % size == 0) snprintf(out, cap, "%s[%llu]", base, (unsigned long long)(off / size));
    else if (off) snprintf(out, cap, "%s + %llu o", base, (unsigned long long)off);
    else snprintf(out, cap, "%s", base);
}
void model_name(Model *m, uint64_t a, unsigned size, char *out, size_t cap) {
    char b[80];
    *out = 0;
    Block *bl = model_block(m, a);
    if (bl && a >= bl->addr && a < bl->addr + bl->size) {
        block_label(m, bl, b, sizeof b);
        indexed(out, cap, b, a - bl->addr, bl->size, size);
        return;
    }
    for (int i = 0; i < m->nglobals; i++)
        if (zone_has(&m->globals[i].z, a)) {
            indexed(out, cap, m->globals[i].name, a - m->globals[i].z.lo, m->globals[i].z.size, size);
            return;
        }
}
/* Nom vu depuis l'instruction qui fait l'acces (plus precis pour la pile). */
static void access_name(Model *m, const Site *s, uint64_t a, unsigned size, char *out, size_t cap) {
    char base[80];
    const char *arrow = strstr(s->name, "->");
    Block *bl = model_block(m, a);
    Frame *f = bl ? NULL : frame_of(m, a);
    if (bl && arrow && a >= bl->addr && a < bl->addr + bl->size) {
        block_label(m, bl, base, sizeof base);
        snprintf(out, cap, "%s%s", base, arrow);
        return;
    }
    if (f) {
        const char *br = strchr(s->name, '[');
        if (s->indexed && br && !strchr(br + 1, '[') && s->name[strlen(s->name) - 1] == ']') {
            uint64_t b = f->z.lo + f->z.size - 16 + (uint64_t)s->disp;
            snprintf(out, cap, "%.*s[%lld]", (int)(br - s->name), s->name, (long long)(int64_t)(a - b) / size);
        } else if (*s->name && *s->name != '*') snprintf(out, cap, "%s", s->name);
        else snprintf(out, cap, "pile de %s()", f->func);
        return;
    }
    model_name(m, a, size, out, cap);
    if (!*out && *s->name && *s->name != '*' && *s->name != '-') snprintf(out, cap, "%s", s->name);
    else if (!*out) snprintf(out, cap, "adresse 0x%llx", (unsigned long long)a);
}

static void value_text(int kind, unsigned size, uint64_t v, char *out, size_t cap) {
    float f; double d;
    memcpy(&f, &v, 4); memcpy(&d, &v, 8);
    if (kind == K_FLOAT) snprintf(out, cap, "%g", f);
    else if (kind == K_DOUBLE) snprintf(out, cap, "%g", d);
    else if (size == 1) {
        if (v >= 32 && v < 127) snprintf(out, cap, "%d '%c'", (int8_t)v, (char)v);
        else snprintf(out, cap, "%d", (int8_t)v);
    }
    else if (size == 2) snprintf(out, cap, "%d", (int16_t)v);
    else if (size == 4) snprintf(out, cap, "%d", (int32_t)v);
    else if (size == 8) {
        if (v >= 1u << 20 && v < 1ull << 47) snprintf(out, cap, "0x%llx", (unsigned long long)v);
        else snprintf(out, cap, "%lld", (long long)v);
    }
    else snprintf(out, cap, "...");
}

/* Un acces dans le tas doit tomber dans un bloc vivant. */
static void check_heap(Model *m, uint64_t a, unsigned size, const char *verb) {
    for (unsigned i = 0; i < size; i++) {
        if (!zone_has(&m->heap, a + i)) return;
        int st = ETAT(m->heap.st[a + i - m->heap.lo]);
        if (st == LIBERE) { error(m, "%s dans un bloc déjà libéré (free)", verb); return; }
        if (st == LIBRE || st == META) { error(m, "%s en dehors du bloc alloué", verb); return; }
    }
}

static void do_access(Model *m, const Event *e, const Site *s, unsigned size) {
    int write = e->type == EV_WRITE;
    Zone *z = find_zone(m, e->addr, e->tid);
    write ? m->writes++ : m->reads++;
    if (!z) return;                             /* constantes, argv... */
    if (z == &m->heap) {
        check_heap(m, e->addr, size, write ? "écriture" : "lecture");
        m->last_heap = e->addr - z->lo;
    } else if (frame_of(m, e->addr)) m->last_frame = (int)(frame_of(m, e->addr) - m->frames);

    uint64_t o = e->addr - z->lo, v[2] = {e->val, e->aux};
    int kind = size == 16 ? K_INT : s->kind;
    if (size == 8 && kind == K_INT && e->val >= 1u << 20 && e->val < 1ull << 47) kind = K_PTR;
    for (unsigned i = 0; i < size && i < 16 && o + i < z->size; i++) {
        int st = ETAT(z->st[o + i]);
        if (st == RESERVE) st = ECRIT;          /* lu : rempli par la libc (scanf...) */
        z->st[o + i] = (uint8_t)(st | kind << 4 | (write ? 0 : DERNIER_LU));
        z->data[o + i] = ((uint8_t *)v)[i];
    }
    zone_touch(z, e->addr, size);

    /* Un pointeur qui recoit l'adresse d'un bloc lui donne son nom. */
    Block *b;
    if (write && size == 8 && *s->name && *s->name != '*' && *s->name != '-'
        && (b = model_block(m, e->val)) && b->live && b->addr == e->val && !*b->name)
        snprintf(b->name, sizeof b->name, "%s", s->name);

    char name[96], val[48];
    access_name(m, s, e->addr, size, name, sizeof name);
    value_text(s->kind, size, e->val, val, sizeof val);
    model_log(m, e->type, write ? "L%-3d %s = %s" : "L%-3d lit %s (%s)", m->line, name, val);
}

static void do_bulk(Model *m, const Event *e) {
    Zone *z = find_zone(m, e->addr, e->tid);
    if (!z) return;
    uint64_t o = e->addr - z->lo, n = e->val;
    if (z == &m->heap) {
        check_heap(m, e->addr, 1, "écriture");
        if (n > 1) check_heap(m, e->addr + n - 1, 1, "écriture");
        m->last_heap = o;
    }
    if (n > z->size - o) n = z->size - o;
    struct iovec l = {z->data + o, n}, r = {(void *)e->addr, n};
    process_vm_readv(m->pid, &l, 1, &r, 1, 0);
    for (uint64_t i = 0; i < n; i++)
        if (ETAT(z->st[o + i]) != META || z != &m->heap) z->st[o + i] = ECRIT;
    zone_touch(z, e->addr, n);
    m->writes++;
    char name[96];
    model_name(m, e->addr, 0, name, sizeof name);
    model_log(m, EV_WRITE, "L%-3d écrit %llu octets dans %s", m->line, (unsigned long long)n, *name ? name : "la pile");
}

static Block *do_alloc(Model *m, uint64_t a, uint64_t size, uint64_t usable, int st) {
    Zone *h = &m->heap;
    if (!zone_has(h, a) || a < h->lo + 8) return NULL;
    uint64_t o = a - h->lo;
    if (usable > h->size - o) usable = h->size - o;
    m->blocks = grow(m->blocks, m->nblocks, sizeof *m->blocks);
    Block *b = &m->blocks[m->nblocks++];
    *b = (Block){.addr = a, .size = size, .usable = usable, .line = m->line, .live = 1};
    zone_set(h, a - 8, 8, META);                        /* en-tete de malloc */
    zone_set(h, a, usable, META);
    zone_set(h, a, size, st);
    zone_touch(h, a, size);
    for (uint64_t i = o / 16; i <= (o + (usable ? usable - 1 : 0)) / 16; i++) m->owner[i] = (uint32_t)m->nblocks;
    if (o + usable > m->heap_top) m->heap_top = o + usable;
    m->last_heap = o;
    m->live_bytes += size; m->live_blocks++;
    if (m->live_bytes > m->peak_bytes) m->peak_bytes = m->live_bytes;
    return b;
}
static void do_free(Model *m, Block *b) {
    b->live = 0;
    zone_set(&m->heap, b->addr - 8, b->usable + 8, LIBERE);
    zone_touch(&m->heap, b->addr, b->usable);
    m->live_bytes -= b->size; m->live_blocks--;
    m->last_heap = b->addr - m->heap.lo;
}

static void pop_frame(Model *m, int i) {
    zone_free(&m->frames[i].z);
    memmove(m->frames + i, m->frames + i + 1, (size_t)(m->nframes - i - 1) * sizeof *m->frames);
    m->nframes--;
    m->last_frame = m->nframes - 1;
}

void model_apply(Model *m, const Event *e, uint64_t heap_base) {
    static const Site none;
    uint32_t id = e->site >> 8;
    const Site *s = id < (uint32_t)nsites ? &sites[id] : &none;
    if (s->line) m->line = s->line;
    if (!m->heap.st) {
        zone_init(&m->heap, heap_base, HEAP_MAX, 0);
        m->owner = lazy(HEAP_MAX / 4);
    }
    char name[80];
    Block *b;

    switch (e->type) {
    case EV_READ: case EV_WRITE: do_access(m, e, s, e->site & 255); break;
    case EV_BULK: do_bulk(m, e); break;

    case EV_ALLOC:
        m->allocs++;
        if (do_alloc(m, e->addr, e->val, e->aux, e->zero ? ECRIT : RESERVE)) {
            if (e->zero) memset(m->heap.data + (e->addr - m->heap.lo), 0, e->val);
        }
        model_log(m, EV_ALLOC, "L%-3d %s(%llu octets)", m->line, e->zero ? "calloc" : "malloc", (unsigned long long)e->val);
        break;

    case EV_FREE:
        m->frees++;
        b = model_block(m, e->addr);
        if (!b || b->addr != e->addr) { error(m, "free() d'une adresse jamais allouée"); break; }
        if (!b->live) { error(m, "double free() du même bloc"); break; }
        block_label(m, b, name, sizeof name);
        do_free(m, b);
        model_log(m, EV_FREE, "L%-3d free(%s) : %llu octets rendus", m->line, name, (unsigned long long)b->size);
        break;

    case EV_REALLOC: {
        b = model_block(m, e->aux);
        m->allocs++; m->frees++;
        if (!b) { do_alloc(m, e->addr, e->val, e->val, ECRIT); break; }
        Block old = *b;
        uint64_t keep = old.size < e->val ? old.size : e->val;
        uint64_t so = old.addr - m->heap.lo, d = e->addr - m->heap.lo;
        if (d + keep > HEAP_MAX) break;
        uint8_t *st = malloc(keep + 1), *da = malloc(keep + 1);
        if (!st || !da) { perror("sim_memo"); exit(1); }
        memcpy(st, m->heap.st + so, keep); memcpy(da, m->heap.data + so, keep);
        block_label(m, b, name, sizeof name);
        do_free(m, b);
        /* malloc_usable_size est inconnu ici : taille de bloc glibc, multiple de 16. */
        uint64_t us = e->val <= 24 ? 24 : ((e->val + 8 + 15) & ~15ull) - 8;
        uint64_t top = m->peak_bytes;
        b = do_alloc(m, e->addr, e->val, us, RESERVE);
        if (b) {
            if (top >= m->live_bytes) m->peak_bytes = top;
            memcpy(m->heap.st + d, st, keep); memcpy(m->heap.data + d, da, keep);
            snprintf(b->name, sizeof b->name, "%s", old.name);
        }
        free(st); free(da);
        model_log(m, EV_REALLOC, "L%-3d realloc(%s) : %llu -> %llu o%s", m->line, name,
                  (unsigned long long)old.size, (unsigned long long)e->val, old.addr != e->addr ? ", DÉPLACÉ" : "");
        break; }

    case EV_ENTER: {
        for (int i = m->nframes - 1; i >= 0; i--) {     /* cadres perdus (longjmp) */
            if (m->frames[i].tid != e->tid) continue;
            Zone *z = &m->frames[i].z;
            if (z->lo + z->size > e->addr) {            /* l'appelant est plus haut */
                if (z->lo > e->addr && z->lo - e->addr <= 512) frame_extend(&m->frames[i], e->addr);
                break;
            }
            pop_frame(m, i);
        }
        if (e->addr <= e->aux || e->addr - e->aux > 1ull << 30) break;
        m->frames = grow(m->frames, m->nframes, sizeof *m->frames);
        Frame *f = &m->frames[m->nframes++];
        memset(f, 0, sizeof *f);
        zone_init(&f->z, e->aux, e->addr - e->aux, RESERVE);
        zone_set(&f->z, e->addr - 16, 16, META);        /* rbp + adresse de retour */
        f->tid = e->tid;
        snprintf(f->func, sizeof f->func, "%s", s->func);
        m->last_frame = m->nframes - 1;
        model_log(m, EV_ENTER, "L%-3d appel de %s()", m->line, s->func);
        break; }

    case EV_LEAVE:
        for (int i = m->nframes - 1; i >= 0; i--)
            if (m->frames[i].tid == e->tid) {
                /* main() reste affiche : son cadre est l'etat final. */
                if (i > 0) pop_frame(m, i);
                break;
            }
        model_log(m, EV_LEAVE, "L%-3d fin de %s()", m->line, s->func);
        break;

    case EV_GLOBAL: {
        m->globals = grow(m->globals, m->nglobals, sizeof *m->globals);
        Global *g = &m->globals[m->nglobals++];
        zone_init(&g->z, e->addr, e->val, ECRIT);
        snprintf(g->name, sizeof g->name, "%s", e->aux < (uint64_t)ngnames ? gnames[e->aux].name : "?");
        struct iovec l = {g->z.data, e->val}, r = {(void *)e->addr, e->val};
        process_vm_readv(m->pid, &l, 1, &r, 1, 0);
        break; }

    case EV_EXIT:
        m->ended = 1;
        if (m->live_blocks)
            model_log(m, EV_CRASH, "Fuite : %llu bloc(s) jamais libéré(s), %llu octets",
                      (unsigned long long)m->live_blocks, (unsigned long long)m->live_bytes);
        else model_log(m, EV_EXIT, "Fin : toute la mémoire a été libérée");
        break;

    case EV_CRASH:
        m->ended = 1; m->crashed = (int)e->val;
        if (m->crashed == SIGSEGV || m->crashed == SIGBUS)
            error(m, "%s à l'adresse 0x%llx", e->addr < 4096 ? "pointeur NULL, plantage" : "plantage (segfault)",
                  (unsigned long long)e->addr);
        else error(m, "plantage : %s", strsignal(m->crashed));
        break;
    }
}
