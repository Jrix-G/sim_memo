#!/bin/sh
# Genere un depot apt signe : depot_apt.sh DOSSIER paquet.deb
# La cle de signature vit hors du depot git, dans ~/.config/sim_memo/gnupg.
set -eu
OUT=$1; DEB=$(realpath "$2"); ICI=$(realpath "$(dirname "$0")/..")
export GNUPGHOME="${SIM_MEMO_GNUPG:-$HOME/.config/sim_memo/gnupg}"
if [ ! -d "$GNUPGHOME" ]; then
    mkdir -p "$GNUPGHOME"; chmod 700 "$GNUPGHOME"
    gpg --batch --passphrase '' --quick-gen-key \
        'sim-memo apt <64320121+Jrix-G@users.noreply.github.com>' rsa4096 sign never
fi
cp "$DEB" "$ICI/install.sh" "$OUT/"
cd "$OUT"
touch .nojekyll
gpg --export > sim-memo.gpg
dpkg-scanpackages --multiversion . > Packages
gzip -9nkf Packages
rm -f Release InRelease Release.gpg
apt-ftparchive -o APT::FTPArchive::Release::Origin=sim-memo \
    -o APT::FTPArchive::Release::Label=sim-memo \
    -o APT::FTPArchive::Release::Architectures=amd64 release . > ../Release.tmp
mv ../Release.tmp Release
gpg --batch --yes --clearsign -o InRelease Release
gpg --batch --yes -abo Release.gpg Release
