/* Etat de la memoire du programme, reconstruit evenement par evenement. */
#ifndef MODELE_H
#define MODELE_H
#include "protocole.h"
#include <sys/types.h>

/* Etat d'un octet (4 bits de poids faible de Zone.st) */
enum { LIBRE, RESERVE, ECRIT, META, LIBERE };
#define ETAT(s)   ((s) & 15)
#define KIND(s)   ((s) >> 4 & 3)
#define DERNIER_LU 0x80

typedef struct {
    uint64_t lo, size;      /* adresses [lo, lo+size[ */
    uint8_t  *st, *data;    /* par octet : etat et contenu */
    uint32_t *stamp;        /* par groupe de 4 octets : date (ms) du dernier acces */
} Zone;

typedef struct { Zone z; char func[40]; uint16_t tid; } Frame;    /* appel de fonction */
typedef struct { Zone z; char name[56]; } Global;
typedef struct { uint64_t addr, size, usable; int line, live; char name[56]; } Block;

#define HEAP_MAX (1ull << 30)
#define LOG_N 64

typedef struct {
    pid_t pid;
    Zone heap;
    uint64_t heap_top;              /* plus haute adresse jamais utilisee (relative) */
    uint32_t *owner;                /* bloc n°+1 par tranche de 16 octets du tas     */
    Frame *frames; int nframes;
    Global *globals; int nglobals;
    Block *blocks; int nblocks;
    uint64_t live_bytes, peak_bytes, live_blocks, allocs, frees, reads, writes;
    int line;
    int ended, crashed;             /* crashed = numero du signal */
    int nerr; char err[200];        /* premiere erreur memoire detectee */
    char log[LOG_N][160]; uint8_t log_type[LOG_N]; unsigned nlog;
    uint64_t last_heap; int last_frame;   /* pour le defilement automatique */
} Model;

extern uint32_t now_ms;
void model_reset(Model *m, pid_t pid);
void model_apply(Model *m, const Event *e, uint64_t heap_base);
void model_log(Model *m, int type, const char *fmt, ...) __attribute__((format(printf, 3, 4)));
/* Nom lisible d'une adresse, ex "tableau[12]". */
void model_name(Model *m, uint64_t addr, unsigned size, char *out, size_t cap);
Block *model_block(Model *m, uint64_t addr);
#endif
