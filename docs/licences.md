# Licences

Le module est sous licence **MIT** (`LICENSE`, copiée dans `addons/playtrail_video/LICENSE`).

## Ce qui est livré dans `addons/playtrail_video/`

| Élément | Licence | Note |
|---|---|---|
| Code du module (`src/`) | MIT | |
| godot-cpp (lié statiquement) | MIT | sous-module `godot-cpp`, version 10.0.0 ; son avis de licence est livré dans `addons/playtrail_video/THIRD_PARTY_NOTICES.md` |

Rien d'autre n'est lié au module.

## Ce que le module utilise sur la machine, sans le livrer

| Élément | Licence | Note |
|---|---|---|
| Chargeur Vulkan | — | celui de Godot, chargé à l'exécution |
| OpenGL | — | le contexte de Godot, fonctions chargées à l'exécution |
| Media Foundation (V5) | composant de Windows | encodeur matériel du fabricant, ou logiciel de Windows ; absent des éditions « N » |
| libva (V8) | MIT | chargée dynamiquement si elle est présente ; le pilote VA-API est celui du système |

Le module **ne contient aucun encodeur H.264 à lui** : il s'appuie sur ceux du système (Windows) et du pilote graphique (Linux). Il ne contient ni x264 ni FFmpeg (règle 3 de `CLAUDE.md`).

## Seulement pour compiler ou tester

| Élément | Licence | Note |
|---|---|---|
| Vulkan-Headers (Khronos) | Apache-2.0 (certains fichiers Apache-2.0 ou MIT) | sous-module `thirdparty/vulkan-headers`, en-têtes seulement, rien de livré |
| En-têtes de libva (Intel) | MIT | sous-module `thirdparty/libva` (2.22.0) et `thirdparty/libva-generated/va/va_version.h`, produit à partir de son modèle ; en-têtes seulement, rien de livré |
| SCons | MIT | outil de compilation |
| FFmpeg (`ffprobe`, `ffmpeg`) | LGPL ou GPL selon la distribution | outils de test en CI : ils vérifient les clips, ne sont ni liés ni livrés |

## Encodeur de test

`PcmTestEncoder` (images clés en I_PCM, sans compression) est écrit dans le dépôt. Il n'est compilé que dans les builds `template_debug` et n'est jamais livré dans un build release (vérifié : aucune trace dans `libplaytrail_video.linux.template_release.x86_64.so`).

## OpenH264

Non utilisé (décision Q2). S'il l'était un jour, seul le binaire distribué par Cisco serait chargé, jamais une compilation à nous : la couverture des brevets ne vaut que pour ce binaire.
