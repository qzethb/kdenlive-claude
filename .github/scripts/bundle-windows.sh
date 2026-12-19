#!/bin/bash
# Assemble un dossier Kdenlive portable pour Windows à partir de l'environnement MSYS2 :
# 1. copie tous les fichiers d'exécution des paquets dont Kdenlive dépend,
# 2. installe par-dessus notre propre compilation.
set -euo pipefail

P=${MINGW_PACKAGE_PREFIX}
ROOT=$PWD
OUT=$ROOT/dist/kdenlive-claude
rm -rf "$ROOT/dist" && mkdir -p "$OUT"

# Fermeture des dépendances d'exécution
pkgs=$( { for p in kdenlive ffmpeg mediainfo breeze; do pactree -u -l "$P-$p"; done; } | sort -u )
echo "Paquets embarqués :" $pkgs

pacman -Qlq $pkgs \
  | grep "^${MINGW_PREFIX}/" \
  | grep -v '/$' \
  | grep -Ev "^${MINGW_PREFIX}/(include|lib/cmake|lib/pkgconfig|share/doc|share/man|share/info|share/gtk-doc)/" \
  | grep -Ev '\.(a|la|h|hpp|prl)$' \
  > "$ROOT/dist/files.txt"

tar -cf - -T "$ROOT/dist/files.txt" 2>/dev/null | tar -xf - -C "$OUT"
mv "$OUT${MINGW_PREFIX}"/* "$OUT"/ && rm -rf "$OUT/${MINGW_PREFIX#/}"

# Notre Kdenlive par-dessus celui du paquet officiel
DESTDIR="$ROOT/dist/stage" cmake --install build
cp -rf "$ROOT/dist/stage${MINGW_PREFIX}"/* "$OUT"/

# Qt doit trouver ses plugins relativement à l'exécutable
cat > "$OUT/bin/qt6.conf" <<'CONF'
[Paths]
Prefix = ..
Plugins = share/qt6/plugins
QmlImports = share/qt6/qml
Translations = share/qt6/translations
CONF
cp "$OUT/bin/qt6.conf" "$OUT/bin/qt.conf"

cat > "$OUT/Lancer Kdenlive.bat" <<'BAT'
@echo off
start "" "%~dp0bin\kdenlive.exe" %*
BAT

du -sh "$OUT"
cd "$ROOT/dist" && zip -qr9 kdenlive-claude-windows.zip kdenlive-claude
ls -lh "$ROOT/dist/kdenlive-claude-windows.zip"
