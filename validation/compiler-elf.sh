#!/bin/sh
set -eu
root=$(CDPATH= cd -- "$(dirname "$0")/.." && pwd)
# La branche Windows/deko3d est archivée (archives/) : seule la branche APK reste.
cd "$root/projet"
: "${DEVKITPRO:?Définir DEVKITPRO vers la racine de devkitPro}"
export DEVKITA64="${DEVKITA64:-$DEVKITPRO/devkitA64}"
export PATH="$DEVKITA64/bin:$DEVKITPRO/tools/bin:$PATH"
mkdir -p build
make -j4 -f Makefile -f /dev/stdin elf_partage <<'MAKE'
.PHONY: elf_partage
elf_partage:
	$(MAKE) --no-print-directory -C build -f $(CURDIR)/Makefile $(OUTPUT).elf
MAKE
