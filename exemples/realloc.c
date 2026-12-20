/* Le tableau grandit a chaque tour : on voit realloc deplacer le bloc. */
#include <stdio.h>
#include <stdlib.h>

int main(void)
{
    int *tableau = NULL;
    int *voisins[5];
    int nb = 0;

    for (int tour = 0; tour < 5; tour++) {
        for (int k = 0; k < 20; k++) {
            tableau = realloc(tableau, (nb + 1) * sizeof(int));
            tableau[nb] = nb;
            nb++;
        }
        /* Ce petit bloc se place juste derriere et gene la croissance. */
        voisins[tour] = malloc(sizeof(int));
        *voisins[tour] = -tour;
    }

    printf("%d valeurs\n", nb);
    for (int tour = 0; tour < 5; tour++)
        free(voisins[tour]);
    free(tableau);
    return 0;
}
