# Développement

## Compiler

Prérequis : Python 3, SCons 4.11, un compilateur C++17 (GCC ou Clang sous Linux, MSVC sous Windows).

```bash
git clone --recursive https://github.com/quiche-lorraine/playtrail-video-godot
scons platform=linux target=template_debug     # ou platform=windows, target=template_release
```

Les sous-modules : `godot-cpp`, `thirdparty/vulkan-headers` (en-têtes officiels de Khronos, Apache-2.0, et Apache-2.0 ou MIT pour certains fichiers) et `thirdparty/libva` (en-têtes de libva, MIT). Ces en-têtes ne servent qu'à la compilation et sont absents de l'archive publiée. L'extension ne se lie pas à Vulkan : elle charge les fonctions à l'exécution depuis le chargeur déjà utilisé par Godot.

La bibliothèque est écrite dans `addons/playtrail_video/bin/`. `godot-cpp` (sous-module, version 10.0.0) est compilé contre l'API de **Godot 4.6** (`api_version` dans `SConstruct`), et l'extension se charge dans 4.6 et 4.7 (`compatibility_minimum = "4.6"`). La première compilation de `godot-cpp` prend quelques minutes ; la variable d'environnement `SCONS_CACHE` active un cache.

## Tester

```bash
tests/run.sh /chemin/vers/Godot_v4.6.3-stable_linux.x86_64
```

Le script vérifie, dans l'ordre :

- l'extension dans le projet ;
- l'API (backend factice) ;
- les clips MP4 (encodeur de test et images de synthèse) ;
- le mode segments (fichiers contigus) ;
- l'encodeur VA-API : sur une machine sans VA-API (la CI), qu'il est proprement indisponible ; avec VA-API, un vrai clip ;
- le garde-fou de performance (chute de fps simulée) ;
- la fermeture pendant l'écriture d'un clip (moins de 1,5 s entre `quit()` et la fin du processus) ;
- qu'un projet **sans** `addons/playtrail_video/` démarre sans erreur. Il échoue au moindre `ERROR` dans la sortie et à plus d'un avertissement par session.

Les clips sont vérifiés avec `ffprobe` et `ffmpeg` s'ils sont installés (`apt install ffmpeg`). Ce sont des **outils de test seulement** : ils ne sont ni liés ni livrés, et leur licence ne touche pas le module.

Pour voir un clip du vrai rendu, il faut un affichage et Vulkan :

```bash
xvfb-run -a godot --path . -s res://tools/v7/vulkan_clip.gd -- --mode=render --phase-s=60
```

## Tester VA-API à la main (Linux, Intel ou AMD)

La CI n'a pas de GPU : l'encodage VA-API ne se vérifie que sur une vraie machine. Il faut les paquets `vainfo` et `ffmpeg` (outils de test seulement), et le pilote VA du GPU : `intel-media-va-driver` (iHD) pour Intel, `mesa-va-drivers` pour AMD.

1. Vérifier que le GPU encode le H.264 : `vainfo` doit lister `VAProfileH264Main` (ou `High`, `ConstrainedBaseline`) avec `VAEntrypointEncSlice` ou `VAEntrypointEncSliceLP`.

   ```bash
   vainfo 2>/dev/null | grep -E "H264.*EncSlice"
   ```

2. Compiler, puis lancer le test de l'encodeur seul, sur des images de synthèse. Il doit afficher `VA-API status: 1`, puis `CLIP <durée> <chemin>`, sans `FAIL` :

   ```bash
   scons platform=linux target=template_debug
   ```

   ```bash
   godot --headless --path . -s res://tests/test_vaapi.gd
   ```

3. Vérifier le clip :

   ```bash
   ffprobe -v error -show_entries stream=codec_name,profile,width,height -show_entries format=duration "<chemin du clip>"
   ```

4. Le jeu complet : `godot --path .` lance la démo, qui enregistre avec la capture du rendu et VA-API ; F8 sauve un clip et la ligne affichée se termine par `vaapi`.

Le module essaie les GPU dans l'ordre de `/dev/dri/renderD*`. `LIBVA_DRIVER_NAME` (variable de libva) force un pilote VA si besoin.

## Problème connu : plantage de l'éditeur au premier import

À la **toute première** ouverture d'un projet qui contient l'extension (dossier `.godot/` absent), l'éditeur plante en se fermant (`SIGSEGV` dans le code de Godot). Ensuite, plus rien.

- L'extension n'y est pour rien : l'extension de test de `godot-cpp` fait la même chose, et la CI de `godot-cpp` ignore ce plantage pour la même raison.
- Ça ne touche ni le jeu lancé, ni un jeu exporté : seulement l'éditeur, une fois, à la fermeture, l'import étant déjà fait.
- Notre CI ignore donc le code de sortie de l'import, et lance les tests ensuite.

À suivre en amont ; à signaler aux studios dans la documentation d'intégration (V12).

## CI et releases

- `.github/workflows/ci.yml` : compilation Windows et Linux x86_64, tests sur Godot 4.6.3 et 4.7.2 (headless sous Linux ; Media Foundation et Direct3D 12 sous Windows), vérification et construction de l'archive (seulement `addons/playtrail_video/`, bibliothèques comprises).
- Sur une PR, seules les bibliothèques `template_debug` sont compilées (les tests s'en servent) ; les `template_release` le sont sur `main`, pour l'archive. Une PR qui ne touche que la documentation (`docs/`, fichiers `.md`) ne lance pas la CI.
- La CI ne tourne pas sur une PR en brouillon : la passer en « Ready for review ».
- release-please, sur `main` : PR de release (`CHANGELOG.md`, `version.txt`) ; sa fusion crée le tag et la release GitHub, avec l'archive jointe.
