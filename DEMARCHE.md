# Démarche du portage et installation

## L'idée : faire tourner le jeu Android tel quel

Gambonanza n'existe pas sur Switch et son code source n'est pas disponible. En revanche, la version Android contient des bibliothèques compilées pour **ARM64**, le même processeur que la Switch. Le portage ne recompile donc pas le jeu. Il **charge directement les bibliothèques de l'APK** (`libunity.so`, `libil2cpp.so`, `libmain.so`, FMOD…) dans un homebrew Switch et leur fait croire qu'elles tournent sur un téléphone Android.

C'est la technique du **« so-loader »**, déjà utilisée pour d'autres portages Android vers la Switch ou la PS Vita. Le NRO est un petit « système Android de poche » écrit en C avec libnx.

## Les étapes

1. **Analyser l'APK.** `projet/tools/make_bindings.py` lit les bibliothèques ELF de l'APK et liste tout ce qu'elles importent : fonctions libc, pthread, EGL/OpenGL ES, AAudio, fonctions Android, etc. Les rapports sont dans `projet/results/`.
2. **Charger les ELF.** Le chargeur (`relocate.c`, `guest_dl.c`, `guest_modules.c`) décompresse les `.so` de l'APK en mémoire, les place à une adresse exécutable, applique les relocations et résout chaque import vers une fonction du port.
3. **Fournir la libc Android (bionic).** Une partie des fonctions passe directement à la libc de libnx (newlib). D'autres doivent être adaptées, car les structures et les conventions diffèrent : `stat`, `errno`, threads, mutex, `rename`, répertoires… Voir `port_libc.c`, `port_threads.c`, `posix_tail.c`, `guest_sync.c`.
4. **Simuler Java (JNI).** Unity appelle beaucoup de Java : Activity, Context, InputDevice, Display, Handler… Le port fournit un faux environnement JNI (236 entrées) et des classes et objets simulés qui renvoient les réponses attendues (`relocate.c`, `java_bridge.inc`, `jni_defaults.inc`). Aucune machine virtuelle Java n'est exécutée.
5. **Remplacer les services Android.**
   - **Affichage :** EGL et OpenGL ES via Mesa (pilote Nouveau de la Switch), avec une fausse `ANativeWindow` en 1280 × 720 (`mobile.c`, `group.c`).
   - **Son :** l'API AAudio est réimplémentée sur `audout` à 48 kHz (`aaudio.c`).
   - **Boucle d'événements :** ALooper et Choreographer pour cadencer les images (`mobile_loop.c`).
   - **Entrées :** l'écran tactile et les Joy-Con sont traduits en événements Android (`MotionEvent`, `KeyEvent`) injectés dans Unity (`input_events.inc`).
   - **Fichiers :** `/data/data/…` est redirigé vers `sdmc:/switch/gambonanza/` (`guest_files.c`, `apk_assets.c`).
   - **Réseau :** il est coupé proprement, car le jeu tourne hors ligne (`offline_net.c`).
6. **Mettre au point sur console.** Chaque essai écrit un `boot.log` détaillé : imports appelés, appels JNI, images rendues, mémoire, et pile d'appels en cas de plantage (`diag.c`). Le port a été corrigé version après version, de 0.1 à 1.0, en lisant ces journaux. L'historique complet est dans [PARCOURS-TEST.md](PARCOURS-TEST.md).

## Les problèmes les plus délicats

- **Le ramasse-miettes (Boehm GC).** Pour libérer la mémoire, il gèle tous les threads avec des signaux POSIX (`pthread_kill`). Horizon OS n'a pas de signaux. `port_signals.c` les émule : masques par thread, et signaux livrés aux « points sûrs » (quand un thread entre dans une attente du port). Sans cela, la mémoire saturait au bout de quelques minutes.
- **Le stencil.** Unity ne demande pas de tampon stencil, mais les masques de l'interface (uGUI) en ont besoin. Sans lui, certains boutons, comme celui du milieu du gachapon, disparaissaient. Le port impose 8 bits de stencil.
- **Les boutons.** Le jeu utilise Rewired et affiche des icônes Switch. Il a fallu trouver les bons codes Android : − = `BUTTON_MODE` pour les informations de partie, + = Start pour la pause, et A/B selon l'étiquette.
- **macOS.** Copier la carte depuis un Mac ajoute des fichiers `._*` qui faisaient échouer la copie IL2CPP d'Unity. Le port les masque.
- **L'usure de la carte SD.** Le journal n'est écrit qu'au démarrage, en quittant par + et −, ou en cas de plantage. Pendant la partie, il reste en mémoire.

## Ce que le port ne fait pas

- Il ne contient **aucun fichier du jeu**. Chacun doit fournir **sa propre version du jeu, obtenue légalement** (achat de Gambonanza sur Android, APK 1.5.7 extrait de son propre appareil). L'APK et les données du jeu ne doivent pas être partagés.
- Il ne charge pas et ne contourne pas la protection Play (`libpairipcore.so`).
- Les services en ligne (Google Play, téléchargements Unity) ne fonctionnent pas. Ils sont inutiles au jeu.

## Installer le jeu

Il faut une **Switch 1 avec un firmware personnalisé** (Atmosphère) et le menu homebrew.

1. **Compiler le NRO, ou en récupérer un.** Avec devkitPro (devkitA64, libnx, portlibs `switch-zlib` et `switch-minizip`) :
   ```sh
   cd projet
   DEVKITPRO=/opt/devkitpro make
   ```
2. **Préparer la carte avec son propre APK**, celui du jeu acheté légalement (Gambonanza 1.5.7 Android, arm64) :
   ```sh
   sh validation/preparer-essai.sh /chemin/vers/game.apk
   ```
   Le script vérifie l'APK, compile et remplit `sortie/sd/`.
3. **Copier `sortie/sd/` à la racine de la carte SD.** On obtient :
   ```
   sdmc:/switch/gambonanza/gambonanza.nro
   sdmc:/switch/gambonanza/game.apk
   ```
   Pour une installation manuelle, il suffit de placer `gambonanza.nro` et l'APK renommé `game.apk` dans `sdmc:/switch/gambonanza/`. Le reste est créé au premier lancement.
4. **Lancer en mode application.** Maintenir **R** en ouvrant un jeu installé pour arriver au menu homebrew, puis choisir « Gambonanza NX ». Le mode applet, depuis l'album, n'a pas assez de mémoire.
5. Le premier lancement est un peu plus long, le temps de vérifier l'APK et d'extraire les données.

### Commandes

| Bouton | Action |
|---|---|
| A / B | Valider / retour |
| X / Y | Selon les icônes du jeu |
| + | Pause |
| − | Informations de la partie |
| Stick gauche, croix | Navigation |
| Écran tactile | Comme sur téléphone |
| HOME, ou + et − ensemble | Quitter |

### Sauvegardes et dépannage

- Les sauvegardes se trouvent dans `sdmc:/switch/gambonanza/files/` (`save.*`, `settings.json`). Copiez-les avant de supprimer le dossier.
- `sdmc:/switch/gambonanza/boot.log` est le journal du dernier lancement.
- Un fichier vide `debug` dans ce dossier active le journal détaillé.
- Un fichier vide `gc_off` désactive le ramasse-miettes (dépannage).
