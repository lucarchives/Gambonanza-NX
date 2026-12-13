# Parcours de test jusqu’au jeu complet

Branche retenue : chargeur de l’APK Android 1.5.7 (`projet/`). Chaque essai produit `switch/gambonanza/boot.log` sur la carte SD. Ce fichier est réécrit à chaque lancement : le copier avant de relancer.

## Préparer un essai

```sh
export DEVKITPRO=/opt/devkitpro
sh validation/preparer-essai.sh ~/Downloads/Gambonanza-v1.5.7.apk
```

Copier `sortie/sd/` à la racine de la carte SD. Lancer depuis le menu homebrew **en mode application** : maintenir R en ouvrant un jeu, pas depuis l’album. Quitter avec **+ et − maintenus ensemble**. Seul, + est le bouton START du jeu.

## Jalons, dans l’ordre

Chaque jalon dépend du précédent. La colonne « Ligne attendue » indique la ligne de `boot.log` qui confirme le jalon.

| # | Jalon | Ligne attendue | État au 6 déc. 2026 |
|---|---|---|---|
| 1 | Chargement et liaison des 6 bibliothèques | `GROUP_BIND_COMPLETE`, `UNITY_RUNTIME_MAP rc=0x0` | Validé sur console (0.28) |
| 2 | JNI_OnLoad de libmain puis de libunity | `UNITY_JNI_RETURN version=0x10006` | Validé sur console (0.28) |
| 3 | Initialisation du joueur Unity (`initJni`) | `RUNTIME_CALL UNITY_PLAYER_SURFACE_ENTER` | Validé sur console (0.29) |
| 4 | Surface et reprise | `RUNTIME_CALL UNITY_PLAYER_RESUME_ENTER`, `RUNTIME_CALL UNITY_PLAYER_RENDER_ENTER` | Validé sur console (0.29), gel juste après |
| 5 | Première image Unity | `UNITY_PLAYER_EGL_SWAP frames=… swaps=…` | À tester |
| 6 | Écran titre et menu | Visuel, plus `UNITY_INPUT kind=1 …` au toucher | À tester |
| 7 | Joy-Con | `UNITY_INPUT kind=2 … key=96` (A) | À tester |
| 8 | Son | Musique audible. Rien dans le journal en cas de succès | À tester |
| 9 | Nouvelle partie, plateau, premier coup, capture | Visuel | À tester |
| 10 | Sauvegarde et reprise | Fichiers dans `switch/gambonanza/files/` | À tester |
| 11 | Gambit (ex. `GambitKeyOfLife` après une capture), fin de partie | Visuel | À tester |
| 12 | Veille, mode portable et station, fréquence d’images | Visuel | À tester |

## Lire un journal

- `UNITY_JNI_STUB_CLASS` et `UNITY_JNI_STUB_MEMBER` : classe ou méthode Java inconnue du port. Unity a reçu un identifiant factice et le démarrage continue.
- `UNITY_JNI_DEFAULT slot=… <Nom>` : appel JNI non modélisé. Il a renvoyé 0 ou NULL, journalisé trois fois au plus par entrée.
- `UNITY_JNI_DEFAULT_RESULT unity_call_va=0x…` : un appel connu a reçu un objet inattendu. L’adresse situe l’appel dans libunity.so.
- La **dernière ligne** avant un arrêt brutal donne le point à corriger. Ces valeurs par défaut font avancer le démarrage, mais l’une d’elles peut provoquer un plantage plus loin. Le cas échéant, modéliser la méthode citée juste avant.
- Compilé avec `-DGN_STRICT_JNI`, le pont s’arrête au premier manque, comme en 0.28.

## Ce que fait la version 0.29

- **JNI tolérant** (`projet/source/relocate.c`, `jni_defaults.inc`) : identifiants factices pour les classes et méthodes inconnues. Chacune des 236 entrées de la table JNIEnv a une valeur par défaut, avec 0.0 pour les retours flottants. Tout est journalisé.
- **Entrées** (`projet/source/input_events.inc`) :
  - l’écran tactile multipoint devient des `MotionEvent` Android ;
  - les boutons Joy-Con deviennent des `KeyEvent` de manette : A=BUTTON_A, B=BUTTON_B, X, Y, L/R, ZL/ZR, sticks cliqués, +=START, −=SELECT, croix ;
  - les sticks deviennent des `MotionEvent` joystick, axes X, Y, Z et RZ.
  
  Tout passe par `UnityPlayer.nativeInjectEvent`.
- **Threads** (`projet/source/port_threads.c`) : chaque thread créé par Unity reçoit un bloc TLS Bionic avec la valeur de garde lue à `tpidr_el0+0x28`. Sans lui, le premier thread secondaire aurait planté.
- **Audio** (`projet/source/aaudio.c`) : `libaaudio.so` est fourni à FMOD et converti vers `audout` (48 kHz, stéréo, mode rappel). Si FMOD demande autre chose, il retombe sur sa sortie muette.
- **Derniers imports libc** (`projet/source/posix_tail.c`) : plus aucun import en attente dans les 6 modules.

## Version de diagnostic 0.30

La 0.29 se figeait à l’entrée de la boucle de rendu, juste après la création d’un thread Unity. Cause probable : `syscall(futex)` répondait « non supporté », alors que Unity 6 (Baselib) construit ses sémaphores et verrous dessus. La 0.30 l’implémente avec l’arbitrage d’adresses du noyau Switch (`svcWaitForAddress` / `svcSignalToAddress`) et ajoute :

- `SELF_TEST futex=… guest_thread_tls=… passed=…` : contrôle du futex et du bloc TLS d’un thread invité avant le lancement de Unity.
- `THREAD_START`, `THREAD_NAME`, `THREAD_END` : threads créés par le jeu, avec leur adresse dans libunity.
- `EGL_…` : chaque appel de mise en place EGL avec son résultat, puis les trois premiers `EGL_SWAP`.
- `UNITY_PLAYER_FRAME_ENTER` / `UNITY_PLAYER_FRAME_RETURN` : les cinq premières images.
- `WATCHDOG_STALL` : après deux secondes sans nouvelle image, le chien de garde liste chaque thread avec ce qu’il attend (`futex`, `mutex`, `cond`, `sem`) et depuis combien de temps. Il recommence toutes les cinq secondes. `WATCHDOG_ALIVE` est écrit toutes les dix secondes.
- `SYSCALL_UNSUPPORTED nr=…` et `FUTEX_UNSUPPORTED op=…` : appels système encore absents.
- **+ et − maintenus** quittent proprement, même si le jeu est figé (`WATCHDOG_USER_EXIT`).

## Version 0.31 : mémoire et plantages

Les rapports Atmosphère des essais 0.29 et 0.30 (`preuves/crash/`) montrent le même plantage. Dans libunity, à `unity+0xbbb2a8`, l’allocateur de Unity renvoie NULL pour un bloc de 120 octets, puis le code écrit dedans. Ce n’était donc pas un gel. Les autotests futex et TLS de la 0.30 passent (`SELF_TEST passed=1`).

La couche `mmap` a été réécrite (`projet/source/port_memory.c`, test hôte `validation/test_memoire.c`, `MEMORY_LAYER passed=1`) pour couvrir les usages de Unity, de Baselib et du GC d’IL2CPP :
- `munmap` partiel : découpe de tête, de queue ou trou au milieu, comme pour l’alignement des réservations ;
- `MAP_FIXED` sur une zone déjà projetée : remise à zéro ;
- `madvise(MADV_DONTNEED)` : les pages se relisent à zéro ;
- tous les conseils `madvise` connus ;
- drapeaux `MAP_NORESERVE`, `MAP_POPULATE` et `MAP_STACK`.

Un refus de protection par le noyau est journalisé sans faire échouer l’appel. Une demande d’exécution est refusée proprement.

Nouvelles lignes du journal :
- `MMAP`, `MUNMAP`, `MPROTECT`, `MADVISE` : les 160 premiers appels.
- `MMAP_FAIL … reason=…`, `MPROTECT_FAIL`, `MADVISE_FAIL`, `ALIGNED_ALLOC_FAIL` : tous les échecs, avec la mémoire déjà projetée.
- `CRASH`, `CRASH_REGS`, `CRASH_FRAME`, `CRASH_MAPPED` : en cas de plantage, le thread fautif écrit lui-même dans `boot.log` son nom, PC, LR, adresse fautive (en offsets libunity), registres et pile d’appels, puis le programme se ferme. Atmosphère ne produit alors plus de rapport séparé.
- `DIAG_START` : le diagnostic démarre maintenant dès le chargement de libmain, avant l’initialisation de la mémoire de Unity.

## Version 0.32 : réservations d’adresses

Le journal 0.31 montre la cause exacte. Pour chacun de ses tas, Unity réserve 512 Mo en `PROT_NONE`, en garde 256 Mo alignés et n’en engage que 1 à 16 Mo. La 0.31 adossait chaque réservation à de la vraie mémoire. Après cinq tas (2,5 Go), `MMAP_FAIL reason=heap_exhausted` apparaît et l’allocateur renvoie NULL, d’où le plantage à `unity+0xbbb2a8`.

En 0.32, une réservation `PROT_NONE` d’au moins 1 Mo ne prend que des adresses, dans la région de pile du processus (`virtmemFindStack`). Les pages reçoivent de la mémoire du tas seulement quand Unity les engage (`mprotect` en lecture-écriture ou `MAP_FIXED`) : chaque plage d’un seul tenant passe par un seul `svcMapMemory`. `munmap` rend la mémoire, et les adresses coupées en tête ou en queue. Si la région d’adresses est pleine, la réservation retombe sur l’ancien mode, adossé au tas (`MMAP_RESERVE_FALLBACK`).

Nouvelles lignes du journal :
- `VA_REGION stack=… size=…` : taille de la région d’adresses disponible.
- `MMAP_RESERVE`, `MPROTECT_RESERVED … committed=…`, `MADVISE_RESERVED`, `MMAP_FIXED_RESERVED` : réservations et engagements.
- `COMMIT_FAIL`, `UNMAP_GRANULE_FAIL`, `VA_REKEEP_FAIL` : refus du noyau ou mémoire épuisée.

## Version 0.33 : réservations économes

Le journal 0.32 (`preuves/boot-switch-0.32.log`) montre que la région de pile ne fait que 1,9 Go (`VA_REGION size=0x78000000`). Deux réservations de 512 Mo y entrent. Les suivantes retombent sur le tas, à 512 Mo de vraie mémoire chacune. Au bout de cinq, le tas est vide (`heap_exhausted`) et le thread `UnityMain` plante sur un pointeur NULL (`unity+0xbc7a24`).

La 0.33 change deux choses :
- **Seulement la moitié utile.** Unity demande 2 × S − 4 Ko pour en garder S aligné, puis rend la tête et la queue. La couche reconnaît ce motif et renvoie directement une adresse alignée sur S, en ne réservant que S. Le `munmap` de la queue, jamais prise, est ignoré (`MUNMAP_GHOST`).
- **Une deuxième région.** Quand la région de pile est pleine, la réservation passe dans la région ASLR, qui fait des centaines de Go. Les pages y sont engagées comme mémoire de code projetée en lecture-écriture, par le même mécanisme que le chargement des bibliothèques.

Nouvelles lignes du journal :
- `MMAP_RESERVE … kept=… region=stack|aslr` : `kept` est la taille vraiment réservée. Les réservations `aslr` sont toujours journalisées.
- `COMMIT_FAIL … code=1 chunks=N` : refus d’un engagement dans la région ASLR. Un N de plusieurs centaines indiquerait une limite de handles.
- `UNMAP_CODE_FAIL` : échec de libération dans la région ASLR.

## Version 0.34 : textes Android

Le journal 0.33 (`preuves/boot-switch-0.33.log`) valide la mémoire : 10 tas réservés (2 dans la région de pile, 8 dans la région ASLR) pour 63 Mo réellement engagés. La première image (`UNITY_PLAYER_FRAME_ENTER n=0`) est atteinte. Le plantage suivant vient de `Build.MANUFACTURER` : le champ simulé renvoyait NULL, et Unity lit ce texte sans le vérifier.

La 0.34 corrige trois points :
- **Textes Java simulés.** Tout membre Java simulé de type `String` renvoie désormais un vrai texte : `Nintendo`, `Switch`, la langue `fr`, etc., ou une chaîne vide.
- **Lecture d'un texte NULL.** `GetStringUTFChars(NULL)` renvoie `""` et le journalise.
- **Appels système.** `mmap` accepte `MAP_GROWSDOWN`, et `sched_setaffinity` réussit.

Nouvelles lignes du journal : `UNITY_JNI_STUB_STRING classe membre "valeur"` et `UNITY_JNI_NULL_STRING`.

## Version 0.35 : boîte de dialogue d'Unity

Le journal 0.34 (`preuves/boot-switch-0.34.log`) ne montre plus de plantage. Unity construit une boîte de dialogue Android (`AlertDialog$Builder setTitle/setMessage`), puis son thread principal attend un clic qui ne vient jamais. Juste avant, il a cherché une bibliothèque (`ClassLoader.findLibrary`), qui renvoyait NULL.

Ce que change la 0.35 :
- **Texte de la boîte.** Chaque texte passé à un objet Java simulé est journalisé (`UNITY_JNI_STUB_TEXT classe.méthode "texte"`) : le titre et le message de la boîte apparaissent dans le journal.
- **Objets simulés.** `new` sur une classe simulée renvoie un objet (`UNITY_JNI_STUB_NEW`). Une méthode qui renvoie sa propre classe (style constructeur) renvoie l'objet lui-même.
- **Appels Java simples.** `getClass()` renvoie la classe de l'objet. `findLibrary("x")` renvoie `libx.so` (`UNITY_JNI_FIND_LIBRARY`).

## Version 0.36 : tas sans mémoire de code, vrai boot.config

Le journal 0.35 (`preuves/boot-switch-0.35.log`) montre une nouvelle limite. La console n'accorde qu'environ huit objets « mémoire de code » au programme. Le neuvième engagement dans la région ASLR est refusé (`COMMIT_FAIL … rc=0xce01 code=1 chunks=8`), et un thread d'Unity plante (`unity+0xbc0914`). Le journal montre aussi qu'Unity lit `bin/Data/boot.config` par Java (`AssetManager.open` puis `Scanner`), et qu'il recevait un texte vide.

Ce que change la 0.36 :
- **Région de pile.** La région ASLR n'est plus utilisée. Les tas sont placés directement sur les emplacements alignés libres de la région de pile, tous parcourus (environ 6 à 7 tas). Les adresses n'y coûtent rien tant qu'Unity ne les engage pas.
- **Tas de secours.** Au-delà, chaque tas est adossé au tas du programme, mais pour 256 Mo seulement, alignés, au lieu de 512 Mo (`MMAP_RESERVE_HEAP`). La queue jamais prise est ignorée au `munmap`, quelle que soit la sorte de tas.
- **Vrai boot.config.** `AssetManager.open` renvoie le vrai contenu du fichier de l'APK (`UNITY_JNI_ASSET_OPEN`). `Scanner.next()` le rend à Unity (`UNITY_JNI_SCANNER_TEXT`).

## Version 0.37 : chargement de libil2cpp

Le journal 0.36 (`preuves/boot-switch-0.36.log`) valide la mémoire : 5 tas dans la région de pile, 4 tas de 256 Mo adossés au tas du programme, aucun échec. Le vrai `boot.config` est lu (195 octets). La boîte de dialogue d'Unity dit enfin : **« Error — Failed to load Il2CPP. »**. Unity demande `findLibrary("il2cpp")`, puis `dlopen("libil2cpp.so")`, que le port refusait : seul `libunity.so` était rendu exécutable, avec des constantes propres à ce fichier.

Ce que change la 0.37 (`source/guest_modules.c`) :
- **dlopen des bibliothèques du jeu.** `dlopen` d'une bibliothèque de l'APK (`libil2cpp.so`, `libc++_shared.so`, `lib_burst_generated.so`, `libswappywrapper.so`) la rend exécutable à son premier appel.
  1. L'image préparée au démarrage est recopiée.
  2. Ses relocations sont refaites pour l'adresse finale, y compris les pointeurs vers d'autres bibliothèques du jeu, chargées d'abord.
  3. Chaque segment est projeté avec ses droits ELF.
  4. `DT_INIT` et `DT_INIT_ARRAY` sont exécutés.
- **dlsym.** Il cherche le symbole dans la table de hachage GNU de la bibliothèque.
- **Déroulement des exceptions.** `dl_iterate_phdr` et `dladdr` donnent désormais l'adresse réelle de `libunity.so` et des bibliothèques chargées, et non plus celle de leur copie de travail. Les exceptions C++ en ont besoin.

Nouvelles lignes du journal : `DLOPEN_MODULE`, `MODULE_MAPPED nom base=… relocations=…`, `MODULE_INIT` et `MODULE_INIT_DONE`, `DLSYM_MODULE_MISS`, `DLOPEN_FAIL`, et en cas d'échec `MODULE_MAP_FAIL`, `MODULE_RELOC_FAIL`, `MODULE_VA_FAIL`.

## Version 0.38 : stockage

Le journal 0.37 (`preuves/boot-switch-0.37.log`) montre que `libil2cpp.so` est chargé : `MODULE_MAPPED libil2cpp.so … relocations=625357`, puis ses 22 initialiseurs s'exécutent. Unity affiche ensuite une nouvelle boîte : **« Not enough storage space to install required resources. »**. Juste avant, `getExternalFilesDir` renvoyait un objet vide. `getExternalStorageState()` et `MEDIA_MOUNTED` renvoyaient tous deux `""`. `String.equals` répondait toujours « faux ».

Ce que change la 0.38 :
- **Dossiers Android.** `getExternalFilesDir`, `getObbDir`, `getDataDir` et `getNoBackupFilesDir` renvoient `sdmc:/switch/gambonanza/files`. `getExternalCacheDir` renvoie `…/cache`.
- **État du stockage.** `getExternalStorageState()` et `MEDIA_MOUNTED` valent `mounted`.
- **Réponses aux membres Java simulés** (`UNITY_JNI_STUB_SCALAR`) :
  - `String.equals` compare vraiment les textes ;
  - `File.exists`, `isDirectory`, `canRead`, `canWrite` et `mkdirs` répondent vrai ;
  - `getFreeSpace` et `getUsableSpace` répondent 16 Go.
- **Espace libre.** `statfs` et `statvfs` répondent toujours avec l'espace de la carte SD, en blocs de 4 Ko, quel que soit le chemin demandé. Les premiers appels sont journalisés (`STATFS path=… total=… avail=…`).

## Version 0.39 : chemins de fichiers

Le journal 0.38 (`preuves/boot-switch-0.38.log`) montre que le stockage est bien déclaré « monté » (`String.equals -> 1`), mais le message « Not enough storage space » revient. Aucun `statfs` n'est appelé. Juste avant, Unity demande `File.getParent()` de son dossier de fichiers, et le port répondait `""`. Au premier lancement, Unity copie dans ce dossier des fichiers d'Il2CPP présents dans l'APK. Avec un chemin vide, la copie échoue, et Unity l'annonce comme un manque d'espace.

Ce que change la 0.39 :
- **Chemins du dossier de fichiers.** Pour le dossier de fichiers et le cache :
  - `getParent()` renvoie `sdmc:/switch/gambonanza` ;
  - `getName()` renvoie `files` ou `cache` ;
  - `getCanonicalPath()` et `toString()` renvoient le chemin complet.
- **Journal des accès aux fichiers** (200 lignes au plus) :
  - `FILE_FOPEN` en écriture ou en échec ;
  - `FILE_MKDIR` à chaque création ;
  - `FILE_ACCESS`, `FILE_OPENDIR`, `FILE_RENAME` et `FILE_STAT` en échec ;
  - `FILE_OPEN` en écriture ou en échec.

## Version 0.40 : ressources extraites sur la carte SD

Le journal 0.39 (`preuves/boot-switch-0.39.log`) montre la vraie cause du message « Not enough storage space ». Unity ouvre les fichiers de l'APK comme des fichiers ordinaires, par des chemins du type `…/game.apk/assets/bin/Data/data.unity3d`, `…/unity_app_guid` ou `…/Managed` (`FILE_STAT`, `FILE_OPEN errno=2`). Il veut recopier `Managed` dans `files/il2cpp`. Sur la console, ces chemins n'existent pas : la copie échoue.

Ce que change la 0.40 :
- **Ressources extraites.** Les ressources de l'APK (`assets/`, 23 fichiers, 58 Mo) sont extraites sur la carte SD dans `switch/gambonanza/apk/assets/…`. `validation/preparer-essai.sh` le fait automatiquement.
- **Redirection des chemins.** Tout chemin `sdmc:/switch/gambonanza/game.apk/…` est redirigé vers `sdmc:/switch/gambonanza/apk/…` pour `open`, `fopen`, `stat`, `lstat`, `access`, `opendir` et `realpath`. L'APK lui-même reste lisible comme archive, pour le chargeur et pour `AAssetManager`.

- **Copie de premier lancement.** La copie qu'Unity fait au premier lancement est faite à l'avance : `Managed/` (Metadata, Resources) et `unity_app_guid` vont dans `files/il2cpp/` (15 Mo). Si Unity attend une autre disposition, il refera la copie lui-même. Il le peut maintenant, grâce à la redirection.

Contenu attendu de la carte SD :
- `switch/gambonanza/gambonanza-probe.nro`
- `game.apk`
- `apk/assets/bin/Data/…`
- `files/il2cpp/…`

## Version 0.41 : chemins Unix et journal des lectures et écritures

Le journal 0.40 (`preuves/boot-switch-0.40.log`) montre qu'Unity fait maintenant sa copie lui-même. Il crée `files/il2cpp/Resources`, ouvre le premier fichier en écriture, puis affiche encore « Not enough storage space ». On y voit aussi le chemin `…/game.apk/sdmc:/switch/gambonanza/files/il2cpp/unity.ver`. Unity ne reconnaît pas `sdmc:/…` comme absolu, puisqu'il ne commence pas par `/`, et le colle derrière le chemin de l'APK.

Ce que change la 0.41 :
- **Chemins Unix.** Tous les chemins donnés au jeu sont en forme Unix : `/switch/gambonanza/files`, `…/cache`, `…/game.apk` et le dossier parent. Le programme se place au début dans `sdmc:/`, pour que ces chemins mènent à la carte SD. Une ligne le vérifie : `UNIX_PATHS chdir=0 stat=1` attendu. La redirection vers `apk/` et la lecture de l'APK comme archive acceptent les deux formes.
- **Journal des lectures et écritures.** Il s'ajoute au journal des fichiers :
  - `FILE_WRITE` pour une écriture courte ou en échec ;
  - `FILE_READ`, `FILE_LSEEK`, `FILE_FTRUNCATE` et `FILE_FSYNC` en échec ;
  - `FILE_UNLINK`, `FILE_RMDIR` et `FILE_REMOVE` à chaque appel.

## Version 0.42 : projection des fichiers ordinaires

Le journal 0.41 (`preuves/boot-switch-0.41.log`) valide les chemins Unix (`UNIX_PATHS chdir=0 stat=1`). Unity recopie lui-même `Managed` dans `files/il2cpp` (Resources, Metadata), écrit `unity.ver`, et la boîte « Not enough storage space » ne s'affiche plus. Les lancements suivants peuvent réutiliser cette copie. Le blocage suivant est `MMAP_FAIL len=0xbf4000 prot=1 flags=0x1 reason=setup`, la projection en lecture de `global-metadata.dat` (12,5 Mo). La lecture positionnée (`guest_read_at`) ne savait lire que dans l'APK, et refusait les fichiers ordinaires de la carte SD.

Ce que change la 0.42 :
- **Lecture positionnée.** Elle marche aussi pour les fichiers ordinaires de la carte SD : déplacement, lecture complète, puis retour à la position d'origine.
- **Projection.** `mmap` d'un fichier (`global-metadata.dat`, `data.unity3d`…) en copie maintenant le contenu en mémoire.

## Version 0.43 : messages d'Unity et ramasse-miettes

Le journal 0.42 (`preuves/boot-switch-0.42.log`) montre qu'Unity réutilise sa copie (`unity.ver` est reconnu) et projette `global-metadata.dat` en mémoire. Puis le journal s'arrête net : ni plantage ni surveillance, et aucun rapport Atmosphère. Trois angles morts expliquent ce silence :
- Les messages Android d'Unity et d'IL2CPP (`__android_log_print`) partaient vers `stderr`, invisible sur la console.
- `abort()` et `exit()` fermaient le programme sans trace.
- `sigaction` n'acceptait que SIGUSR1 et SIGUSR2. Or le ramasse-miettes Boehm d'IL2CPP installe des gestionnaires SIGPWR et SIGXCPU à son démarrage, et appelle `abort()` en cas de refus : c'est la cause la plus probable.

Ce que change la 0.43 :
- **Messages Android.** Ils vont dans `boot.log` (`ALOG niveau tag: texte`) : tous les avertissements et erreurs, et les 3000 premiers autres. `__assert2`, `android_set_abort_message`, `syslog` et l'échec de la protection de pile y vont aussi.
- **Sorties du programme.** `GUEST_ABORT caller=…` et `GUEST_EXIT code=… caller=…` sont écrits avant de quitter.
- **Signaux.** `sigaction` enregistre un gestionnaire pour n'importe quel signal. `pthread_kill` vers un autre thread répond ESRCH (« thread disparu »), sans faire échouer l'appelant, et le note une fois (`THREAD_KILL_UNSUPPORTED`).
- **Ramasse-miettes.** `GC_DONT_GC=1` est défini au démarrage : il ne collecte jamais, puisqu'il ne peut pas arrêter les autres threads. La mémoire du jeu ne fait que croître ; à surveiller avec `WATCHDOG_ALIVE mapped=`.
- **Gestionnaire de plantage.** Il écrit directement sur le descripteur du journal, sans verrou, et ne peut donc plus se bloquer. Les adresses dans les autres bibliothèques sont nommées (`il2cpp+0x…`).

## Version 0.44 : tas d'Unity dans la région ASLR

Le journal 0.43 (`preuves/boot-switch-0.43.log`) va plus loin :
- Unity écrit ses messages (`ALOG I Unity: Device Model 'Nintendo Switch'…`).
- IL2CPP démarre et lance son thread `GC Finalizer`, puis Unity lance ses threads `Job.Worker`.

Puis le même plantage qu'en 0.35 (`unity+0xbc0914`, adresse fautive `0x4000f`). Cette fois, seuls 3 emplacements alignés de la région de pile étaient libres : les piles des threads, placées au hasard, occupent les autres. Les tas de secours de 256 Mo ont épuisé le tas du programme après 1,25 Go (`MMAP_FAIL … heap_exhausted`). L'allocateur d'Unity a reçu une adresse nulle et a écrit à `0x40000`.

Ce que change la 0.44 :
- **Région ASLR.** Quand la région de pile est pleine, les tas d'Unity vont dans la région ASLR (`MMAP_RESERVE … region=aslr`). Les pages engagées y sont projetées par `svcMapProcessCodeMemory`, puis passées en lecture-écriture par `svcSetProcessMemoryPermission`. C'est le mécanisme qui charge déjà `libunity.so` et `libil2cpp.so`. Contrairement aux objets « mémoire de code » de la 0.35, il n'a pas de limite de nombre.
- **Coût.** Seules les pages engagées coûtent de la mémoire. La libération se fait par granule de 64 Ko (`svcUnmapProcessCodeMemory`).
- **Tas de secours.** Le tas de secours de 256 Mo ne sert plus qu'en dernier recours.

## Risques connus pour la suite

- **Ramasse-miettes IL2CPP (Boehm).** Il suspend les autres threads par signaux, ce que la console ne délivre pas. Depuis la 0.43, les collectes sont désactivées (`GC_DONT_GC`). Pour une longue partie, il faudra suspendre les threads autrement, avec `svcSetThreadActivity` et le contexte des threads.
- **Résolution.** La fenêtre reste en 1280 × 720 en mode portable comme en station.
- **Protection Play** (`libpairipcore.so`). Cette bibliothèque de l’APK n’est ni chargée ni modifiée par le port. Si le jeu en dépendait, le port s’arrêterait là : son contournement n’est pas prévu.

## Version 0.45

- **0.44 crash, fixed:** Unity crashed at `unity+0x7a86bc` because `NewByteArray` returned NULL. The fake JNI now provides real Java arrays (slots 171–214 and 222/223, logged as `UNITY_JNI_ARRAY`).
- **`/dev/urandom` and `/dev/random`** now read from the console's random generator.
- **Faster launch:**
  - `boot.log` is fully buffered (64 KiB) and written to the SD card at most every 200 ms. If the game crashes, the pending text is still written before the crash report.
  - The ~960 per-initializer lines are replaced by one `UNITY_INIT_DONE` line.
  - The display test runs only when **L is held** at launch. It used to run by default, costing a GPU start-up and about half a second.
- **Timing:** `BOOT_MS stage=… ms=…` lines (start, inspect, bind, unity_map, jni_onload, first_frame) show where the launch time goes.
- **What to do:** launch normally without holding anything, wait for the menu or the crash, then send `boot.log`.

## Version 0.46

- **0.45 result:** Unity reached its first frame about 9.8 s after launch, then crashed while building the OBB path (`…/main.<version>.com.strayfawnstudio.gambonanza.obb`). Unity sizes that stack buffer from `String.length()`, which the fake JNI answered with 0. Writing the path overflowed the 32-byte buffer and corrupted a pointer: the faulting address `0x6f2e617a6e616e6f` is the text "onanza.o".
- **Fix:** `String.length/isEmpty/hashCode/startsWith/endsWith/contains/indexOf` now return real values, and JNI slot 164 (`GetStringLength`) is filled in.
- **Faster launch:** the SHA-256 of `game.apk` (87 MB) is done once. The file `apk.verified` (hash + size + date) lets later launches skip it; delete it to force a new check.
- **Timing:** `BOOT_MS` lines now also cover `apk_check` and each decompressed library (libunity, libil2cpp…), to see what makes up the 9.6 s before Unity starts.
- **What to do:** launch twice. The second launch shows the time saved by the cache.

## Version 0.47

- **0.46 result:**
  - The APK cache works: `apk_check` is done at 39 ms (about 3.7 s saved).
  - Unity's first frame comes at 6.0 s.
  - Unity then creates its **EGL context and window surface** (`EGL_MAKE_CURRENT ok=1`).
  - It then crashes at `unity+0x7caf20` (read at NULL+0xe8). The Swappy frame-pacing object is NULL because `dlopen("libswappywrapper")` failed: Unity asks for the name without `.so`, and `findLibrary` was producing `liblibswappywrapper.so`.
- **Fixes:**
  - `dlopen` accepts `x`, `libx` and `libx.so`, the way Android's linker does.
  - `findLibrary` no longer doubles the `lib` prefix.
- **Faster launch:** after a verified launch, the `verify_apk_assets` self-test (decompressing 12.5 MB of metadata, about 2 s) and the dependency report are skipped. A new `assets_ready` mark shows the gain.
- **What to do:** launch normally (`apk.verified` is already on the card), then send `boot.log`.

## Version 0.48

- **0.47 result:**
  - Unity's first frame comes at 3.7 s (6.0 s in 0.46). `assets_ready` is at 54 ms.
  - Swappy loads (`SwappyWrapperInit() succeeded`).
  - Same crash at `unity+0x7caf20`: Unity's global UI looper is NULL. In `JNI_OnLoad`, `ALooper_forThread()` returned NULL ("Couldn't retrieve native ALooper for UI thread"). On Android, Java prepares the main thread's Looper before any native code runs.
- **Fixes:**
  1. The UI looper is prepared on the main thread before `JNI_OnLoad`, and run between frames (Unity's pipe callbacks and Choreographer frame callbacks).
  2. **Anticipated:** the port's pipes now answer `poll()` and `O_NONBLOCK`. libnx's `poll()` only knows sockets, and a read on an empty pipe used to block forever. The looper drains its wake pipe until EAGAIN.
  3. **Anticipated:** stub integer fields return real values: `SDK_INT=33`, `targetSdkVersion=34`, the `SCREEN_ORIENTATION_*` constants, and the screen size and density. `SDK_INT=0` sent Unity and Swappy down Android 4 paths (Java Choreographer, whose callbacks never arrive).
- **Mac tests:** MEMORY_LAYER, POSIX_TAIL_BATCH, and the new `validation/test_looper.c` (pipe callback + frame callback) all pass.
- **What to do:** launch normally, then send `boot.log`. Look for `UI_LOOPER prepared=1` and `UNITY_JNI_STUB_INT`.

## Version 0.49

- **0.48 result:**
  - No crash: `UI_LOOPER prepared=1`, `SDK_INT=33`, and Unity runs **2 full frames** (nativeRender returns `keep=1`).
  - At frame 3, the main thread blocks on a condition variable for good. Unity (`bitter/jnibridge/JNIBridge`) creates a Java proxy for `Handler$Callback` and `Choreographer$FrameCallback`, starts a `HandlerThread`, sends a `Message` and waits for `handleMessage`. With no Java, nothing ever answered.
  - Side issues: FMOD can't open audio output (no sound for now), and a C# `NullReferenceException` / "Downloads failed" (network, harmless offline).
- **Fix: a minimal Java runtime** (`java_bridge.inc`):
  - JNIBridge proxies (pointer + interfaces kept), `Handler`, `Message` (`obtainMessage`, `sendToTarget`, `sendMessage*`, `post*`), `Choreographer.getInstance/postFrameCallback(Delayed)` and `Long`.
  - A "Java" thread (created like a guest thread, with its own Looper) runs messages, Runnables and `doFrame` callbacks on the 60 Hz grid, through the real native `JNIBridge.invoke`.
  - `FromReflectedMethod` returns the method ID, so Unity recognises `handleMessage`/`doFrame`.
- **Anticipated, memory:** Java arrays are now freed on `DeleteLocalRef`/`DeleteGlobalRef` (with a hold count for global refs). The table used to fill up after about 49,000 arrays, a few minutes of play.
- **What to do:** launch, wait, then send `boot.log`. Look for `JAVA_PROXY_NEW`, `JAVA_THREAD_START rc=0`, `JAVA_DISPATCH …handleMessage`, and frame lines beyond n=2.

## Version 0.50

- **Résultat 0.49 : premières images affichées.**
  - Le mini-environnement Java fonctionne : `handleMessage`, puis `doFrame` en continu.
  - Unity présente ses premières images (`EGL_SWAP ok=1`, 3 images) puis termine l'écran de démarrage (`hidePreservedContent`).
  - Plantage au chargement de la première scène, dans le rendu de l'interface (UI Canvas, `unity+0xa340ec`). L'index lu vaut `0xF0018240`, c'est-à-dire les 32 bits bas d'un pointeur voisin : une donnée écrasée ou recyclée.
- **Cause probable, anticipée :** Unity signale `SystemInfo CPU = ARM64, Cores = 0, Memory = 0mb`. Il ne trouvait ni `/proc/cpuinfo`, ni `/proc/meminfo`, ni `/sys/devices/system/cpu`, et `sysconf` ne donnait pas la mémoire. Des tableaux par cœur dimensionnés à 0 peuvent corrompre la mémoire voisine.
- **Corrections :**
  1. Fichiers système virtuels, générés au lancement dans `switch/gambonanza/sys/` puis redirigés : 3 cœurs Cortex-A57 (0-2, 1020 MHz) et la mémoire réelle du processus. `sysconf` renvoie 3 cœurs et les pages physiques et libres.
  2. `JNI_OnLoad` des bibliothèques chargées par Unity (libil2cpp) est maintenant appelé, comme le fait `System.loadLibrary` (le journal montrait « IL2CPP: Java VM not initialized », probable cause des `NullReferenceException` en C#).
  3. Rapport de plantage enrichi : balayage de la pile (`CRASH_STACK`) et mémoire pointée par les registres (`CRASH_MEM`).
- **Tests Mac :** MEMORY_LAYER, POSIX_TAIL_BATCH et LOOPER réussis.
- **À faire :** lancer, attendre ~30 s, puis envoyer `boot.log`. Vérifier `SYS_FILES cores=3`, `SystemInfo … Cores = 3` et `MODULE_JNI_ONLOAD name=libil2cpp.so`.

## Version 0.51

- **Résultat 0.50 : plus de plantage.**
  - Unity voit `Cores = 3, Memory = 3189mb`, et `JNI_OnLoad` de libil2cpp est appelé.
  - Le jeu tourne environ 25 s, jusqu'à la sortie + et − : 1 479 images calculées, 1 475 présentées.
  - **Écran noir :** Unity répète `Screen position out of view frustum … (Camera rect 0 0 0 0)`. L'écran mesurait 0×0, parce que `Display.getWidth/getHeight` et `WindowMetrics.getBounds().width/height` renvoyaient 0.
- **Corrections :**
  1. Géométrie d'écran : 1280×720 pour `getWidth/getHeight`, `Rect.width/height` et les champs `Rect`/`Point`/`DisplayMetrics`. `Display.getRefreshRate` vaut 60 Hz (les flottants étaient toujours 0). `Configuration` : orientation paysage, `fontScale=1`, `uiMode`, `touchscreen` doigt, `screenLayout`.
  2. Les champs flottants (`GetFloatField`) sont pris en charge.
  3. `SharedPreferences.get*(clé, défaut)` renvoie la valeur par défaut au lieu de 0/NULL. Les PlayerPrefs du jeu partent ainsi de leurs vrais défauts (volume, réglages…).
  4. Mémoire libre réaliste dans `/proc/meminfo` (le journal annonçait 3 Mo libres). Les fichiers CPU sont écrits une seule fois (0,3 s gagnées par lancement).
- **À faire :** lancer, regarder l'écran, attendre ~30 s, puis envoyer `boot.log` en disant ce qui s'est affiché.

## Version 0.52

- **Résultat 0.51 : toujours un écran noir.**
  - Le jeu tourne (1 278 images, 1 274 présentées, ~30 fps visés) et le C# s'exécute (DOTween, contrôles tactiles).
  - Unity écrit `[FrameRate] … screen 0x0` et `Camera rect 0 0 0 0` (4 483 fois). `Screen.width/height` valent donc 0, alors que `ANativeWindow` répond 1280×720.
- **Cause probable :** l'ordre de démarrage. Le port annonçait la surface (`nativeRecreateGfxState` + `nativeSendSurfaceChangedEvent`) **avant** `nativeResume`. Sur Android, l'activité reprend d'abord, puis la SurfaceView signale sa création et sa taille.
- **Corrections :**
  1. Ordre Android : `init` → `nativeConfigurationChanged(Configuration)` → `nativeOrientationChanged(2, 0)` (paysage naturel, rotation 0) → `nativeResume` → surface → `nativeSendSurfaceChangedEvent` → `nativeFocusChanged(true)`.
  2. L'annonce de surface est renvoyée aux images 3 et 30.
  3. Nouveaux repères dans le journal : `NATIVE_WINDOW_SIZE` (taille demandée par Unity) et la taille réelle de la surface EGL (`EGL_WINDOW_SURFACE … size=`).
- **À faire :** lancer, regarder l'écran ~30 s, puis envoyer `boot.log` en disant ce qui s'affiche.

## Version 0.53

- **Résultat 0.52 : écran noir et aucun son.**
  - **Cause de l'écran noir :** la surface EGL de la fenêtre se déclare en **0×0** (`EGL_WINDOW_SURFACE … size=0x0`), alors que la `NWindow` mesure 1280×720. Mesa ne dimensionne la surface qu'au premier tampon ; Unity lit cette taille une seule fois et dessine dans un viewport vide (`Camera rect 0 0 0 0`, 6 148 fois).
  - **Son :** `FMOD failed to initialize the output device (60)`. FMOD n'a jamais ouvert `libaaudio.so`. `ro.build.version.sdk` était vide (niveau d'API 0, donc pas d'AAudio). `AudioManager.getProperty` renvoyait `""` et `Integer.parseInt` renvoyait 0. Enfin, l'émulation AAudio refusait toute fréquence autre que 48 kHz, alors que FMOD demande 24 000 Hz.
- **Corrections :**
  1. `eglQuerySurface` est enveloppé : pour une surface de fenêtre, une largeur ou hauteur ≤ 0 est remplacée par la taille de la `NWindow`, soit 1280×720. Trace : `EGL_QUERY_SURFACE`.
  2. `ANativeWindow_setBuffersGeometry(0,0)` garde la taille courante, comme sur Android. Trace : `NATIVE_WINDOW_GEOMETRY`.
  3. Propriétés système Android : `ro.build.version.sdk=33`, `release=13`, fabricant, modèle, etc. Les propriétés inconnues sont tracées (`SYSPROP_MISS`).
  4. Les constantes `AUDIO_SERVICE`, `PROPERTY_OUTPUT_SAMPLE_RATE` et `PROPERTY_OUTPUT_FRAMES_PER_BUFFER` portent leurs vraies chaînes. `getProperty` répond 48000 Hz et 256 trames.
  5. `Integer.parseInt` et `Long.parseLong` sont réellement exécutés (slots `CallStaticIntMethod` 129 à 131, trace `UNITY_JNI_PARSE`).
  6. AAudio accepte toute fréquence demandée et sort à 48 kHz, comme un vrai appareil. Traces : `AAUDIO_OPEN`, `AAUDIO_START` et `DLOPEN_PROVIDER`.
- **Tests Mac :** MEMORY_LAYER, POSIX_TAIL_BATCH et LOOPER réussis.
- **NRO :** `sortie/sd/switch/gambonanza/gambonanza-probe.nro`, SHA-256 `bf441a2b…ca9b`.
- **À faire :** copier le NRO sur la carte. Lancer, regarder l'écran et écouter ~30 s, puis envoyer `boot.log`.

## Version 0.54

- **Résultat 0.53 : le jeu se charge et s'affiche !** Écran 1280×720 à 30 fps, et FMOD ouvre la sortie AAudio à 48 kHz.
  - Les contrôles ont du retard, le bouton « Play » ne réagit pas et seuls les crédits sont accessibles.
- **Cause :** Unity copie chaque événement tactile avec `MotionEvent.obtain(event)` pour le traiter sur son thread de jeu. Cet appel renvoyait NULL (173 × `CallStaticObjectMethodV unsupported`), donc les touchers étaient perdus.
  - `InputDevice.getDeviceIds()` renvoyait NULL, donc Unity ne connaissait ni l'écran tactile ni la manette.
  - Chaque image écrivait aussi des lignes `JNI.PushLocalFrame` dans le journal (7 107 lignes), avec une écriture sur la carte SD toutes les 200 ms.
- **Corrections :**
  1. `MotionEvent.obtain` et `KeyEvent.obtain` copient l'événement dans un anneau de 256 événements.
  2. `getDeviceIds` renvoie `[1, 2]` (écran tactile, manette).
  3. **Curseur Joy-Con**, car le jeu est conçu pour le tactile :
     - le stick gauche déplace une flèche dessinée par-dessus l'image ;
     - **A** touche l'écran sous la flèche (maintenir A et bouger le stick pour glisser) ;
     - **B** équivaut au bouton Retour d'Android ;
     - la croix directionnelle, X/Y, L/R/ZL/ZR et le stick droit restent des touches de manette ;
     - l'écran tactile fonctionne toujours, et la flèche se cache quand on le touche.
  4. Moins de traces par image. Un résumé `INPUT_SUMMARY` est écrit toutes les ~30 s : nombre de touchers appui / glissé / relâché et de touches.
- **Tests Mac :** MEMORY_LAYER, POSIX_TAIL_BATCH et LOOPER réussis.
- **NRO :** SHA-256 `d4d770b4…2c8d`, copié sur la carte.
- **À faire :** tester le curseur (stick gauche + A) sur « Play », puis l'écran tactile en mode portable, et envoyer `boot.log`.

## Version 0.55

- **Résultat 0.54 :**
  - **Délai :** nettement réduit.
  - **Touchers :** ils arrivent enfin à Unity (`handled=1`). Crédits, Discord et Quitter réagissent, mais « Play » ne fait rien.
  - **Curseur Joy-Con :** il s'affiche, mais l'utilisateur préfère la navigation manette d'avant.
- **Cause de « Play » :** `IOException: File exists` à chaque lancement. Le jeu sauvegarde dans `save.x.tmp`, puis le renomme en `save.x`. Sous POSIX, `rename` remplace la destination ; sur la carte SD (FAT), le pilote refuse avec EEXIST. Sur la carte, `save.version.tmp` (11 h 29) n'a jamais remplacé `save.version` (01 h 53). La sauvegarde échoue, et le lancement de partie avec.
- **Corrections :**
  1. `rename` remplace un fichier existant (ou un dossier vide), comme sous Linux. Trace : `FILE_RENAME … replaced=1`.
  2. Contrôles : retour au mapping manette de la 0.53 (A/B/X/Y, croix, sticks). Le curseur est retiré. Le correctif `MotionEvent.obtain` est conservé.
  3. **Moins d'usure de la carte SD :**
     - le journal est vidé toutes les 200 ms pendant le démarrage, puis toutes les **10 s** une fois le jeu lancé ;
     - un plantage écrit toujours les lignes en attente ;
     - le journal est vidé aussi en quittant vers HOME (`APP_FOCUS lost`) ;
     - `WATCHDOG_ALIVE` n'est écrit que toutes les 60 s en jeu ;
     - les traces par image `JNI.PushLocalFrame` sont limitées depuis la 0.54.
- **Tests Mac :** MEMORY_LAYER, POSIX_TAIL_BATCH et LOOPER réussis.
- **NRO :** SHA-256 `ccde0361…1d4c`, copié sur la carte.
- **À faire :** appuyer sur « Play », jouer un peu, quitter, relancer et vérifier que la sauvegarde est reprise. Puis envoyer `boot.log`.

## Version 0.56

- **Résultat 0.55 :**
  - **Fonctionne :** « Play », la sauvegarde et le reste semblent fonctionner (rapport de l'utilisateur).
  - **Stick gauche :** il ne fonctionne pas.
  - **Démarrage :** le D-pad met un moment à répondre après le lancement.
  - Le log 0.55 n'a pas été récupéré : la carte n'était pas montée.
- **Cause du stick :** Unity construit les axes d'une manette Android à partir de `InputDevice.getMotionRanges()`. Cet appel renvoyait NULL (log 0.53), donc la manette n'avait aucun axe. Les mouvements du stick étaient reçus puis ignorés. Le D-pad et les boutons passent par des touches, d'où la différence.
- **Corrections :**
  1. `getMotionRanges()` renvoie une vraie liste (`List.iterator`, `hasNext`, `next`, `size`) de `MotionRange` :
     - manette : X/Y (stick gauche) et Z/RZ (stick droit), de −1 à 1, zone morte de 0,12 ;
     - écran tactile : X de 0 à 1279, Y de 0 à 719.
  2. Délai au lancement : le journal n'est plus vidé toutes les 200 ms pendant les 150 premières images. Il passe à 10 s dès les premières images, car ces écritures sur la carte SD faisaient saccader le menu.
- **Tests Mac :** MEMORY_LAYER, POSIX_TAIL_BATCH et LOOPER réussis.
- **NRO :** SHA-256 `5b87c1c3…e7dd`, dans `sortie/sd/switch/gambonanza/`. À copier sur la carte.
- **À faire :** tester le stick gauche dans les menus et en jeu, et dire si le délai du D-pad au lancement a disparu. Envoyer `boot.log`.

## Version 0.57

- **Résultat 0.56 :**
  - Le stick gauche est toujours inutilisable.
  - Au lancement, les Joy-Con ne répondent pas pendant ~30 s (`INPUT_SUMMARY … keys=0/0` à 900 et 1800 images), puis ils fonctionnent.
  - Le jeu tourne à 60 fps (`target 60, measured 16,67 ms`).
- **Causes :**
  1. **Stick :** Unity parcourt bien les 4 `MotionRange`, mais demande d'abord leur classe (`GetObjectClass`). Le port répondait « unknown object », donc aucun axe n'était lu.
  2. **Manette au lancement :** la manette était lue uniquement comme joueur 1 ou en mode portable (`padInitializeDefault`). Des Joy-Con détachés ou réattribués n'étaient pas lus tant qu'ils n'étaient pas joueur 1.
- **Corrections :**
  1. `GetObjectClass` renvoie `InputDevice$MotionRange`, `java/util/ArrayList` et `java/util/Iterator` pour les objets d'axes.
  2. Toute manette connectée est lue (`padConfigureInput(8, …)` + `padInitializeAny`). Nouvelles traces : `PAD_CONNECTED` et `PAD_FIRST_INPUT … after_ms=`.
  3. Titre du NRO : « Gambonanza NX » (sans « essai Unity »). Icône : la jaquette du jeu, en JPEG 256×256 (`projet/icon.jpg`).
  4. Écritures inutiles bloquées :
     - les données Unity de `files/Unity/` (archives d'Analytics, PerformanceReporting) reçoivent EACCES (`FILE_WRITE_DISCARDED`) ;
     - les sauvegardes du jeu ne sont pas concernées ;
     - `sys/meminfo` n'est réécrit que si son contenu change (mémoire libre arrondie à 64 Mo).
- **Tests Mac :** MEMORY_LAYER, POSIX_TAIL_BATCH et LOOPER réussis.
- **NRO :** SHA-256 `39e506e4…38f2`, copié sur la carte.
- **À faire :**
  - vérifier le titre et l'icône dans le menu homebrew ;
  - vérifier la manette dès le lancement et le stick gauche (menus et jeu) ;
  - envoyer `boot.log`.

## Version 0.58

- **Résultat 0.57 : le jeu est jouable.**
  - Les parties, la boutique, le gachapon et le cimetière fonctionnent.
  - Le stick gauche envoie ses mouvements (483 en ~90 s).
  - La manette répond dès la première pression (`PAD_CONNECTED 1` à 0 ms, `PAD_FIRST_INPUT` à la première touche).
  - Les écritures Unity Analytics sont bien refusées (`FILE_WRITE_DISCARDED`).
- **Seul problème signalé :** dans la boutique, le jeu affiche « Y » pour verrouiller ou déverrouiller un objet, mais c'est le bouton X du Joy-Con qui agit.
- **Cause :** Android suit la disposition Xbox (`BUTTON_X` à gauche, `BUTTON_Y` en haut), alors que le Joy-Con a X en haut et Y à gauche. Le port traduisait par étiquette ; le jeu nomme ses invites par position (« Y » = bouton de gauche).
- **Correction :** X et Y sont traduits par position. Le X du Joy-Con (en haut) devient `BUTTON_Y` (100), et le Y (à gauche) devient `BUTTON_X` (99). A et B ne changent pas.
- **Tests Mac :** MEMORY_LAYER, POSIX_TAIL_BATCH et LOOPER réussis.
- **NRO :** SHA-256 `bf47e86a…1ab4`, copié sur la carte.
- **À faire :** vérifier le verrouillage en boutique avec Y. Vérifier aussi que les autres invites (A/B) correspondent aux boutons, puis envoyer `boot.log`.

## Version 0.59

- **Résultat 0.58 :**
  - La correspondance X/Y est correcte.
  - Le bouton − ne fait rien : il envoyait `BUTTON_SELECT`, que le jeu ignore.
  - Le titre « (essai Unity) » est toujours visible.
- **Titre :** le NRO s'appelle bien « Gambonanza NX ». C'est le lanceur CardsNX qui avait mémorisé l'ancien nom au premier lancement (0.52), dans `config/CardsNX/lists.json`. L'entrée a été corrigée sur la carte, avec une sauvegarde en `lists.json.avant-gambonanza`.
- **Corrections et optimisations :**
  1. − = Retour Android (KEYCODE_BACK, source clavier).
  2. Processeur en mode chargement rapide (1785 MHz) pendant la décompression des bibliothèques et l'initialisation d'Unity. Retour au mode normal à la première image, car ce mode bride le GPU. Trace : `CPU_BOOST`.
  3. Chaque appel JNI non pris en charge n'est journalisé que 20 fois.
- **Nettoyage du projet :**
  - supprimés car régénérables : `projet/build/`, l'ELF, les `.DS_Store` ;
  - archivés dans `archives/branche-windows-et-anciens-journaux.tar.gz` : la branche Windows/deko3d (`projet/native`, `vendor/deko3d`, test d'état, empreintes Windows) et les journaux antérieurs à la 0.50 ;
  - README, REPRISE et COMPILATION réécrits pour la branche APK ;
  - `validation/compiler-elf.sh` ne compile plus que la branche APK.
- **Tests Mac :** MEMORY_LAYER, POSIX_TAIL_BATCH et LOOPER réussis, après une recompilation complète.
- **NRO :** SHA-256 `4f3aedff…4e42`, copié sur la carte.
- **À faire :**
  - vérifier le titre dans CardsNX et le bouton − ;
  - noter si le chargement est plus rapide (`CPU_BOOST` et `BOOT_MS` dans `boot.log`) ;
  - envoyer `boot.log`.

## Version 0.60

- **Demande :** réactiver le ramasse-miettes IL2CPP. Sans lui, la mémoire augmentait d'environ 33 Mo par minute.
- **Pourquoi il était désactivé :** le ramasse-miettes Boehm d'IL2CPP met en pause tous les threads avant de nettoyer, au moyen de signaux POSIX (`pthread_kill` avec SIGPWR pour suspendre, SIGXCPU pour reprendre). Horizon n'a pas de signaux. Le port ignorait donc ces appels, et le premier nettoyage aurait bloqué le jeu indéfiniment. D'où `GC_DONT_GC`.
- **Correction : signaux émulés (`port_signals.c`)**
  - Chaque thread a ses propres masques et signaux en attente. `pthread_kill` marque le signal en attente et réveille le thread visé (`svcSignalToAddress`).
  - Le thread exécute le gestionnaire du jeu à son prochain « point sûr ». Ces points sûrs sont placés dans toutes les attentes du port : futex (découpé en tranches de 20 ms), sommeils, boucle d'événements, tube, pont Java, file de rendu. Aucun point sûr ne tient de verrou du port.
  - `sigprocmask` et `sigsuspend` sont réels. Le gestionnaire de suspension de Boehm attend donc vraiment le signal de reprise.
  - Un thread devient joignable dès qu'il appelle `pthread_self`, ce que Boehm fait avant de le signaler.
- **Échappatoire :** créer le fichier vide `switch/gambonanza/gc_off` sur la carte rétablit l'ancien comportement (`GC_DONT_GC`). Le journal l'indique : `GC enabled (signals at safe points)` ou `GC_DONT_GC set (gc_off present)`.
- **Nouveau test Mac `test_signaux` :**
  - 200 arrêts et reprises de 4 threads, chacun dans une situation différente (calcul, long sommeil, attente conditionnelle, calcul pur) ;
  - vérifie que chaque thread est vraiment figé pendant l'arrêt ;
  - résultat : 1600 signaux, 1600 livrés, arrêt le plus long 1,5 ms.
- **Autres tests Mac :**
  - MEMORY_LAYER, POSIX_TAIL_BATCH et LOOPER réussis ;
  - POSIX_TAIL vérifie maintenant qu'un `sigsuspend` exécute un signal en attente ;
  - les modules non testés sont remplacés par `validation/bouchons_hote.c`.
- **NRO :** SHA-256 `aef279f5…4ff2`, copié sur la carte.
- **À vérifier dans `boot.log` après au moins 10 minutes de jeu :**
  - `SIGNAL_KILL` apparaît : le ramasse-miettes a démarré ;
  - dans `WATCHDOG_ALIVE`, `mapped` reste stable au lieu de monter, et `signals`/`delivered` augmentent ensemble ;
  - aucun `WATCHDOG_STALL` ;
  - aucune saccade ou un gel bref perceptible pendant le jeu.
- **En cas de blocage :** créer `gc_off` sur la carte pour rejouer, puis envoyer `boot.log`.

## Version 0.61

- **Résultat 0.60 :**
  - **Ramasse-miettes :** actif et sans blocage. Les premiers arrêts ont lieu dès le démarrage (`SIGNAL_KILL` 30 puis 24, soit suspension puis reprise). À la première minute, `WATCHDOG_ALIVE` indique 259 signaux et 258 livrés, le dernier étant en cours. Aucun `WATCHDOG_STALL`, jeu fluide.
  - **Mémoire :** la partie était trop courte (~2 min) pour juger de la stabilité : 1,08 Go puis 1,10 Go, sans nouveau nettoyage entre les deux relevés.
  - **Problème signalé :** le bouton − ouvre la pause comme le +, au lieu d'afficher les informations de la partie.
- **Analyse :**
  - Le jeu passe par Rewired (`Rewired_Android.dll`). Ses icônes Switch (`NintendoSwitchControllers`) associent l'action `UiSelect` à « minus » et `UiPause` à « plus ».
  - Depuis la 0.59, − envoyait Retour Android, qu'Unity traduit en Échap, d'où la pause.
  - En 0.58, − envoyait bien `BUTTON_SELECT` (109). Le journal 0.58 montre qu'à chaque appui, Unity appelle alors `KeyCharacterMap.load(device)` pour trouver un caractère. Le port renvoyait NULL (`CallStaticObjectMethodV unsupported`), et Unity abandonnait la touche avant de la transmettre comme bouton de manette.
- **Correction :**
  - `KeyCharacterMap.load` renvoie une table simulée unique, dont `get()` répond 0 (aucun caractère).
  - − envoie de nouveau `BUTTON_SELECT`, avec la source manette.
- **Tests Mac :** MEMORY_LAYER, POSIX_TAIL_BATCH, LOOPER et SIGNALS réussis.
- **NRO :** SHA-256 `2af32b57…318a`, copié sur la carte.
- **À vérifier :**
  - − affiche les informations de la partie pendant une partie, et ne met plus en pause ;
  - jouer au moins 10 minutes pour juger la mémoire (`mapped` dans `WATCHDOG_ALIVE`) ;
  - envoyer `boot.log`.

## Version 0.62

- **Résultat 0.61 :**
  - **Ramasse-miettes :** il tourne par cycles, environ 14 signaux à chaque nettoyage, soit un par thread. Aucun blocage sur ~10 min de jeu.
  - **Mémoire :** 1,12 Go à 1 min, 1,19 Go à 5 min, puis 1,19 Go encore à 9 min. La hausse est nettement moins forte qu'avec le ramasse-miettes coupé (~33 Mo/min).
- **Problèmes signalés et analyse :**
  1. **− n'ouvre toujours pas les informations de partie.** L'état `RUN_INFO` existe : le journal l'atteint une fois, au toucher, depuis la pause. Pourtant `BUTTON_SELECT` ne l'atteint pas, et Unity n'a pas appelé `KeyCharacterMap` cette fois. On ne connaît donc pas la touche Android que la définition Rewired attend pour −.
  2. **Pour passer les animations, le jeu affiche B mais il faut appuyer sur A.** Rewired reconnaît une manette Switch et affiche ses icônes selon la position des boutons. Le bouton du bas d'Android (`BUTTON_A`) s'affiche donc « B », celui de droite « A ». Même cause que X/Y en 0.58.
  3. **Le choix n'apparaît parfois pas en boutique.** Chaque passage du jeu en mode « Touch » suit un vrai toucher de l'écran, avec des compteurs `touch` qui augmentent. En mode tactile, le jeu ne surligne aucun choix. Le surlignage revient à la première touche de la manette (« Changed ControlScheme to Gamepad »). C'est le comportement du jeu, pas du port.
- **Corrections :**
  - A et B sont traduits par position : le B du Joy-Con (en bas) envoie `BUTTON_A`, le A (à droite) envoie `BUTTON_B`. Les quatre boutons de face correspondent désormais aux icônes affichées.
  - **Sonde du bouton − :** chaque appui envoie la touche candidate suivante : 109 SELECT, 110 MODE, 98 C, 101 Z, 188 à 203 (`BUTTON_1` à `BUTTON_16`), puis 4 BACK. Chaque appui est journalisé `MINUS_PROBE press=N key=K`. L'état suivant que journalise le jeu (`RUN_INFO`) indiquera la bonne touche.
- **Tests Mac :** MEMORY_LAYER, POSIX_TAIL_BATCH, LOOPER et SIGNALS réussis.
- **NRO :** SHA-256 `f33e6758…0e3d`, copié sur la carte. Le zip d'installation reste en 0.61 jusqu'à ce que − soit réglé.
- **À faire :**
  - en partie (placement des pièces), appuyer sur − une fois toutes les 2 à 3 s, une vingtaine de fois ; si les informations s’affichent, les refermer avec le bouton indiqué à l’écran, puis continuer ;
  - certaines touches candidates peuvent déclencher une autre action ; c'est attendu ;
  - vérifier que A valide et passe les animations quand le jeu affiche A ;
  - envoyer `boot.log`.

## Version 0.63

- **Résultat 0.62 :**
  - **Sonde du bouton − :** concluante. `RUN_INFO` (informations de partie) s'ouvre juste après les appuis 2 et 23, qui envoyaient tous deux `BUTTON_MODE` (110). La touche 4 (BACK) ouvre la pause, comme prévu.
  - **A/B :** l'inversion était une erreur. Les écrans du jeu affichent bien A pour valider et B pour revenir. Seule l'invite pour passer les cinématiques de boss affiche B alors qu'il faut appuyer sur A.
- **Corrections :**
  - A et B reprennent leur sens d'origine : le A du Joy-Con envoie `BUTTON_A`, le B envoie `BUTTON_B`.
  - − envoie `BUTTON_MODE` (110) et ouvre les informations de partie. La sonde est retirée.
  - La table `KeyCharacterMap` simulée de la 0.61 est conservée, car elle est sans effet sur le reste.
- **Limite connue :**
  - Dans les cinématiques de boss, l'invite indique B alors que A passe la cinématique. L'erreur vient de cette invite du jeu.
  - Le port ne peut pas la corriger à cet endroit seulement : le jeu ne journalise ni n'expose rien qui signale le début d'une cinématique, et inverser A/B partout fausse tous les autres écrans.
- **Mémoire (0.62) :** 1,07 Go à 2 min de jeu. La partie était courte.
- **Tests Mac :** MEMORY_LAYER, POSIX_TAIL_BATCH, LOOPER et SIGNALS réussis.
- **NRO :** SHA-256 `c234cffb…8b2e`, copié sur la carte. Le zip d'installation est en 0.63.
- **À vérifier :**
  - − ouvre les informations dès le premier appui ;
  - A et B se comportent comme en 0.61 ;
  - envoyer `boot.log` après une partie longue pour suivre la mémoire.

## Version 0.64 (diagnostic)

- **Résultat 0.63 :**
  - − ouvre les informations de partie, A/B sont rétablis, et le reste fonctionne normalement.
  - **Mémoire :** 1,08 Go à 1 min, puis 1,24 Go après ~10 min. Le ramasse-miettes passe environ toutes les 2 à 3 min (signaux 259 → 315). Aucun blocage.
- **Problème restant : gachapon.** Sur trois gambits proposés, le bouton « PRENDRE » du milieu n'est pas dessiné. Deux captures sont rangées dans `preuves/captures-0.63/`.
  - Le journal ne montre aucune erreur au moment du gachapon. Il ne contient que deux avertissements « Material Font Material doesn't have _Stencil property », présents ailleurs aussi.
  - **Piste :** les masques de l'interface Unity (`Mask`) dessinent avec le tampon stencil. Si la surface EGL choisie n'en avait pas, un élément masqué pourrait disparaître.
  - **Autre piste :** le bouton de l'objet sélectionné à la manette est masqué par le jeu lui-même.
- **0.64 :** journalise la configuration EGL demandée (`want_depth`, `want_stencil`) et celle de la surface d'affichage (`EGL_WINDOW_CONFIG … stencil=`). Aucun autre changement.
- **NRO :** SHA-256 `650ed9f5…a580`, copié sur la carte. Les tests Mac ne couvrent pas `group.c`, ils n'ont donc pas été relancés. Le zip reste en 0.63.
- **À faire :** au gachapon, déplacer la sélection à gauche et à droite pour voir si le bouton manquant suit la sélection, puis essayer de prendre le gambit du milieu avec A. Envoyer `boot.log`.

## Version 0.65

- **Retour sur la 0.64 :** l'utilisateur a déjà fait le test de sélection au gachapon. L'absence du bouton du milieu n'est pas un comportement voulu du jeu. La 0.64 n'a pas été lancée.
- **Correctif (piste stencil) :**
  - quand Unity choisit une configuration EGL pour fenêtre avec moins de 8 bits de stencil, le port ajoute `EGL_STENCIL_SIZE 8` à sa demande ;
  - si aucune configuration ne convient, la demande d'Unity est utilisée telle quelle ;
  - le journal note `forced_stencil=1` quand l'ajout a servi, et `EGL_WINDOW_CONFIG` indique le stencil de la surface d'affichage.
  - Les masques uGUI (`Mask`) découpent avec le stencil : sans lui, un élément masqué n'est pas dessiné.
- **NRO :** SHA-256 `34b989fc…5b27`, copié sur la carte. Les tests Mac ne couvrent pas `group.c`. Le zip reste en 0.63.
- **À vérifier :** le bouton « PRENDRE » du milieu au gachapon, l'absence de régression d'affichage, puis envoyer `boot.log` (lignes `EGL_CHOOSE_CONFIG` et `EGL_WINDOW_CONFIG`).
- **Résultat 0.65 : le bouton « PRENDRE » du milieu s'affiche au gachapon.**
  - Unity ne demandait ni profondeur ni stencil (`want_depth=-1 want_stencil=-1`). Avant la 0.65, la surface d'affichage n'avait donc pas de stencil.
  - Elle est maintenant en `rgba=8888 depth=0 stencil=8` (`forced_stencil=1`, 3 configurations au lieu de 7). Les masques uGUI fonctionnent.
  - Le zip d'installation est passé en 0.65 (`livraison/Gambonanza-NX-0.65.zip`).

## Version 1.0.0

- **Journal discret (carte SD) :**
  - en jeu, `boot.log` n'est plus vidé toutes les 10 s ;
  - il reste dans un tampon de 1 Mo, soit environ 40 min de jeu, et n'est écrit qu'en quittant, au menu HOME, en cas de plantage ou quand le tampon est plein ;
  - le démarrage reste vidé toutes les 200 ms, pour garder une trace en cas de blocage ;
  - un fichier vide `switch/gambonanza/debug` rétablit le mode détaillé (`LOG_MODE` en tête du journal).
- **Nettoyage :**
  - retirés du chargeur : les deux bibliothèques ARM64 de test (`libnxprobe`, `libnxconsumer`) et leurs contrôles exécutés à chaque démarrage (JIT de test, `DLOPEN_FIXTURE`, `PAIR_RESULT`) ;
  - retiré : le code mort du curseur de la 0.54 ;
  - archivés dans `archives/mise-au-point-0.50-0.64.tar.gz` (28 entrées) :
    - les sources de ces bibliothèques (`projet/fixture`, `fixture_image.inc`, `consumer_image.inc`) ;
    - les outils d'audit (`audit.py`, `manifest.py`, `native_symbols.py`, `make_fixture.py`, `check_pair_host.py`) ;
    - les anciens rapports (`results/unity-228.csv`, `unity-320.csv`, `audit-1.5.7.json`, `symbols.json`) ;
    - l'historique des sondes (`HISTORIQUE-APK.md`) ;
    - les journaux 0.50 à 0.63.
  - `--gc-sections` est déjà appliqué par libnx, donc pas d'option ajoutée. Le NRO passe de 6,54 à 6,53 Mo.
- **Divers :**
  - version 1.0.0, auteur « lucarchives » (menu homebrew) ;
  - commandes et fichiers `debug`/`gc_off` décrits dans `LISEZMOI-GAMBONANZA.txt`.
- **Tests Mac :** MEMORY_LAYER, POSIX_TAIL_BATCH, LOOPER et SIGNALS réussis, après une recompilation complète.
- **NRO :** SHA-256 `a2122605…9df3`, copié sur la carte. Zip : `livraison/Gambonanza-NX-1.0.zip`.
- **À vérifier sur console :**
  - le démarrage, une partie complète et le gachapon ;
  - quitter par HOME, puis relire `boot.log` : il doit contenir la partie jusqu'à la sortie.
- **Renommage :** le NRO s'appelle désormais `gambonanza.nro` (cible `TARGET := gambonanza`). L'ancien `gambonanza-probe.nro` est retiré de la carte et de `sortie/`. Le raccourci CardsNX vers l'ancien nom est à refaire. SHA-256 final (auteur lucarchives) : `74482192…f15b`.
- **Livraison :**
  - `livraison/Gambonanza-NX-1.0/` : dossier prêt à copier à la racine de la carte ;
  - `livraison/Gambonanza-NX-1.0.zip` : son équivalent zippé ;
  - sauvegardes de la carte copiées avant réinstallation dans `sauvegardes/carte-2026-12-07/`.

## Version 1.0.0 — correctif réinstallation

- **Résultat de la réinstallation manuelle : écran noir.** Le journal `preuves/boot-switch-1.0-reinstall.log` montre la suite :
  - au premier lancement, sans `files/il2cpp/unity.ver`, Unity recopie `Managed/` vers `files/il2cpp` ;
  - la copie par le Finder avait laissé sur la carte des fichiers macOS `._*` (AppleDouble), comme `._Resources` ;
  - Unity les recopie, la copie échoue, et il ouvre la boîte « Not enough storage space to install required resources » ;
  - le port n'affiche pas les boîtes de dialogue Android : `UnityMain` attend la réponse indéfiniment, d'où l'écran noir.
- **Correction :**
  - `portReadDir` masque au jeu les fichiers `._*` et `.DS_Store` ;
  - les 36 fichiers `._*` de la carte ont été supprimés, et le zip les exclut.
- **NRO :** SHA-256 `7de66b60…9d5a`, copié sur la carte, dans `sortie/` et dans `livraison/Gambonanza-NX-1.0/`, et zip refait.
- **À vérifier :** premier lancement après réinstallation : copie `files/il2cpp` réussie, puis menu du jeu.
- **Résultat du correctif : le jeu démarre après réinstallation.**
  - Unity refait la copie `files/il2cpp`, avec un arrêt de 2 s des images pendant la copie, écrit `unity.ver`, puis atteint le menu. Journal : `preuves/boot-switch-1.0.log`.
- **Second défaut repéré dans ce journal :** il s'arrête à l'initialisation. En mode discret, la sortie par HOME ne l'écrivait pas.
  - Le test de perte de focus de la boucle principale (`APP_FOCUS lost`) ne s'est jamais déclenché, dans aucune version : le système suspend le jeu à l'intérieur d'`appletMainLoop`.
  - **Correction :** un crochet libnx (`appletHook`) vide le journal quand le jeu perd le focus (HOME, veille) ou reçoit une demande de sortie. Ligne journalisée : `APP_LEAVE focus|exit swaps=N`.
  - **NRO :** SHA-256 `f8c560ce…50ad`, copié sur la carte, dans `sortie/` et dans `livraison/`, et zip refait.
- **À vérifier :** jouer, appuyer sur HOME, fermer le jeu, puis vérifier que `boot.log` contient la partie et se termine par `APP_LEAVE focus`.

## Version 1.1.0 — langue de la console et paquet multilingue

- **Langue :** le port imposait le français à `java.util.Locale` (`getLanguage`, `getCountry`, `toLanguageTag`). Il lit maintenant la langue de la console (`setGetSystemLanguage`, puis `setMakeLanguage`) et la traduit en locale Android, par exemple `en-US`, `ja-JP`, `es-419` ou `pt-BR`. Si la lecture échoue, il retombe sur `en-US`. Ligne journalisée : `CONSOLE_LANGUAGE <tag> (set=N)`.
  - Le jeu garde sa propre préférence (`CurrentLanguage` dans `settings.json`). La langue de la console ne s'applique donc qu'à une installation neuve, ou si le jeu ne l'a pas encore fixée.
- **NRO :** SHA-256 `d89f4b2d…76df`, copié sur la carte et dans `sortie/`.
- **Livraison :** `livraison/Gambonanza-NX-1.1.zip`, sans aucun fichier du jeu. Il contient le NRO et le mode d'emploi en français, anglais, espagnol, allemand et italien. Chacun y ajoute sa propre copie légale de l'APK 1.5.7, sous le nom `game.apk`.
- **À vérifier :**
  - `boot.log` contient `CONSOLE_LANGUAGE fr-FR` ;
  - une installation neuve sur une console réglée dans une autre langue démarre dans cette langue.
- **Résultat 1.1.0** (`preuves/boot-switch-1.1.log`) :
  - la langue fonctionne : `CONSOLE_LANGUAGE fr-FR (set=2)`, puis `Locale fr-FR` côté IL2CPP ;
  - le journal s'arrête encore à l'initialisation, sans `APP_LEAVE`, alors que le jeu a tourné : `save.data` est écrit 2 minutes après le dernier vidage.
- **Cause :** dans le mode de focus par défaut de libnx (`SuspendHomeSleep`), le jeu est suspendu au menu HOME sans que le crochet `OnFocusState` soit appelé. Seul le mode `SuspendHomeSleepNotify` l'appelle.

## Version 1.1.1 — journal au menu HOME

- **Correction :** `appletSetFocusHandlingMode(AppletFocusHandlingMode_SuspendHomeSleepNotify)`. La suspension au menu HOME reste la même, mais le crochet écrit maintenant le journal.
- **Contrôle de la carte :**
  - `game.apk` est conforme (SHA-256 `cbc7d2bb…db3`, `apk.verified` cohérent) ;
  - `apk/`, `files/` (il2cpp, Unity, sauvegardes) et `sys/` sont présents ;
  - 113 Go sont libres ;
  - `settings.json` contient `CurrentLanguage` = 1, un choix enregistré par le jeu.
  - Un fichier `._gambonanza.nro` laissé par la copie macOS a été supprimé. Les copies se font désormais avec `cp -X`.
  - Les sauvegardes de la 1.1 sont copiées dans `sauvegardes/carte-2026-12-07-v1.1/`.
- **NRO :** SHA-256 `9e0049d3…070d`, copié sur la carte, dans `sortie/` et dans `livraison/Gambonanza-NX-1.1/`, et zip refait.
- **À vérifier :** jouer, appuyer sur HOME, puis vérifier que `boot.log` se termine par `APP_LEAVE focus`.
- **Résultat 1.1.1** (`preuves/boot-switch-1.1.1.log`) : toujours pas d'`APP_LEAVE`. Le journal est écrit pour la dernière fois à 14:46:42, et `save.version` à 14:46:59 : le jeu a donc tourné après ce dernier vidage. Le crochet ne s'est pas déclenché, ou bien son `fflush` n'a pas atteint la carte. Le journal seul ne permet pas de trancher.

## Version 1.1.2 — journal fiable sans dépendre du crochet

- **Vidage périodique :** en mode discret, `boot.log` est maintenant vidé une fois par minute de jeu, au lieu de jamais après les 3 premières images. Cela représente quelques Ko par minute, une usure négligeable. Le mode `debug` garde son vidage toutes les 10 s.
- **Preuve du crochet :** `log_on_leave` écrit d'abord sa ligne dans `sdmc:/switch/gambonanza/leave.log`, avec `open`/`write` directement, sans passer par le verrou du FILE de `boot.log`. Elle va ensuite dans `boot.log` comme avant.
- **NRO :** SHA-256 `15adabe0…2ece`, copié sur la carte, dans `sortie/` et dans `livraison/`, et zip refait.
- **À vérifier :** jouer au moins 2 minutes, appuyer sur HOME, puis fermer le jeu.
  - `boot.log` doit contenir des lignes de partie (`INPUT_SUMMARY`, etc.).
  - Si `leave.log` existe, le crochet fonctionne.

## Version 1.1.3 — aucune écriture pendant la partie

- **Retour au mode discret strict :** à la demande du testeur, le vidage périodique de la 1.1.2 est retiré. En jeu, `boot.log` n'est plus écrit du tout. Il ne l'est qu'au démarrage, au menu HOME (crochet), en quittant, en cas de plantage ou quand son tampon de 1 Mo est plein.
- **Piste CardsNX :** le testeur lance le jeu via CardsNX, qui remplace l'écran d'accueil. Il est possible que le passage à CardsNX ne déclenche pas le message de perte de focus attendu par le crochet. À comparer avec un lancement depuis le menu homebrew officiel (R maintenu sur un jeu).
- **NRO :** SHA-256 `17c2d8ae…fcb0`, copié sur la carte, dans `sortie/` et dans `livraison/`, et zip refait.

## Version 1.1.4 — aucune écriture inutile sur la carte

- **À la demande du testeur :** pas d'écriture sur la carte SD sans nécessité.
- **`leave.log` retiré :** la ligne `APP_LEAVE` ne va plus que dans `boot.log`.
- **Démarrage :** pendant le chargement, le journal est vidé au plus une fois par seconde, au lieu de toutes les 200 ms. `diag_mark` ne force plus de vidage. Le chien de garde vide encore le tampon toutes les 250 ms au plus, ce qui protège le diagnostic en cas de blocage au démarrage.
- **Bilan des écritures du port** :

  | Quand | Écritures |
  |---|---|
  | Démarrage | `boot.log` (tronqué puis environ 1 vidage par seconde pendant environ 4 s) ; `sys/meminfo` seulement s'il change |
  | Premier lancement | extraction `apk/`, `apk.verified`, `sys/cpuinfo` et `sys/cpu/`, puis copie `files/il2cpp` par Unity |
  | Partie | rien venant du port ; seules les sauvegardes du jeu (`save.*`, `settings.json`) ; Analytics et PerformanceReporting refusés |
  | HOME, sortie, plantage | un vidage de `boot.log` |

- **Tests Mac :** MEMORY_LAYER, LOOPER et SIGNALS réussis.
- **NRO :** SHA-256 `fc708cfb…1aa0`, copié sur la carte (ancien `leave.log` supprimé), dans `sortie/` et dans `livraison/`, et zip refait.
- **Résultat 1.1.4, lancée depuis CardsNX** (`preuves/boot-switch-1.1.4-cardsnx.log`) :
  - pas d'`APP_LEAVE`, alors que le jeu a tourné (`save.version` écrit à 14:57:26, 18 s après le dernier vidage) ;
  - avec un vidage par seconde, le journal s'arrête avant la fin du démarrage, juste après `first_frame` ;
  - conclusion provisoire : depuis CardsNX, le passage en arrière-plan n'est pas signalé au jeu. Un essai depuis le menu homebrew officiel reste à faire pour confirmer.

## Version 1.1.5 — fin du démarrage écrite en une fois

- **Vidage unique à la 3e image :** juste avant que le journal devienne silencieux, le démarrage complet (les 3 premières images) est écrit sur la carte en une seule fois. Aucune écriture ne suit pendant la partie.
- **NRO :** SHA-256 `4d0c4183…06ce`, copié sur la carte, dans `sortie/` et dans `livraison/`, et zip refait.
- **À vérifier :** lancer depuis le menu homebrew officiel (R maintenu sur un jeu), jouer, appuyer sur HOME, puis fermer. Vérifier que `boot.log` contient la 3e image et qu'il se termine par `APP_LEAVE focus`.

## Version 1.1.6 — crochet APP_LEAVE retiré

- **Décision du testeur :** il ne cherche pas à suivre chaque action. Le crochet `APP_LEAVE` ne servait qu'au diagnostic, et les sauvegardes n'en dépendent pas : le jeu les écrit lui-même, comme le montre `save.version`, écrit à 14:57:26 sans `APP_LEAVE`.
- **Retiré :** le crochet `appletHook`/`log_on_leave` et le mode de focus `SuspendHomeSleepNotify`. Le port revient au mode par défaut de libnx.
- **`boot.log` n'est plus écrit qu'aux moments suivants :**
  - au démarrage, avec une écriture finale à la 3e image ;
  - en quittant par + et − ;
  - en cas de plantage ;
  - si son tampon de 1 Mo est plein.
- **Ligne `LOG_MODE` :** `quiet (boot, + and - exit or crash only)`.
- **NRO :** SHA-256 `3bd419fa…22cd8`, copié sur la carte, dans `sortie/` et dans `livraison/`, et zip refait.
