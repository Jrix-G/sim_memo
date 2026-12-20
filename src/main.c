/* sim_memo : montre dans une fenetre la memoire d'un programme C qui tourne. */
#define _GNU_SOURCE
#include "gfx.h"
#include "instrument.h"
#include "modele.h"
#include <X11/keysym.h>
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/prctl.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

/* ======================= compilation et lancement ======================= */

__asm__(".section .rodata\n.globl rt_obj\n.globl rt_end\nrt_obj:\n.incbin "
        "\"build/runtime.o\"\nrt_end:\n.text\n");
extern const char rt_obj[], rt_end[];

static char tmpdir[] = "/tmp/sim_memo.XXXXXX";
static char path_s[64], path_si[64], path_rt[64], path_exe[64];
static Shared *sh;
static int shfd;
static Model M;
static int status_known, status;

static void cleanup(void) {
  unlink(path_s);
  unlink(path_si);
  unlink(path_rt);
  unlink(path_exe);
  rmdir(tmpdir);
}
static int run(char *const argv[]) {
  pid_t p = fork();
  if (p < 0)
    return -1;
  if (!p) {
    execvp(argv[0], argv);
    perror(argv[0]);
    _exit(127);
  }
  int st;
  while (waitpid(p, &st, 0) < 0)
    if (errno != EINTR)
      return -1;
  return WIFEXITED(st) ? WEXITSTATUS(st) : -1;
}

static int build(const char *src) {
  if (!mkdtemp(tmpdir)) {
    perror("sim_memo: /tmp");
    return -1;
  }
  snprintf(path_s, sizeof path_s, "%s/p.s", tmpdir);
  snprintf(path_si, sizeof path_si, "%s/p_sondes.s", tmpdir);
  snprintf(path_rt, sizeof path_rt, "%s/runtime.o", tmpdir);
  snprintf(path_exe, sizeof path_exe, "%s/prog", tmpdir);
  atexit(cleanup);

  FILE *f = fopen(path_rt, "wb");
  if (!f) {
    perror(path_rt);
    return -1;
  }
  fwrite(rt_obj, 1, (size_t)(rt_end - rt_obj), f);
  if (fclose(f)) {
    perror(path_rt);
    return -1;
  }

  char *cc[] = {"gcc",
                "-S",
                "-O0",
                "-g1",
                "-Wall",
                "-fverbose-asm",
                "-fno-builtin",
                "-fno-pie",
                "-mno-red-zone",
                "-fno-jump-tables",
                "-fcf-protection=none",
                "-fno-stack-protector",
                "-fno-stack-clash-protection",
                "-fno-omit-frame-pointer",
                (char *)src,
                "-o",
                path_s,
                NULL};
  if (run(cc)) {
    fprintf(stderr, "sim_memo : la compilation de %s a échoué.\n", src);
    return -1;
  }
  if (instrumenter(path_s, path_si, src))
    return -1;

#define W(f) "-Wl,--wrap=" #f
  char *ld[] = {"gcc",      "-no-pie", path_si,    path_rt,    "-o",
                path_exe,   W(memset), W(memcpy),  W(memmove), W(strcpy),
                W(strncpy), W(strcat), W(strncat), W(sprintf), W(snprintf),
                W(fgets),   W(fread),  W(read),    "-lm",      "-lpthread",
                NULL};
  if (run(ld)) {
    fprintf(stderr, "sim_memo : l'édition de liens a échoué.\n");
    return -1;
  }
  return 0;
}

static void stop(void) {
  if (M.pid > 0 && !status_known) {
    kill(M.pid, SIGKILL);
    waitpid(M.pid, NULL, 0);
  }
  status_known = 1;
}
static int start(char **argv) {
  sh->head = sh->tail = sh->allowed = 0;
  fflush(NULL);
  pid_t parent = getpid(), p = fork();
  if (p < 0) {
    perror("fork");
    return -1;
  }
  if (!p) {
    char b[16];
    snprintf(b, sizeof b, "%d", shfd);
    setenv(ENV_FD, b, 1);
    fcntl(shfd, F_SETFD, 0);
    prctl(PR_SET_PDEATHSIG, SIGKILL);
    if (getppid() != parent)
      _exit(1);
    signal(SIGINT, SIG_DFL);
    execv(path_exe, argv);
    perror("exec");
    _exit(127);
  }
  model_reset(&M, p);
  status_known = 0;
  return 0;
}

/* ================================ source ================================ */

static char **src_lines;
static int nsrc;
static void load_source(const char *path) {
  FILE *f = fopen(path, "r");
  char *l = NULL;
  size_t cap = 0;
  while (f && getline(&l, &cap, f) > 0) {
    l[strcspn(l, "\r\n")] = 0;
    char *d = malloc(strlen(l) * 4 + 1), *o = d;
    for (char *c = l; *c; c++)
      if (*c == '\t')
        do
          *o++ = ' ';
        while ((o - d) % 4);
      else
        *o++ = *c;
    *o = 0;
    src_lines = realloc(src_lines, (size_t)(nsrc + 1) * sizeof *src_lines);
    src_lines[nsrc++] = d;
  }
  free(l);
  if (f)
    fclose(f);
}

/* ============================== affichage =============================== */

#define BG 0x14171c
#define PANEL 0x1c2027
#define PANEL2 0x262b34
#define TXT 0xdde2ea
#define DIM 0x8d97a5
#define ACCENT 0x5aa9ff
static const Color COL[] = {[LIBRE] = 0x1c6b3c,
                            [RESERVE] = 0xd99a2b,
                            [ECRIT] = 0xcf3a3a,
                            [META] = 0x555e6c,
                            [LIBERE] = 0x46a56d};
static const struct {
  int w, h;
} ZOOM[] = {{6, 6}, {10, 9}, {16, 12}, {30, 18}, {44, 22}, {76, 26}};
#define NZOOM 6
static const double SPEED[] = {1,   2,   5,    10,   20,    50,     100,
                               200, 500, 1000, 5000, 20000, 100000, 1e12};
#define NSPEED 14

static int zoom = 3, cell = 4, speed = 6, playing = 1, steps, step_line;
static int follow = 1, scroll_heap, scroll_stack;
static uint32_t last_event_ms;
static struct {
  Zone *z;
  uint64_t off;
} hover;
static Rect r_heap, r_stack;

static void cell_value(const Zone *z, uint64_t o, char *out, size_t cap) {
  uint8_t s = z->st[o];
  uint64_t v = 0;
  int k = KIND(s), n = cell;
  *out = 0;
  if (ETAT(s) != ECRIT || o + (uint64_t)n > z->size)
    return;
  if (n == 4 &&
      (k == K_DOUBLE || k == K_PTR)) { /* valeur a cheval sur 2 cases */
    if (o % 8 || o + 8 > z->size)
      return;
    n = 8;
  }
  memcpy(&v, z->data + o, (size_t)n);
  if (k == K_PTR)
    snprintf(out, cap, cell >= 4 ? "ptr" : "");
  else if (k == K_DOUBLE && n == 8) {
    double d;
    memcpy(&d, &v, 8);
    snprintf(out, cap, "%.4g", d);
  } else if (k == K_FLOAT && n == 4) {
    float f;
    memcpy(&f, &v, 4);
    snprintf(out, cap, "%.4g", f);
  } else if (n == 8)
    snprintf(out, cap, "%lld", (long long)v);
  else if (n == 4)
    snprintf(out, cap, "%d", (int32_t)v);
  else if (n == 2)
    snprintf(out, cap, "%d", (int16_t)v);
  else if (v >= 33 && v < 127)
    snprintf(out, cap, "%c", (char)v);
  else
    snprintf(out, cap, "%d", (int8_t)v);
}

/* Une case. z == NULL : memoire libre jamais utilisee. */
static void draw_cell(Zone *z, uint64_t o, int x, int y) {
  int cw = ZOOM[zoom].w, ch = ZOOM[zoom].h, gap = cw > 12 ? 2 : 1;
  Color c = COL[LIBRE];
  char v[32] = "";
  if (z && o < z->size) {
    int st = LIBRE, lu = 0;
    uint32_t last = 0;
    for (uint64_t i = o; i < o + (uint64_t)cell && i < z->size; i++) {
      int s = ETAT(z->st[i]);
      if (s == ECRIT)
        st = ECRIT;
      else if (st == LIBRE || (st == META && s == RESERVE))
        st = s;
      lu |= z->st[i] & DERNIER_LU;
      if (z->stamp[i / 4] > last)
        last = z->stamp[i / 4];
    }
    c = COL[st];
    float age = (float)(now_ms - last) / 700.f;
    if (last && age < 1) {
      Color flash = st == LIBERE ? 0xb6ffd0 : lu ? ACCENT : 0xffffff;
      c = mix(flash, c, age);
    }
    if (cw >= 28)
      cell_value(z, o, v, sizeof v);
  }
  fill(x, y, cw - gap, ch - gap, c);
  if (*v && text_w(PETIT, v) <= cw - gap)
    text(x + (cw - gap - text_w(PETIT, v)) / 2,
         y + (ch - gap - font_h(PETIT)) / 2, PETIT,
         ((c >> 8 & 255) > 150) ? 0x101010 : 0xffffff, v);
  if (z && o < z->size && inside((Rect){x, y, cw, ch}, mouse_x, mouse_y)) {
    hover.z = z;
    hover.off = o;
    frame(x - 1, y - 1, cw - gap + 2, ch - gap + 2, 0xffffff);
  }
}

#define LABEL_W 62
static int columns(Rect r) {
  int n = (r.w - LABEL_W - 20) / ZOOM[zoom].w;
  n -= n % 4;
  return n < 4 ? 4 : n;
}
static void panel(Rect r, const char *title, const char *info) {
  fill(r.x, r.y, r.w, r.h, PANEL);
  int x = r.x + 10 + text(r.x + 10, r.y + 5, MOYEN, TXT, title);
  text(x + 14, r.y + 7, PETIT, DIM, info);
}
static Rect body(Rect r) { return (Rect){r.x, r.y + 26, r.w, r.h - 30}; }
static void scrollbar(Rect b, int64_t pos, int64_t total) {
  if (total <= b.h)
    return;
  int h = (int)((int64_t)b.h * b.h / total);
  if (h < 20)
    h = 20;
  fill(b.x + b.w - 6, b.y, 4, b.h, PANEL2);
  fill(b.x + b.w - 6, b.y + (int)(pos * (b.h - h) / (total - b.h)), 4, h, DIM);
}

static void draw_heap(Rect r) {
  char info[160];
  snprintf(info, sizeof info,
           "%llu octets utilisés dans %llu bloc(s)   max %llu   malloc %llu   "
           "free %llu",
           (unsigned long long)M.live_bytes, (unsigned long long)M.live_blocks,
           (unsigned long long)M.peak_bytes, (unsigned long long)M.allocs,
           (unsigned long long)M.frees);
  panel(r, "TAS (malloc)", info);
  Rect b = body(r);
  int ch = ZOOM[zoom].h, cols = columns(r), vis = b.h / ch;
  int64_t rb = (int64_t)cols * cell,
          rows = (int64_t)(M.heap_top / (uint64_t)rb) + 2;
  if (rows < vis)
    rows = vis;
  if (follow) {
    int64_t row = (int64_t)(M.last_heap / (uint64_t)rb);
    if (row < scroll_heap)
      scroll_heap = (int)row;
    if (row >= scroll_heap + vis - 1)
      scroll_heap = (int)(row - vis + 2);
  }
  if (scroll_heap > rows - vis)
    scroll_heap = (int)(rows - vis);
  if (scroll_heap < 0)
    scroll_heap = 0;
  gfx_clip(b);
  for (int i = 0; i < vis; i++) {
    uint64_t off = (uint64_t)(scroll_heap + i) * (uint64_t)rb;
    int y = b.y + i * ch;
    if (ch >= 12 || i % 2 == 0) {
      char l[24];
      snprintf(l, sizeof l, "+%llu", (unsigned long long)off);
      text(r.x + 10, y + (ch - font_h(PETIT)) / 2 - 1, PETIT, DIM, l);
    }
    for (int c = 0; c < cols; c++)
      draw_cell(M.heap.st ? &M.heap : NULL, off + (uint64_t)(c * cell),
                r.x + LABEL_W + c * ZOOM[zoom].w, y);
  }
  gfx_noclip();
  scrollbar(b, (int64_t)scroll_heap * ch, rows * ch);
}

/* Cases d'une petite zone, renvoie le y suivant. */
static int64_t draw_zone(Rect b, Zone *z, int64_t y, int cols) {
  int ch = ZOOM[zoom].h;
  int64_t rb = (int64_t)cols * cell, rows = ((int64_t)z->size + rb - 1) / rb;
  int64_t i = y < b.y ? (b.y - y) / ch : 0;
  for (; i < rows && y + i * ch < b.y + b.h; i++)
    for (int c = 0; c < cols && (uint64_t)(i * rb + c * cell) < z->size; c++)
      draw_cell(z, (uint64_t)(i * rb + c * cell),
                b.x + LABEL_W + c * ZOOM[zoom].w, (int)(y + i * ch));
  return y + rows * ch;
}

static void draw_stack(Rect r) {
  char info[96];
  snprintf(info, sizeof info,
           "%d fonction(s) en cours - la plus récente en bas", M.nframes);
  panel(r, "PILE (variables locales)", info);
  Rect b = body(r);
  int cols = columns(r), ch = ZOOM[zoom].h, head = 17;
  int64_t total = 0, last_y = 0, rb = (int64_t)cols * cell;
  for (int i = 0; i < M.nframes; i++) {
    if (i == M.last_frame)
      last_y = total;
    total += head + ((int64_t)M.frames[i].z.size + rb - 1) / rb * ch;
  }
  if (follow) {
    if (last_y < scroll_stack)
      scroll_stack = (int)last_y;
    else if (last_y + 3 * ch + head > scroll_stack + b.h)
      scroll_stack = (int)(last_y + 3 * ch + head - b.h);
  }
  if (scroll_stack > total - b.h)
    scroll_stack = (int)(total - b.h);
  if (scroll_stack < 0)
    scroll_stack = 0;
  gfx_clip(b);
  int64_t y = b.y - scroll_stack;
  for (int i = 0; i < M.nframes && y < b.y + b.h; i++) {
    Frame *f = &M.frames[i];
    int64_t next = y + head + ((int64_t)f->z.size + rb - 1) / rb * ch;
    if (next >= b.y) {
      char t[96];
      snprintf(t, sizeof t, "%s()  %llu octets", f->func,
               (unsigned long long)f->z.size);
      text(b.x + 10, (int)y + 2, PETIT, i == M.nframes - 1 ? TXT : DIM, t);
      draw_zone(b, &f->z, y + head, cols);
    }
    y = next;
  }
  for (y += 4; y < b.y + b.h; y += ch) /* le reste est libre */
    for (int c = 0; c < cols; c++)
      draw_cell(NULL, 0, b.x + LABEL_W + c * ZOOM[zoom].w, (int)y);
  gfx_noclip();
  scrollbar(b, scroll_stack, total);
}

static int globals_h(Rect r) {
  if (!M.nglobals)
    return 0;
  int64_t h = 34, rb = (int64_t)columns(r) * cell;
  for (int i = 0; i < M.nglobals; i++)
    h += 15 + ((int64_t)M.globals[i].z.size + rb - 1) / rb * ZOOM[zoom].h;
  return h > gfx_h / 4 ? gfx_h / 4 : (int)h;
}
static void draw_globals(Rect r) {
  panel(r, "GLOBALES", "variables globales et static");
  Rect b = body(r);
  gfx_clip(b);
  int64_t y = b.y;
  for (int i = 0; i < M.nglobals && y < b.y + b.h; i++) {
    text(b.x + 10, (int)y, PETIT, DIM, M.globals[i].name);
    y = draw_zone(b, &M.globals[i].z, y + 14, columns(r)) + 1;
  }
  gfx_noclip();
}

/* Coloration tres simple : commentaires, chaines, nombres, mots-cles. */
static void draw_code(int x, int y, const char *s, int *comment) {
  static const char *kw =
      " int char float double long short unsigned signed void struct union "
      "enum typedef static "
      "const if else for while do switch case break continue return sizeof "
      "default goto extern size_t bool ";
  char t[256];
  while (*s) {
    size_t n = 1;
    Color c = TXT;
    if (*comment || !strncmp(s, "/*", 2)) {
      const char *e = strstr(*comment ? s : s + 2, "*/");
      *comment = !e;
      n = e ? (size_t)(e - s) + 2 : strlen(s);
      c = 0x6f9a78;
    } else if (!strncmp(s, "//", 2)) {
      n = strlen(s);
      c = 0x6f9a78;
    } else if (*s == '"' || *s == '\'') {
      while (s[n] && s[n] != *s)
        n += s[n] == '\\' && s[n + 1] ? 2 : 1;
      if (s[n])
        n++;
      c = 0xe0b070;
    } else if (isalpha((unsigned char)*s) || *s == '_') {
      while (isalnum((unsigned char)s[n]) || s[n] == '_')
        n++;
      char k[40];
      snprintf(k, sizeof k, " %.*s ", (int)(n > 30 ? 30 : n), s);
      if (strstr(kw, k))
        c = 0x7fb4ff;
    } else if (isdigit((unsigned char)*s)) {
      while (isalnum((unsigned char)s[n]) || s[n] == '.')
        n++;
      c = 0xd7a6ff;
    } else if (*s == '#') {
      n = strlen(s);
      c = 0xc9a0dc;
    }
    if (n >= sizeof t)
      n = sizeof t - 1;
    memcpy(t, s, n);
    t[n] = 0;
    x += text(x, y, MOYEN, c, t);
    s += n;
  }
}
static void draw_source(Rect r, const char *name) {
  panel(r, name, "");
  Rect b = body(r);
  int lh = font_h(MOYEN) + 3, vis = b.h / lh, top = 0, com = 0;
  static int keep;
  if (nsrc > vis) { /* ne defile que si necessaire */
    if (M.line && (M.line - 1 < keep + 2 || M.line > keep + vis - 2))
      keep = M.line - 1 - vis / 2;
    if (keep > nsrc - vis)
      keep = nsrc - vis;
    if (keep < 0)
      keep = 0;
    top = keep;
  } else
    keep = 0;
  gfx_clip(
      (Rect){r.x, r.y - 10000, r.w, 1}); /* invisible : suit les commentaires */
  for (int i = 0; i < top; i++)
    draw_code(r.x, r.y - 20000, src_lines[i], &com);
  gfx_clip(b);
  for (int i = top; i < nsrc && i < top + vis; i++) {
    int y = b.y + (i - top) * lh;
    if (i + 1 == M.line) {
      fill(r.x, y - 1, r.w, lh, 0x3a3420);
      fill(r.x, y - 1, 3, lh, 0xffc83d);
    }
    char n[12];
    snprintf(n, sizeof n, "%3d", i + 1);
    text(r.x + 8, y, MOYEN, i + 1 == M.line ? 0xffc83d : 0x5b6472, n);
    draw_code(r.x + 44, y, src_lines[i], &com);
  }
  gfx_noclip();
}
static void draw_log(Rect r) {
  panel(r, "JOURNAL", "dernier accès en bas");
  Rect b = body(r);
  int lh = font_h(PETIT) + 3, vis = b.h / lh;
  if (vis > LOG_N)
    vis = LOG_N;
  int n = (unsigned)vis < M.nlog ? vis : (int)M.nlog;
  gfx_clip((Rect){b.x, b.y, b.w - 6, b.h});
  for (int i = 0; i < n; i++) {
    unsigned k = (M.nlog - (unsigned)n + (unsigned)i) % LOG_N;
    int t = M.log_type[k];
    Color c = t == EV_WRITE                      ? 0xff8a80
              : t == EV_READ                     ? 0x7fb8f0
              : t == EV_CRASH                    ? 0xffd23d
              : t == EV_FREE || t == EV_EXIT     ? 0x6fdc98
              : t == EV_ALLOC || t == EV_REALLOC ? 0xf0b54a
                                                 : DIM;
    text(b.x + 10, b.y + i * lh, PETIT, c, M.log[k]);
  }
  gfx_noclip();
}

static void draw_tooltip(void) {
  if (!hover.z)
    return;
  static const char *ET[] = {"libre", "réservée, jamais écrite", "utilisée",
                             "interne (malloc / appel)", "libérée par free"};
  char l[5][120];
  int n = 0;
  Zone *z = hover.z;
  uint64_t o = hover.off, a = z->lo + o;
  int st = LIBRE;
  for (uint64_t i = o; i < o + (uint64_t)cell && i < z->size;
       i++) /* meme priorite que draw_cell */
    if (ETAT(z->st[i]) == ECRIT || st == LIBRE)
      st = ETAT(z->st[i]);
  int k = KIND(z->st[o]);
  char nm[100];
  model_name(&M, a, (unsigned)cell, nm, sizeof nm);
  if (*nm && st != LIBERE && st != META)
    snprintf(l[n++], 120, "%s", nm);
  snprintf(l[n++], 120, "0x%llx  %d octet(s)", (unsigned long long)a, cell);
  snprintf(l[n++], 120, "%s", ET[st]);
  if (st == ECRIT) {
    uint64_t v = 0;
    int big = k == K_PTR || k == K_DOUBLE || cell == 8;
    uint64_t base = big ? o & ~7ull : o;
    int len = big ? 8 : cell;
    if (base + (uint64_t)len <= z->size) {
      memcpy(&v, z->data + base, (size_t)len);
      double d;
      float f;
      memcpy(&d, &v, 8);
      memcpy(&f, &v, 4);
      if (k == K_DOUBLE)
        snprintf(l[n++], 120, "valeur : %g (double)", d);
      else if (k == K_FLOAT && len == 4)
        snprintf(l[n++], 120, "valeur : %g (float)", f);
      else if (k == K_PTR)
        snprintf(l[n++], 120, "pointeur vers 0x%llx", (unsigned long long)v);
      else
        snprintf(l[n++], 120, "valeur : %lld",
                 len == 8   ? (long long)v
                 : len == 4 ? (long long)(int32_t)v
                 : len == 2 ? (long long)(int16_t)v
                            : (long long)(int8_t)v);
    }
  }
  Block *b = model_block(&M, a);
  if (b && b->live)
    snprintf(l[n++], 120, "bloc de %llu octets, alloué ligne %d",
             (unsigned long long)b->size, b->line);
  int w = 0, h = n * 16 + 10;
  for (int i = 0; i < n; i++)
    if (text_w(MOYEN, l[i]) > w)
      w = text_w(MOYEN, l[i]);
  w += 16;
  int x = mouse_x + 16, y = mouse_y + 16;
  if (x + w > gfx_w)
    x = mouse_x - w - 8;
  if (y + h > gfx_h)
    y = mouse_y - h - 8;
  if (x < 0)
    x = 0;
  fill(x, y, w, h, 0x0c0e12);
  frame(x, y, w, h, DIM);
  for (int i = 0; i < n; i++)
    text(x + 8, y + 5 + i * 16, MOYEN, i ? DIM : TXT, l[i]);
}

/* ------------------------------- boutons -------------------------------- */
static struct {
  Rect r;
  int key;
} btn[16];
static int nbtn;
static int button(int x, const char *label, int key, int on) {
  Rect r = {x, 8, text_w(MOYEN, label) + 18, 26};
  int hot = inside(r, mouse_x, mouse_y);
  fill(r.x, r.y, r.w, r.h, on ? 0x2f6db3 : hot ? 0x3a4250 : PANEL2);
  text(r.x + 9, r.y + 5, MOYEN, TXT, label);
  btn[nbtn].r = r;
  btn[nbtn++].key = key;
  return x + r.w + 6;
}

static void draw_all(const char *name) {
  char t[256];
  nbtn = 0;
  hover.z = NULL;
  fill(0, 0, gfx_w, gfx_h, BG);

  int x = 10;
  x = button(x, playing ? "Pause" : "Lecture", XK_space, !playing);
  x = button(x, "Pas", XK_Right, 0);
  x = button(x, "Ligne", XK_l, 0) + 10;
  x = button(x, "-", XK_Down, 0);
  if (SPEED[speed] > 1e9)
    snprintf(t, sizeof t, "vitesse max");
  else
    snprintf(t, sizeof t, "%g accès/s", SPEED[speed]);
  text(x + (110 - text_w(MOYEN, t)) / 2, 13, MOYEN, TXT, t);
  x = button(x + 116, "+", XK_Up, 0) + 10;
  x = button(x, "Relancer", XK_r, 0) + 10;
  x = button(x, "Zoom -", XK_minus, 0);
  x = button(x, "Zoom +", XK_plus, 0);
  snprintf(t, sizeof t, "1 case = %d octet%s", cell, cell > 1 ? "s" : "");
  x = button(x, t, XK_o, 0);
  button(x, "Suivre", XK_f, follow);

  /* ligne d'etat */
  Color c = DIM;
  if (M.nerr) {
    c = 0xffd23d;
    snprintf(t, sizeof t, "ERREUR MÉMOIRE  %s%s", M.err,
             M.nerr > 1 ? "  (et d'autres, voir le journal)" : "");
  } else if (M.ended && M.live_blocks) {
    c = 0xf0b54a;
    snprintf(t, sizeof t,
             "Programme terminé - FUITE : %llu bloc(s) jamais libéré(s), %llu "
             "octets",
             (unsigned long long)M.live_blocks,
             (unsigned long long)M.live_bytes);
  } else if (M.ended) {
    c = 0x6fdc98;
    snprintf(t, sizeof t,
             "Programme terminé, toute la mémoire du tas a été rendue");
  } else if (!playing)
    snprintf(t, sizeof t, "En pause - ligne %d", M.line);
  else if (now_ms - last_event_ms > 1500) {
    c = 0xf0b54a;
    snprintf(t, sizeof t,
             "Le programme calcule, ou attend une saisie dans le terminal");
  } else
    snprintf(t, sizeof t, "En cours - ligne %d", M.line);
  if (M.ended && status_known && WIFEXITED(status) && !M.nerr)
    snprintf(t + strlen(t), sizeof t - strlen(t), "  (code %d)",
             WEXITSTATUS(status));
  text(12, 41, MOYEN, c, t);

  int top = 62, bottom = gfx_h - 26, H = bottom - top;
  int left = gfx_w * 34 / 100;
  if (left > 520)
    left = 520;
  int logh = H * 38 / 100;
  draw_source((Rect){8, top, left, H - logh - 8}, name);
  draw_log((Rect){8, bottom - logh, left, logh});

  Rect r = {left + 16, top, gfx_w - left - 24, 0};
  int gh = globals_h(r), rest = H - (gh ? gh + 8 : 0) - 8;
  r.h = rest * 36 / 100;
  r_stack = r;
  draw_stack(r);
  r.y += r.h + 8;
  r.h = rest - r.h;
  r_heap = r;
  draw_heap(r);
  if (gh) {
    r.y += r.h + 8;
    r.h = gh;
    draw_globals(r);
  }

  static const struct {
    int st;
    const char *t;
  } L[] = {{LIBRE, "libre"},
           {RESERVE, "réservée, pas encore écrite"},
           {ECRIT, "utilisée"},
           {LIBERE, "libérée"},
           {META, "interne"}};
  x = 12;
  for (int i = 0; i < 5; i++) {
    fill(x, gfx_h - 18, 12, 12, COL[L[i].st]);
    x += 18 + text(x + 18, gfx_h - 19, PETIT, DIM, L[i].t) + 16;
  }
  fill(x, gfx_h - 18, 12, 12, 0xffffff);
  x += 18 + text(x + 18, gfx_h - 19, PETIT, DIM, "écriture") + 16;
  fill(x, gfx_h - 18, 12, 12, ACCENT);
  x += 18 + text(x + 18, gfx_h - 19, PETIT, DIM, "lecture") + 16;
  draw_tooltip();
}

/* ================================ boucle ================================ */

static volatile sig_atomic_t quit;
static void on_int(int s) {
  (void)s;
  quit = 1;
}

static uint32_t clock_ms(void) {
  struct timespec t;
  clock_gettime(CLOCK_MONOTONIC, &t);
  static time_t t0;
  if (!t0)
    t0 = t.tv_sec - 10;
  return (uint32_t)((t.tv_sec - t0) * 1000 + t.tv_nsec / 1000000);
}

static void key(int k, char **argv) {
  switch (k) {
  case XK_space:
    playing = !playing;
    steps = step_line = 0;
    break;
  case XK_Right:
  case XK_n:
    playing = 0;
    steps++;
    break;
  case XK_l:
    playing = 0;
    step_line = M.line ? M.line : -1;
    break;
  case XK_Up:
    if (speed < NSPEED - 1)
      speed++;
    break;
  case XK_Down:
    if (speed > 0)
      speed--;
    break;
  case XK_plus:
  case XK_equal:
  case XK_KP_Add:
    if (zoom < NZOOM - 1)
      zoom++;
    break;
  case XK_minus:
  case XK_KP_Subtract:
    if (zoom > 0)
      zoom--;
    break;
  case XK_o:
    cell = cell == 8 ? 1 : cell * 2;
    break;
  case XK_f:
    follow = !follow;
    break;
  case XK_r:
    stop();
    if (start(argv))
      quit = 1;
    steps = step_line = scroll_heap = scroll_stack = 0;
    follow = playing = 1;
    break;
  case XK_Escape:
  case XK_q:
    quit = 1;
    break;
  }
}

static int usage(void) {
  fprintf(stderr, "Usage : sim_memo [--pause] [--vitesse N] programme.c "
                  "[arguments du programme]\n"
                  "Espace pause | Droite un accès | L une ligne | Haut/Bas "
                  "vitesse | R relancer\n"
                  "+/- zoom | O octets par case | F suivre | molette défiler | "
                  "Echap quitter\n");
  return 2;
}

int main(int argc, char **argv) {
  int i = 1;
  for (; i < argc && argv[i][0] == '-'; i++) {
    if (!strcmp(argv[i], "--pause"))
      playing = 0;
    else if (!strcmp(argv[i], "--vitesse") && i + 1 < argc) {
      double v = atof(argv[++i]);
      for (speed = 0; speed < NSPEED - 1 && SPEED[speed] < v;)
        speed++;
    } else
      return usage();
  }
  if (i >= argc)
    return usage();
  const char *src = argv[i];
  size_t l = strlen(src);
  if (l < 3 || strcmp(src + l - 2, ".c") || access(src, R_OK)) {
    fprintf(stderr, "sim_memo : impossible de lire le fichier C « %s »\n", src);
    return 1;
  }
  char **pargs = argv + i;
  const char *name = strrchr(src, '/') ? strrchr(src, '/') + 1 : src;

  signal(SIGINT, on_int);
  signal(SIGTERM, on_int);
  signal(SIGHUP, on_int);
  if (build(src))
    return 1;
  load_source(src);
  shfd = memfd_create("sim_memo", MFD_CLOEXEC);
  if (shfd < 0 || ftruncate(shfd, sizeof *sh)) {
    perror("sim_memo: memoire partagee");
    return 1;
  }
  sh = mmap(NULL, sizeof *sh, PROT_READ | PROT_WRITE, MAP_SHARED, shfd, 0);
  if (sh == MAP_FAILED) {
    perror("sim_memo: mmap");
    return 1;
  }

  char title[300];
  snprintf(title, sizeof title, "sim_memo - %s", name);
  if (gfx_open(title, 1280, 820)) {
    fprintf(stderr,
            "sim_memo : pas d'affichage graphique (variable DISPLAY ?)\n");
    return 1;
  }
  if (start(pargs))
    return 1;

  uint32_t before = now_ms = last_event_ms = clock_ms();
  double credit = 0;
  int dirty = 1;
  while (!quit) {
    Input in;
    while (gfx_poll(&in)) {
      dirty = 1;
      if (in.type == IN_QUIT)
        quit = 1;
      else if (in.type == IN_KEY)
        key(in.key, pargs);
      else if (in.type == IN_CLICK) {
        for (int b = 0; b < nbtn; b++)
          if (inside(btn[b].r, in.x, in.y)) {
            key(btn[b].key, pargs);
            break;
          }
      } else if (in.type == IN_WHEEL) {
        follow = 0;
        if (inside(r_heap, in.x, in.y))
          scroll_heap += 3 * in.delta;
        if (inside(r_stack, in.x, in.y))
          scroll_stack += 40 * in.delta;
      }
    }
    before = now_ms;
    now_ms = clock_ms();
    if (playing)
      credit += SPEED[speed] * (now_ms - before) / 1000.0;
    else
      credit = 0;
    if (credit > 1e7)
      credit = 1e7;

    /* Consomme les evenements autorises, 12 ms au plus par image. */
    uint64_t tail = sh->tail;
    uint32_t t0 = now_ms;
    for (unsigned n = 0;; n++) {
      if (!(playing ? credit >= 1 : steps > 0 || step_line))
        break;
      if (tail == atomic_load(&sh->head)) {
        if (credit > 1 && SPEED[speed] < 1e9)
          credit = 1;
        break;
      }
      Event e = sh->ring[tail & (RING_N - 1)];
      model_apply(&M, &e, sh->heap_base);
      atomic_store(&sh->tail, ++tail);
      last_event_ms = now_ms;
      dirty = 1;
      if (e.type == EV_GLOBAL)
        continue; /* initialisation : gratuit */
      if (playing)
        credit -= 1;
      else if (steps > 0)
        steps--;
      if (step_line && M.line != step_line)
        step_line = 0;
      if ((n & 255) == 255 && clock_ms() - t0 > 12)
        break;
      if (M.ended) {
        steps = step_line = 0;
      }
    }
    if (M.ended && !playing)
      steps = step_line = 0;
    /* Toujours un evenement d'avance, plus ce qui tiendra dans l'image
     * suivante. */
    double ahead = playing ? SPEED[speed] / 60 : 0;
    atomic_store(&sh->allowed, tail + 1 +
                                   (uint64_t)(ahead > RING_N ? RING_N : ahead) +
                                   (tail < 1 ? (uint64_t)ngnames : 0));

    if (!status_known && waitpid(M.pid, &status, WNOHANG) == M.pid) {
      status_known = 1;
      dirty = 1;
    }
    if (status_known && !M.ended && tail == atomic_load(&sh->head)) {
      M.ended = 1;
      dirty = 1;
    }

    if (dirty || now_ms - last_event_ms < 900 ||
        (!M.ended && now_ms - last_event_ms < 2500)) {
      draw_all(name);
      gfx_present();
      dirty = 0;
    }
    struct timespec ts = {0, 14000000};
    nanosleep(&ts, NULL);
  }
  stop();
  gfx_close();
  return 0;
}
