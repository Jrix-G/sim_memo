/* Format des evenements echanges entre le programme observe et la fenetre. */
#ifndef PROTOCOLE_H
#define PROTOCOLE_H
#include <stdint.h>

#define RING_N (1u << 16)          /* puissance de 2 */
#define ENV_FD "SIM_MEMO_FD"

enum { EV_READ = 1, EV_WRITE, EV_STRING, EV_ENTER, EV_LEAVE,   /* sondes asm */
       EV_BULK, EV_ALLOC, EV_FREE, EV_REALLOC, EV_GLOBAL, EV_EXIT, EV_CRASH };

typedef struct {
    uint64_t addr;   /* adresse concernee                                   */
    uint64_t val;    /* valeur lue/ecrite (8 premiers octets), ou taille    */
    uint64_t aux;    /* 8 octets suivants, ancienne adresse, bas de pile... */
    uint32_t site;   /* (numero de site << 8) | taille de l'acces           */
    uint16_t tid;
    uint8_t  type;
    uint8_t  zero;   /* EV_ALLOC : memoire mise a zero (calloc)             */
} Event;

typedef struct {
    _Atomic uint64_t head;      /* evenements produits                      */
    _Atomic uint64_t tail;      /* evenements affiches                      */
    _Atomic uint64_t allowed;   /* le programme attend tant que head>=allowed */
    uint64_t heap_base;
    Event ring[RING_N];
} Shared;
#endif
