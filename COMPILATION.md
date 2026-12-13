# Compiler et préparer un essai

Prérequis : devkitA64, libnx, les outils Switch de devkitPro et les portlibs Switch `minizip` et `zlib`. Les bibliothèques Mesa (EGL, glapi, DRM Nouveau) sont dans `projet/vendor/switch`.

## NRO

```sh
cd projet
DEVKITPRO=/opt/devkitpro make
```

La sortie est `projet/gambonanza.nro`. Son titre est « Gambonanza NX » et son icône `projet/icon.jpg` (facultative, absente du dépôt : à défaut, l'icône par défaut de libnx). La version se règle dans `Makefile` (`APP_VERSION`) et dans `source/main.c` (première ligne de `boot.log`).

## Carte SD

Le chargeur attend l'APK 1.5.7 du testeur sous `/switch/gambonanza/game.apk`, SHA-256 `cbc7d2bbda4365407928c019d3fa0aeaed4ba9c11c4d8fbd385d25c161308db3`.

```sh
sh validation/preparer-essai.sh /chemin/vers/game.apk
```

Ce script vérifie l'APK, régénère le plan de liaison, compile le NRO et prépare `sortie/sd/`. Il faut ensuite copier son contenu à la racine de la carte et lancer en mode application (titre détourné). Après chaque essai, récupérer `switch/gambonanza/boot.log`.

## Tests hôte (Mac)

```sh
P=projet/source
B="validation/bouchons_hote.c $P/port_signals.c $P/final_imports.c"
cc -std=c11 -D_DEFAULT_SOURCE -D_DARWIN_C_SOURCE -I$P validation/test_memoire.c $P/port_memory.c $P/port_threads.c $P/diag.c ${=B} -o /tmp/t_mem && /tmp/t_mem
cc -std=c11 -D_DEFAULT_SOURCE -D_DARWIN_C_SOURCE -I$P validation/test_posix_tail.c $P/posix_tail.c ${=B} -o /tmp/t_pt && /tmp/t_pt
cc -std=c11 -D_DEFAULT_SOURCE -D_DARWIN_C_SOURCE -I$P validation/test_looper.c $P/mobile_loop.c $P/port_pipe.c $P/diag.c ${=B} -o /tmp/t_lp && /tmp/t_lp
cc -std=c11 -D_DEFAULT_SOURCE -D_DARWIN_C_SOURCE -I$P validation/test_signaux.c $P/guest_sync.c $P/port_memory.c $P/port_threads.c $P/platform.c $P/diag.c ${=B} -o /tmp/t_sig && /tmp/t_sig
```

Résultats attendus : `MEMORY_LAYER passed=1`, `POSIX_TAIL_BATCH passed=1`, `LOOPER … passed=1`, `SIGNALS … passed=1`.
`${=B}` est la syntaxe zsh (sous bash : `$B`). `bouchons_hote.c` remplace par des symboles faibles les modules du port qu'un test n'exerce pas.
`test_signaux` reproduit l'arrêt du monde du ramasse-miettes Boehm (200 arrêts/reprises de 4 threads) sur `port_signals.c`.
