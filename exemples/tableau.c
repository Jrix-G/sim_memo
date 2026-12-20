/* Remplit un tableau de 100 valeurs, une case a la fois. */
#include <stdio.h>
#include <stdlib.h>

int main(void) {
  int *tableau = malloc(100 * sizeof(int));
  if (tableau == NULL)
    return 1;

  for (int i = 0; i < 100; i++)
    tableau[i] = i * i;

  printf("tableau[99] = %d\n", tableau[99]);

  return 0;
}
