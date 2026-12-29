# État technique et priorités

## Nouveautés 1.2.0 (contribution de SadTatar)

- **Tactile hybride** (`hybrid.inc`, `gesture.inc`, `ui_touch.inc`, `shop_input.inc`) : le doigt pilote le curseur de la manette par l'API IL2CPP du jeu. Un fichier vide `legacy_input` à côté du NRO rétablit l'ancien tactile.
- **Audio** (`aaudio.c`) : le flux garde les 24 kHz demandés par FMOD, puis il est converti en 48 kHz à la sortie.
- **À valider sur console** : son, menus, curseurs de volume, boutique, déplacement des pièces.

## Ce qui fonctionne (1.1)

| Sujet | État |
|---|---|
| Démarrage | Premier rendu en ~3,8 s, avec le processeur en mode chargement rapide jusqu'à la première image. Les bibliothèques sont décompressées depuis l'APK à chaque lancement. |
| Rendu | EGL Mesa en 1280 × 720 à 60 images par seconde, avec 8 bits de stencil imposés pour que les masques uGUI découpent l'interface (sinon des éléments comme un bouton du gachapon disparaissent). La taille de surface est corrigée, car Mesa annonçait 0 × 0 avant le premier tampon. |
| Son | FMOD passe par l'émulation AAudio (`aaudio.c`) et sort à 48 kHz sur audout. |
| Entrées | Écran tactile et Joy-Con en manette Android. X et Y suivent la position des boutons. − envoie BUTTON_MODE (informations de partie), + Start (pause). Seule l’invite des cinématiques de boss affiche B pour A (invite du jeu). Toute manette connectée est lue. |
| Langue | `java.util.Locale` suit la langue de la console (`setGetSystemLanguage`), avec `en-US` par défaut. Le choix fait dans les options du jeu reste prioritaire. |
| Sauvegardes | `files/save.*` et `settings.json`. `rename` remplace la destination comme sous Linux, ce que le pilote FAT refuse. |
| Mémoire | Le ramasse-miettes Boehm est actif depuis la 0.60 : environ 1,1 Go au début, 1,24 Go après 10 min, sans blocage. Ses signaux d'arrêt sont émulés par `port_signals.c` et livrés aux points sûrs des attentes du port. Le fichier `switch/gambonanza/gc_off` le désactive. |
| Carte SD | Journal discret : `boot.log` n'est jamais écrit pendant la partie. Il ne l'est qu'au démarrage (une écriture finale à la 3e image), en quittant par + et −, en cas de plantage, ou quand son tampon de 1 Mo est plein. Le menu HOME n'écrit rien. Les sauvegardes du jeu n'en dépendent pas. Un fichier `switch/gambonanza/debug` rétablit l'écriture toutes les 10 s. Les écritures Unity Analytics et PerformanceReporting sont refusées. `sys/meminfo` n'est réécrit que s'il change. |

## Limites connues

- **Arrêts du ramasse-miettes.** Un thread n'est figé qu'en atteignant un point sûr, donc à son prochain appel bloquant du port. Un thread qui calcule longtemps en code managé sans appeler le port retarde le nettoyage d'autant. Un thread bloqué dans `eglSwapBuffers` le retarde au plus d'une image.
- **Services en ligne.** Les téléchargements Unity et les services Google Play échouent hors ligne (`Downloads failed`). C'est sans effet sur le jeu.
- **Invite des cinématiques de boss.** Elle affiche B alors que A les passe. L'erreur vient du jeu, et le port ne peut pas repérer ces cinématiques.
- **Exceptions C# bénignes.** Quelques `NullReferenceException` sont journalisées au démarrage.

## Où intervenir

- `relocate.c` : environnement JNI (classes et objets simulés, appels Unity), cycle de vie Android et boucle d'images.
- `java_bridge.inc` : Handler, Message, Choreographer et proxys `JNIBridge`.
- `input_events.inc` : événements tactiles et manette, `InputDevice` et `MotionRange`.
- `group.c` : liaisons libc, EGL et fichiers, avec leurs traces.
- `aaudio.c`, `mobile.c`, `mobile_loop.c` : AAudio, ANativeWindow, ALooper.
- `port_signals.c` : signaux émulés (pthread_kill, masques, sigsuspend) et points sûrs, pour le ramasse-miettes.
- `diag.c` : `boot.log`, chien de garde et rapport de plantage.
