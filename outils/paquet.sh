#!/bin/sh
# Construit build/sim-memo_VERSION_amd64.deb (appele par `make deb`).
set -eu
R=build/deb; D=$R/usr/share/doc/sim-memo
rm -rf "$R"; mkdir -p "$R/DEBIAN"
make -s install DESTDIR="$R" PREFIX=/usr
strip "$R/usr/bin/sim_memo"
cat LICENSE LICENSE-DejaVu > "$D/copyright"
# runtime.o est lie chez l'utilisateur : pas de symbole propre aux glibc recentes.
if nm -u build/runtime.o | grep isoc23; then echo "runtime.o exige la glibc 2.38" >&2; exit 1; fi
# Version minimale de la glibc reellement exigee par le binaire.
GLIBC=$(objdump -T "$R/usr/bin/sim_memo" | grep -o 'GLIBC_[0-9.]*' | sed 's/GLIBC_//' | sort -Vu | tail -1)
cat > "$R/DEBIAN/control" <<C
Package: sim-memo
Version: $VERSION
Architecture: amd64
Maintainer: Jrix-G <64320121+Jrix-G@users.noreply.github.com>
Depends: gcc, libc6-dev, libc6 (>= $GLIBC), libx11-6
Section: devel
Priority: optional
Homepage: https://github.com/Jrix-G/sim_memo
Description: visualise la memoire d'un programme C pendant qu'il tourne
 Ouvre une fenetre montrant la pile, le tas et les variables globales,
 case par case, a chaque lecture et ecriture. Signale les debordements
 du tas, les doubles free et les fuites.
C
chmod -R go-w "$R"
dpkg-deb --root-owner-group --build "$R" "build/sim-memo_${VERSION}_amd64.deb"
