#ifndef INSTRUMENT_H
#define INSTRUMENT_H
/* Un "site" = une instruction assembleur du programme qui touche la memoire. */
enum { K_INT, K_FLOAT, K_DOUBLE, K_PTR };
typedef struct {
    int  line;          /* ligne dans le .c (0 = inconnue)                  */
    int  kind;
    int  indexed;       /* acces tableau[i] sur la pile : base = rbp + disp */
    long disp;
    char func[40], name[56];
} Site;
typedef struct { char name[56]; } GlobalName;

extern Site *sites;         extern int nsites;
extern GlobalName *gnames;  extern int ngnames;

/* Recopie l'assembleur `in` vers `out` en y ajoutant les sondes. */
int instrumenter(const char *in, const char *out, const char *source);
#endif
