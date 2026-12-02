# Développement

## Compiler

Prérequis : Python 3, SCons 4.11, un compilateur C++17 (GCC ou Clang sous Linux, MSVC sous Windows).

```bash
git clone --recursive https://github.com/quiche-lorraine/playtrail-video-godot
scons platform=linux target=template_debug     # ou platform=windows, target=template_release
```

Les sous-modules : `godot-cpp` et `thirdparty/vulkan-headers` (en-têtes officiels de Khronos, Apache-2.0, et Apache-2.0 ou MIT pour certains fichiers ; utilisés seulement à la compilation, absents de l'archive publiée). L'extension ne se lie pas à Vulkan : elle charge les fonctions à l'exécution depuis le chargeur déjà utilisé par Godot.

La bibliothèque est écrite dans `addons/playtrail_video/bin/`. `godot-cpp` (sous-module, version 10.0.0) est compilé contre l'API de **Godot 4.6** (`api_version` dans `SConstruct`), et l'extension se charge dans 4.6 et 4.7 (`compatibility_minimum = "4.6"`). La première compilation de `godot-cpp` prend quelques minutes ; la variable d'environnement `SCONS_CACHE` active un cache.

## Tester

```bash
tests/run.sh /chemin/vers/Godot_v4.6.3-stable_linux.x86_64
```

Le script vérifie l'extension dans le projet, puis qu'un projet **sans** `addons/playtrail_video/` démarre sans erreur. Il échoue au moindre `ERROR` dans la sortie.

## Problème connu : plantage de l'éditeur au premier import

À la **toute première** ouverture d'un projet qui contient l'extension (dossier `.godot/` absent), l'éditeur plante en se fermant (`SIGSEGV` dans le code de Godot). Ensuite, plus rien.

- L'extension n'y est pour rien : l'extension de test de `godot-cpp` fait la même chose, et la CI de `godot-cpp` ignore ce plantage pour la même raison.
- Ça ne touche ni le jeu lancé, ni un jeu exporté : seulement l'éditeur, une fois, à la fermeture, l'import étant déjà fait.
- Notre CI ignore donc le code de sortie de l'import, et lance les tests ensuite.

À suivre en amont ; à signaler aux studios dans la documentation d'intégration (V12).

## CI et releases

- `.github/workflows/ci.yml` : compilation Windows et Linux x86_64 (`template_debug` et `template_release`), tests headless sur Godot 4.6.3 et 4.7.2, vérification et construction de l'archive (seulement `addons/playtrail_video/`, bibliothèques comprises).
- La CI ne tourne pas sur une PR en brouillon : la passer en « Ready for review ».
- release-please, sur `main` : PR de release (`CHANGELOG.md`, `version.txt`) ; sa fusion crée le tag et la release GitHub, avec l'archive jointe.
