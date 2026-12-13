#!/bin/sh
# Prépare un essai console de la branche APK : contrôle de l'APK,
# régénération du plan de liaison, compilation du NRO et dossier SD.
# Usage : sh validation/preparer-essai.sh /chemin/vers/game.apk
set -eu
root=$(CDPATH= cd -- "$(dirname "$0")/.." && pwd)
apk=${1:?Usage: $0 /chemin/vers/game.apk}
attendu=cbc7d2bbda4365407928c019d3fa0aeaed4ba9c11c4d8fbd385d25c161308db3
: "${DEVKITPRO:?Définir DEVKITPRO vers la racine de devkitPro}"
export DEVKITA64="${DEVKITA64:-$DEVKITPRO/devkitA64}"
export PATH="$DEVKITA64/bin:$DEVKITPRO/tools/bin:$PATH"

recu=$(shasum -a 256 "$apk" | cut -d' ' -f1)
[ "$recu" = "$attendu" ] || { echo "APK inattendu : $recu (attendu 1.5.7 $attendu)" >&2; exit 1; }

cd "$root/projet"
python3 tools/make_bindings.py "$apk" --readelf "$DEVKITA64/bin/aarch64-none-elf-readelf"
python3 - <<'PY'
import json
r=json.load(open("results/bindings.json"))
reste={m:v["still_pending"] for m,v in r.items() if v["still_pending"]}
print("Imports encore en attente :", json.dumps(reste, indent=1) if reste else "aucun")
PY
make -j4

sd="$root/sortie/sd/switch/gambonanza"
mkdir -p "$sd"
cp gambonanza.nro "$sd/"
cp "$apk" "$sd/game.apk"
# Ressources de l'APK extraites à côté : le port y redirige les chemins
# "game.apk/assets/..." qu'Unity ouvre comme des fichiers ordinaires.
rm -rf "$sd/apk"
mkdir -p "$sd/apk"
unzip -q -o "$apk" 'assets/*' -d "$sd/apk"
# Copie qu'Unity fait au premier lancement : Managed -> files/il2cpp,
# avec l'identifiant de version qui lui permet de ne pas la refaire.
rm -rf "$sd/files/il2cpp" "$sd/files/il2cpp_tmp"
mkdir -p "$sd/files/il2cpp"
cp -R "$sd/apk/assets/bin/Data/Managed/." "$sd/files/il2cpp/"
cp "$sd/apk/assets/bin/Data/unity_app_guid" "$sd/files/il2cpp/"
echo "Copier le contenu de $root/sortie/sd à la racine de la carte SD, lancer en mode application, puis récupérer switch/gambonanza/boot.log."
