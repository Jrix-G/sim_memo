#!/bin/sh
# Installe sim_memo : depot apt sur Debian/Ubuntu, sinon compilation.
set -eu
URL=https://jrix-g.github.io/sim_memo
[ "$(uname -s)-$(uname -m)" = Linux-x86_64 ] || { echo "sim_memo ne marche que sur Linux x86-64." >&2; exit 1; }
SUDO=; [ "$(id -u)" = 0 ] || SUDO=sudo
T=$(mktemp -d); trap 'rm -rf "$T"' EXIT

if command -v apt-get >/dev/null; then
    $SUDO apt-get update
    command -v curl >/dev/null || $SUDO apt-get install -y curl ca-certificates
    curl -fsSL "$URL/sim-memo.gpg" -o "$T/sim-memo.gpg"
    $SUDO install -Dm644 "$T/sim-memo.gpg" /usr/share/keyrings/sim-memo.gpg
    echo "deb [arch=amd64 signed-by=/usr/share/keyrings/sim-memo.gpg] $URL ./" > "$T/sim-memo.list"
    $SUDO install -Dm644 "$T/sim-memo.list" /etc/apt/sources.list.d/sim-memo.list
    $SUDO apt-get update
    $SUDO apt-get install -y sim-memo
else
    echo "Pas d'apt : compilation (il faut git, make, gcc et les en-tetes de libX11)."
    git clone --depth 1 https://github.com/Jrix-G/sim_memo "$T/src"
    make -C "$T/src"
    $SUDO make -C "$T/src" install
fi
echo "Installe. Essaie : sim_memo mon_programme.c"
