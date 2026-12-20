/* Lit l'assembleur produit par `gcc -O0 -S -fverbose-asm` et ajoute une sonde
 * autour de chaque instruction qui lit ou ecrit en memoire.
 * gcc note en commentaire le nom des variables : c'est ainsi qu'on les connait. */
#include "instrument.h"
#include "protocole.h"
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

Site *sites; int nsites;
GlobalName *gnames; int ngnames;

static int starts(const char *s, const char *p) { return !strncmp(s, p, strlen(p)); }
static int ends(const char *s, const char *p) {
    size_t a = strlen(s), b = strlen(p);
    return a >= b && !strcmp(s + a - b, p);
}

/* Decoupe sur les virgules qui ne sont pas entre parentheses/crochets. */
static int split(char *s, char **out, int max) {
    int n = 0, depth = 0;
    while (isspace((unsigned char)*s)) s++;
    if (!*s) return 0;
    out[n++] = s;
    for (; *s; s++) {
        if (*s == '(' || *s == '[') depth++;
        else if (*s == ')' || *s == ']') depth--;
        else if (*s == ',' && depth <= 0 && n < max) {
            *s = 0;
            do s++; while (*s == ' ');
            out[n++] = s--;
        }
    }
    for (int i = 0; i < n; i++)
        for (size_t l = strlen(out[i]); l && isspace((unsigned char)out[i][l - 1]);) out[i][--l] = 0;
    return n;
}

static int reg_size(const char *r) {
    if (*r != '%') return 0;
    if (starts(r, "%xmm")) return 16;
    size_t l = strlen(r);
    if (r[1] == 'r') {
        if (isdigit((unsigned char)r[2]))
            return r[l - 1] == 'd' ? 4 : r[l - 1] == 'w' ? 2 : r[l - 1] == 'b' ? 1 : 8;
        return 8;
    }
    return r[1] == 'e' ? 4 : r[l - 1] == 'l' || r[l - 1] == 'h' ? 1 : 2;
}

static int suffix(char c) { return c == 'b' ? 1 : c == 'w' ? 2 : c == 'l' ? 4 : c == 'q' ? 8 : 0; }

/* Nombre d'octets touches par l'instruction (0 = inconnue, on l'ignore). */
static int access_size(const char *m, const char *reg) {
    size_t l = strlen(m);
    if (l == 6 && starts(m, "mov") && (m[3] == 's' || m[3] == 'z') && suffix(m[4]) && suffix(m[5]))
        return suffix(m[4]);
    if (starts(m, "cvtss") || starts(m, "cvttss")) return 4;
    if (starts(m, "cvtsd") || starts(m, "cvttsd")) return 8;
    if (starts(m, "cvtsi")) return m[l - 1] == 'q' ? 8 : 4;
    if (starts(m, "cvt")) return 0;
    if (starts(m, "cmov")) return reg_size(reg);
    if (starts(m, "set")) return 1;
    if (m[0] == 'f') {
        if (ends(m, "cw")) return 2;
        if (m[1] == 'i') return m[l - 1] == 's' ? 2 : m[l - 1] == 'l' ? 4 : 8;
        return m[l - 1] == 's' ? 4 : m[l - 1] == 'l' ? 8 : m[l - 1] == 't' ? 10 : 0;
    }
    if (starts(m, "movh") || starts(m, "movl") ) { if (ends(m, "ps") || ends(m, "pd")) return 8; }
    if (!strcmp(m, "movd")) return 4;
    if (starts(m, "movdq") || ends(m, "ps") || ends(m, "pd")) return 16;
    if (ends(m, "ss")) return 4;
    if (ends(m, "sd")) return 8;
    if (m[0] == 'p' && !starts(m, "push") && !starts(m, "pop")) return 16;
    return suffix(m[l - 1]);
}

/* Le dernier operande est-il ecrit ? */
static int last_written(const char *m, int nop) {
    if (starts(m, "cmp") && !starts(m, "cmpxchg")) return 0;
    if (starts(m, "test") || starts(m, "ucomi") || starts(m, "comi") || starts(m, "bt")) return 0;
    if (starts(m, "push") || starts(m, "call")) return 0;
    if (m[0] == 'f') return starts(m, "fst") || starts(m, "fist") || starts(m, "fnst");
    if (nop == 1) return !(starts(m, "mul") || starts(m, "imul") || starts(m, "div") || starts(m, "idiv"));
    return 1;
}

/* Rend lisibles les noms internes de gcc : "t[i_9]" -> "t[i]", "p.0_1->x" -> "p->x". */
static void clean_name(const char *s, char *out, size_t cap) {
    size_t o = 0;
    int depth = 0;
    if (starts(s, "MEM") || *s == '%' || *s == '<' || starts(s, "tmp")) { *out = 0; return; }
    const char *arrow = strstr(s, "->");
    while (*s && o + 1 < cap) {
        if (*s == '[') depth++;
        if (*s == ']') depth--;
        int temp = depth > 0 || (arrow && s < arrow) || (o && out[0] == '*');
        if ((*s == '.' || *s == '_') && isdigit((unsigned char)s[1])) {
            const char *e = s + 1;
            while (isdigit((unsigned char)*e)) e++;
            int stat = *s == '.';                       /* "n.0" : variable static */
            if ((temp || stat) && !isalnum((unsigned char)*e)) {
                s = starts(e, "(D)") ? e + 3 : e;
                continue;
            }
        }
        out[o++] = *s++;
    }
    out[o] = 0;
}

static void *grow(void *p, int n, size_t sz) {       /* double quand n = 2^k */
    if (n & (n - 1)) return p;
    p = realloc(p, (n ? 2 * (size_t)n : 1) * sz);
    if (!p) { perror("sim_memo"); exit(1); }
    return p;
}

static int new_site(int line, const char *func, const char *name) {
    sites = grow(sites, nsites, sizeof *sites);
    Site *s = &sites[nsites];
    memset(s, 0, sizeof *s);
    s->line = line;
    snprintf(s->func, sizeof s->func, "%s", func);
    if (name) clean_name(name, s->name, sizeof s->name);
    return nsites++;
}

static void put_site(FILE *o, int id, int size) {
    fprintf(o, "\tmovl\t$%u, %%fs:__sm_site@tpoff\n", (unsigned)id << 8 | (unsigned)size);
}
/* mov et lea ne modifient ni la pile ni les drapeaux : rax est rendu intact. */
static void put_addr(FILE *o, const char *op, const char *dest) {
    fprintf(o, "\tmovq\t%%rax, %%fs:__sm_save@tpoff\n\tleaq\t%s, %%rax\n"
               "\tmovq\t%%rax, %%fs:%s@tpoff\n\tmovq\t%%fs:__sm_save@tpoff, %%rax\n", op, dest);
}

static void add_global(FILE *tab, const char *sym, long size) {
    if (size <= 0 || starts(sym, "__") || *sym == '.') return;
    gnames = grow(gnames, ngnames, sizeof *gnames);
    clean_name(sym, gnames[ngnames].name, sizeof gnames->name);
    fprintf(tab, "\t.quad\t%s, %ld, %d\n", sym, size, ngnames++);
}

int instrumenter(const char *in, const char *out, const char *source) {
    FILE *f = fopen(in, "r"), *o = fopen(out, "w"), *tab = tmpfile();
    if (!f || !o || !tab) { perror("sim_memo"); return -1; }
    char *line = NULL, func[256] = "", object[256] = "";
    size_t cap = 0;
    int cur = 0, filenum = -1, asm_user = 0, want_enter = 0;
    new_site(0, "", NULL);                                /* site 0 = inconnu */

    while (getline(&line, &cap, f) > 0) {
        char a[4096], b[256];
        int num; long sz;
        if (starts(line, "#APP")) asm_user = 1;
        if (starts(line, "#NO_APP")) asm_user = 0;

        if (line[0] != '\t' || !isalpha((unsigned char)line[1]) || asm_user) {
            fputs(line, o);
            if (sscanf(line, " .file %d \"%4095[^\"]\"", &num, a) == 2 && !strcmp(a, source)) filenum = num;
            else if (sscanf(line, " .loc %d %d", &num, &cur) == 2) { if (num != filenum) cur = 0; }
            else if (sscanf(line, " .type %255[^,], @%15s", a, b) == 2) {
                if (!strcmp(b, "function")) snprintf(func, sizeof func, "%.255s", a);
                else snprintf(object, sizeof object, "%.255s", a);
            }
            else if (sscanf(line, " .size %255[^,], %ld", a, &sz) == 2 && !strcmp(a, object)) {
                add_global(tab, a, sz); *object = 0;
            }
            else if (sscanf(line, " .comm %255[^,],%ld", a, &sz) == 2) add_global(tab, a, sz);
            else if (strstr(line, ".cfi_def_cfa_register 6")) want_enter = 1;
            continue;
        }

        /* --- une instruction : "mnemonique operandes  # noms" --- */
        char buf[4096], *ops[8] = {0}, *names[8] = {0};
        snprintf(buf, sizeof buf, "%s", line + 1);
        char *com = strstr(buf, "\t#");
        int nn = 0;
        if (com) { *com = 0; nn = split(com + 2, names, 8); }
        /* split() saute les vides en tete : "#, i" donne "" puis "i". */
        char *m = strtok(buf, " \t\n"), *rest = strtok(NULL, "\n");
        if (!m) { fputs(line, o); continue; }
        int rep = starts(m, "rep");
        if (rep || !strcmp(m, "lock") || !strcmp(m, "notrack")) {
            m = strtok(rest, " \t\n"); rest = strtok(NULL, "\n");
            if (!m) { fputs(line, o); continue; }
        }
        int n = rest ? split(rest, ops, 8) : 0;

        if (want_enter && !starts(m, "push") && !(n == 2 && !strcmp(ops[1], "%rsp"))) {
            put_site(o, new_site(cur, func, NULL), 0);
            fputs("\tcall\t__sm_en\n", o);
            want_enter = 0;
        }
        if (!strcmp(m, "leave") || (!strcmp(m, "popq") && n && !strcmp(ops[0], "%rbp"))) {
            put_site(o, new_site(cur, func, NULL), 0);
            fputs("\tcall\t__sm_lv\n", o);
        }
        if (n == 0 && (starts(m, "stos") || starts(m, "movs"))) {        /* blocs */
            int id = new_site(cur, func, NULL);
            put_addr(o, "(%rdi)", "__sm_start");
            put_site(o, id, 1);
            fputs(line, o);
            put_addr(o, "(%rdi)", "__sm_addr");
            put_site(o, id, 1);
            fputs("\tcall\t__sm_st\n", o);
            continue;
        }
        int call = starts(m, "call");
        if (call) put_site(o, new_site(cur, func, NULL), 0);

        int mem = -1;
        for (int i = 0; i < n; i++) {
            if (call && ops[i][0] == '*') ops[i]++;
            else if (call) continue;
            if (ops[i][0] != '$' && ops[i][0] != '%' && (!call || strchr(ops[i], '('))) mem = i;
        }
        const char *nm = mem >= 0 && mem < nn ? names[mem] : "";
        int size = mem < 0 ? 0 : call ? 8 : access_size(m, ops[n - 1]);
        int skip = mem < 0 || !size || m[0] == 'j' || starts(m, "lea") || starts(m, "nop") || starts(m, "prefetch")
            || starts(ops[mem], ".L")                              /* constantes    */
            || (strstr(ops[mem], "(%rbp") && (!*nm || *nm == '%')); /* registres sauves */
        if (skip) { fputs(line, o); continue; }

        int id = new_site(cur, func, nm);
        Site *s = &sites[id];
        s->kind = ends(m, "ss") || starts(m, "cvtss") || starts(m, "cvttss") ? K_FLOAT
                : ends(m, "sd") || starts(m, "cvtsd") || starts(m, "cvttsd") ? K_DOUBLE
                : m[0] == 'f' && m[1] != 'i' && size == 4 ? K_FLOAT
                : m[0] == 'f' && m[1] != 'i' && size == 8 ? K_DOUBLE : K_INT;
        if (strstr(ops[mem], "(%rbp,")) { s->indexed = 1; s->disp = strtol(ops[mem], NULL, 10); }

        if (mem == n - 1 && last_written(m, n)) {     /* ecriture : sonde APRES */
            put_site(o, id, size);
            fputs(line, o);
            put_addr(o, ops[mem], "__sm_addr");
            put_site(o, id, size);
            fputs("\tcall\t__sm_wr\n", o);
        } else {                                      /* lecture : sonde AVANT  */
            put_addr(o, ops[mem], "__sm_addr");
            put_site(o, id, size);
            fputs("\tcall\t__sm_rd\n", o);
            fputs(line, o);
        }
    }
    fputs("\t.section\tsm_globals,\"aw\",@progbits\n\t.align 8\n", o);
    rewind(tab);
    while (getline(&line, &cap, tab) > 0) fputs(line, o);
    free(line);
    fclose(tab); fclose(f);
    return fclose(o);
}
