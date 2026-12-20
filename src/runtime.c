/* Lie au programme observe : recoit les sondes inserees par instrument.c,
 * remplace malloc & co, et envoie le tout a la fenetre via memoire partagee.
 * Le programme est bloque tant que la fenetre n'autorise pas la suite. */
#define _GNU_SOURCE
#include "protocole.h"
#include <errno.h>
#include <malloc.h>
#include <pthread.h>
#include <signal.h>
#include <stdarg.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>

extern void *__libc_malloc(size_t), *__libc_calloc(size_t, size_t);
extern void *__libc_realloc(void *, size_t), *__libc_memalign(size_t, size_t);
extern void __libc_free(void *);

/* Ecrits directement par le code assembleur insere. */
__thread uint64_t __sm_addr, __sm_save, __sm_start;
__thread uint32_t __sm_site;

static Shared *sh;
static atomic_flag lock = ATOMIC_FLAG_INIT;
static __thread int busy;
static __thread uint16_t tid;
static _Atomic uint16_t next_tid = 1;

static void pause_court(void) {
    struct timespec ts = {0, 200000};
    nanosleep(&ts, NULL);
}

static void emit(int type, uint64_t addr, uint64_t val, uint64_t aux, uint32_t site, int zero) {
    if (!sh || busy) return;
    int err = errno;
    busy = 1;
    if (!tid) tid = atomic_fetch_add(&next_tid, 1);
    while (atomic_flag_test_and_set_explicit(&lock, memory_order_acquire)) pause_court();
    uint64_t h = atomic_load_explicit(&sh->head, memory_order_relaxed);
    for (int spin = 0; h >= atomic_load(&sh->allowed) || h - atomic_load(&sh->tail) >= RING_N; spin++)
        if (spin > 200) pause_court();
    Event *e = &sh->ring[h & (RING_N - 1)];
    e->type = type; e->addr = addr; e->val = val; e->aux = aux;
    e->site = site; e->tid = tid; e->zero = zero;
    atomic_store_explicit(&sh->head, h + 1, memory_order_release);
    atomic_flag_clear_explicit(&lock, memory_order_release);
    busy = 0;
    errno = err;
}

static void attendre_affichage(void) {
    while (atomic_load(&sh->tail) < atomic_load(&sh->head)) pause_court();
}

/* ---- sondes ---------------------------------------------------------- */
__attribute__((used)) void __sm_hook(uint64_t rbp, uint64_t rsp, int kind) {
    if (!sh || busy) return;
    uint32_t site = __sm_site, n = site & 255;
    uint64_t a = __sm_addr, v[2] = {0, 0};
    switch (kind) {
    case EV_READ: case EV_WRITE: {
        const volatile unsigned char *p = (const volatile unsigned char *)a;
        for (uint32_t i = 0; i < n && i < 16; i++) ((unsigned char *)v)[i] = p[i];
        emit(kind, a, v[0], v[1], site, 0);
        break; }
    case EV_STRING: emit(EV_BULK, __sm_start, a - __sm_start, 0, site, 0); break;
    case EV_ENTER:  emit(kind, rbp + 16, 0, rsp, site, 0); break;
    case EV_LEAVE:  emit(kind, rbp + 16, 0, 0, site, 0); break;
    }
}

#define STR_(x) #x
#define SONDE(nom, kind) \
    ".globl " nom "\n" nom ":\n pushfq\n pushq %rax\n movl $" STR_(kind) ", %eax\n jmp __sm_commun\n"
/* Sauve TOUS les registres : le programme ne doit rien remarquer. */
__asm__(".text\n"
    SONDE("__sm_rd", 1) SONDE("__sm_wr", 2) SONDE("__sm_st", 3) SONDE("__sm_en", 4) SONDE("__sm_lv", 5)
    "__sm_commun:\n cld\n"
    " pushq %rcx\n pushq %rdx\n pushq %rsi\n pushq %rdi\n pushq %r8\n pushq %r9\n"
    " pushq %r10\n pushq %r11\n pushq %rbx\n"
    " movq %rsp, %rbx\n movq %rbp, %rdi\n leaq 96(%rsp), %rsi\n movl %eax, %edx\n"
    " subq $512, %rsp\n andq $-16, %rsp\n fxsave64 (%rsp)\n"
    " call __sm_hook\n"
    " fxrstor64 (%rsp)\n movq %rbx, %rsp\n"
    " popq %rbx\n popq %r11\n popq %r10\n popq %r9\n popq %r8\n popq %rdi\n popq %rsi\n"
    " popq %rdx\n popq %rcx\n popq %rax\n popfq\n ret\n");

/* ---- allocations ------------------------------------------------------ */
/* La taille exploitable voyage dans aux : l'ecart avec la taille demandee est
 * du bourrage que malloc garde pour lui. */
void *malloc(size_t n) {
    void *p = __libc_malloc(n);
    if (p) emit(EV_ALLOC, (uint64_t)p, n, malloc_usable_size(p), __sm_site, 0);
    return p;
}
void *calloc(size_t a, size_t b) {
    void *p = __libc_calloc(a, b);
    if (p) emit(EV_ALLOC, (uint64_t)p, a * b, malloc_usable_size(p), __sm_site, 1);
    return p;
}
void free(void *p) {
    if (p) emit(EV_FREE, (uint64_t)p, 0, 0, __sm_site, 0);
    __libc_free(p);
}
void *realloc(void *old, size_t n) {
    if (!old) return malloc(n);
    if (!n) { free(old); return NULL; }
    void *p = __libc_realloc(old, n);
    if (p) {
        emit(EV_REALLOC, (uint64_t)p, n, (uint64_t)old, __sm_site, 0);
    }
    return p;
}
void *memalign(size_t al, size_t n) {
    void *p = __libc_memalign(al, n);
    if (p) emit(EV_ALLOC, (uint64_t)p, n, malloc_usable_size(p), __sm_site, 0);
    return p;
}
void *aligned_alloc(size_t al, size_t n) { return memalign(al, n); }
int posix_memalign(void **out, size_t al, size_t n) {
    void *p = memalign(al, n);
    if (!p) return ENOMEM;
    *out = p;
    return 0;
}

/* ---- fonctions de la libc qui ecrivent en bloc (ld --wrap) ------------- */
static void bulk(const void *d, size_t n) {
    if (n) emit(EV_BULK, (uint64_t)d, n, 0, __sm_site, 0);
}
#define REAL(r, f, ...) extern r __real_##f(__VA_ARGS__); r __wrap_##f(__VA_ARGS__)
REAL(void *, memset, void *d, int c, size_t n)          { __real_memset(d, c, n); bulk(d, n); return d; }
REAL(void *, memcpy, void *d, const void *s, size_t n)  { __real_memcpy(d, s, n); bulk(d, n); return d; }
REAL(void *, memmove, void *d, const void *s, size_t n) { __real_memmove(d, s, n); bulk(d, n); return d; }
REAL(char *, strcpy, char *d, const char *s)            { __real_strcpy(d, s); bulk(d, strlen(d) + 1); return d; }
REAL(char *, strncpy, char *d, const char *s, size_t n) { __real_strncpy(d, s, n); bulk(d, n); return d; }
REAL(char *, strcat, char *d, const char *s) {
    size_t l = strlen(d); __real_strcat(d, s); bulk(d + l, strlen(d + l) + 1); return d; }
REAL(char *, strncat, char *d, const char *s, size_t n) {
    size_t l = strlen(d); __real_strncat(d, s, n); bulk(d + l, strlen(d + l) + 1); return d; }
REAL(char *, fgets, char *d, int n, FILE *f) {
    char *r = __real_fgets(d, n, f); if (r) bulk(d, strlen(d) + 1); return r; }
REAL(size_t, fread, void *d, size_t s, size_t n, FILE *f) {
    size_t r = __real_fread(d, s, n, f); bulk(d, r * s); return r; }
REAL(ssize_t, read, int fd, void *d, size_t n) {
    ssize_t r = __real_read(fd, d, n); if (r > 0) bulk(d, r); return r; }
int __wrap_sprintf(char *d, const char *f, ...) {
    va_list ap; va_start(ap, f); int r = vsprintf(d, f, ap); va_end(ap);
    if (r >= 0) bulk(d, r + 1);
    return r;
}
int __wrap_snprintf(char *d, size_t n, const char *f, ...) {
    va_list ap; va_start(ap, f); int r = vsnprintf(d, n, f, ap); va_end(ap);
    if (r >= 0 && n) bulk(d, (size_t)r + 1 < n ? (size_t)r + 1 : n);
    return r;
}

/* ---- demarrage / fin ---------------------------------------------------- */
typedef struct { uint64_t addr, size, idx; } Global;
extern Global __start_sm_globals[] __attribute__((weak)), __stop_sm_globals[] __attribute__((weak));

static void crash(int sig, siginfo_t *si, void *ctx) {
    (void)ctx;
    busy = 0;
    emit(EV_CRASH, sig == SIGSEGV || sig == SIGBUS ? (uint64_t)si->si_addr : 0, sig, 0, __sm_site, 0);
    attendre_affichage();
    signal(sig, SIG_DFL);
    raise(sig);
}

static void dans_fork(void) { sh = NULL; }   /* on n'observe pas les enfants */

__attribute__((constructor(101))) static void debut(void) {
    static char tampon_out[BUFSIZ], tampon_in[BUFSIZ], pile_secours[65536];
    const char *s = getenv(ENV_FD);
    if (!s) return;
    int fd = 0;                 /* pas d'atoi : il exigerait la glibc 2.38 */
    while (*s) fd = fd * 10 + (*s++ - '0');
    Shared *m = mmap(NULL, sizeof *m, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    close(fd);
    unsetenv(ENV_FD);
    if (m == MAP_FAILED) return;

    /* Tout le tas au meme endroit, et sans les tampons internes de stdio. */
    mallopt(M_MMAP_MAX, 0);
    mallopt(M_ARENA_MAX, 1);
    setvbuf(stdout, tampon_out, isatty(1) ? _IOLBF : _IOFBF, sizeof tampon_out);
    setvbuf(stdin, tampon_in, isatty(0) ? _IOLBF : _IOFBF, sizeof tampon_in);
    void *p = __libc_malloc(24);
    m->heap_base = (uint64_t)p - 16;
    __libc_free(p);

    stack_t ss = {.ss_sp = pile_secours, .ss_size = sizeof pile_secours};
    sigaltstack(&ss, NULL);
    struct sigaction sa = {0};
    sa.sa_sigaction = crash;
    sa.sa_flags = SA_SIGINFO | SA_ONSTACK;
    int sigs[] = {SIGSEGV, SIGBUS, SIGFPE, SIGILL, SIGABRT};
    for (int i = 0; i < 5; i++) sigaction(sigs[i], &sa, NULL);
    pthread_atfork(NULL, NULL, dans_fork);

    sh = m;
    for (Global *g = __start_sm_globals; g < __stop_sm_globals; g++)
        emit(EV_GLOBAL, g->addr, g->size, g->idx, 0, 0);
}

__attribute__((destructor(101))) static void fin(void) {
    if (!sh) return;
    emit(EV_EXIT, 0, 0, 0, __sm_site, 0);
    attendre_affichage();
    sh = NULL;
}
