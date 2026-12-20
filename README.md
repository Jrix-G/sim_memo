# sim_memo
Montre dans une fenêtre la mémoire d'un programme C pendant qu'il tourne.

![capture](capture.png)

## Installation (Debian, Ubuntu, WSL)

    curl -fsSL https://jrix-g.github.io/sim_memo/install.sh | sh

Le script ajoute le dépôt apt de sim_memo. À la main, cela donne :

    sudo curl -fsSL https://jrix-g.github.io/sim_memo/sim-memo.gpg -o /usr/share/keyrings/sim-memo.gpg
    echo "deb [arch=amd64 signed-by=/usr/share/keyrings/sim-memo.gpg] https://jrix-g.github.io/sim_memo ./" | sudo tee /etc/apt/sources.list.d/sim-memo.list
    sudo apt update && sudo apt install sim-memo

Depuis les sources (Linux x86-64, avec `gcc`, `make` et `libx11-dev`) :

    make && sudo make install

## Utilisation

    sim_memo prog.c
    sim_memo --pause --vitesse 20 prog.c arg1 arg2

Des exemples sont dans `exemples/` (`/usr/share/doc/sim-memo/exemples` avec apt).

| Touche | Action | Touche | Action |
|---|---|---|---|
| Espace | pause / lecture | + / - | zoom |
| Droite | un seul accès | O | octets par case (1, 2, 4, 8) |
| L | jusqu'à la ligne suivante | F | suivre l'activité |
| Haut / Bas | vitesse | molette | défiler |
| R | relancer | Echap | quitter |

## Comment ça marche
1. `instrument.c` : gcc traduit le `.c` en assembleur, on ajoute une sonde à chaque accès mémoire.
2. `runtime.c` : lié au programme, il remplace `malloc`/`free` et envoie chaque accès par mémoire partagée.
   Le programme attend que la fenêtre ait affiché l'accès avant de continuer.
3. `modele.c` : reconstruit l'état de chaque octet et détecte les erreurs.
4. `main.c` + `gfx.c` : la fenêtre (X11 seul, aucune autre bibliothèque).

## Limites
- Un seul fichier `.c` par programme.
- Ce que `scanf` écrit n'apparaît qu'à la première lecture de la variable.
- Avec des threads, un bloc interne de la libc peut être compté comme une fuite.
- Les débordements ne sont détectés que dans le tas, pas dans la pile.

## Licence
MIT. La police DejaVu Sans Mono intégrée a sa propre licence (`LICENSE-DejaVu`).
