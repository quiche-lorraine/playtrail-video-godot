# Plan v1

Les tickets se font **dans l'ordre**, une branche `feature/...` et une PR chacun. Un ticket est fini quand sa CI est verte et que ses critères d'acceptation sont vérifiés. Les tickets marqués ⏸ attendent une validation. Les décisions prises sont en fin de document.

## V0 — Prototype de mesure de la capture

**But** : savoir, avant tout le reste, si la lecture asynchrone du viewport par Godot tient le budget de 0,1 ms par frame sur le thread principal.

- Scène `demo/v0_capture_bench/` (Forward+, 1280×720), en GDScript, qui alterne des phases sans et avec capture (A/B).
- Lecture par `RenderingDevice.texture_get_data_async()` à 30 i/s.
- Trois modes : `discard` (le callback lâche l'image : borne basse), `handoff` (un thread garde l'image comme le ferait un encodeur : cas réel), `gpucopy` (copie GPU seule, sans lecture : témoin).
- Mesures par frame : appel de la requête, callback, fenêtre de rendu (`frame_pre_draw` → `frame_post_draw`), temps occupé total. Moyenne et p95.
- Script `tools/v0/run_bench.sh` + `tools/v0/analyze.py`, utilisables sur n'importe quelle machine.
- Sur Godot 4.6 et 4.7.

**Sortie** : `docs/v0-mesures.md`. **Fait** : le budget est dépassé, le chemin B (capture directe sur le GPU) est retenu.

## V1 — Squelette de l'extension, CI et releases

- `godot-cpp` en sous-module, compilé contre l'API 4.6 ; SCons ; `src/` ; `addons/playtrail_video/playtrail_video.gdextension` (`compatibility_minimum = "4.6"`).
- Singleton `PlaytrailVideo` enregistré, qui répond seulement `get_status() == UNAVAILABLE`.
- CI GitHub Actions : compilation Windows x86_64 (MSVC) et Linux x86_64, `template_debug` et `template_release` ; tests headless qui chargent l'extension dans **4.6 et 4.7**.
- `.gitattributes` (`export-ignore`) vérifié : l'archive ne contient que `addons/playtrail_video/`.
- release-please depuis `main` ; l'archive de release est jointe à la release GitHub.

**Acceptation** : la CI produit les deux bibliothèques et l'archive ; un projet vide sans le dossier se lance sans erreur ; avec le dossier, `Engine.has_singleton("PlaytrailVideo")` est vrai.

## V2 — Prototype de capture directe sur le GPU (chemin B)

Décidé après V0 (`docs/v0-mesures.md`) : la lecture asynchrone de Godot dépasse le budget. Avant d'écrire l'API, on vérifie que le chemin B tient.

- En C++, dans l'extension : récupérer `VkDevice`, `VkQueue` et la `VkImage` du viewport (`RenderingDevice.get_driver_resource`).
- Après la frame (`frame_post_draw`), soumettre sa propre commande : barrière sur l'image, copie (puis réduction et NV12 par shader de calcul) vers un tampon visible par le CPU, barrière de retour.
- Attente de la barrière et lecture du tampon sur un thread à part.
- Vérifier la disposition (« layout ») de l'image et le partage de la file sur 4.6 et 4.7, avec un thread de rendu unique puis séparé.
- Mesure avec la scène de V0, branchée sur l'extension.

**Sortie** : `docs/v2-prototype-gpu.md` avec les chiffres. **Arrêt et validation** : si le chemin B échoue ou dépasse le budget, on s'arrête pour décider avant de continuer.

**Fait** : le chemin B tient le budget dans le conteneur (Vulkan logiciel), puis sur un vrai GPU (NVIDIA, voir `docs/v4-capture-vulkan.md`).

## V3 — API publique et machine d'états

- L'API validée le 2 décembre 2026 (`docs/propositions/api-gdscript.md` → `docs/api.md`).
- États `UNAVAILABLE`, `IDLE`, `RECORDING`, `PAUSED`, `DISABLED`, transitions, `status_changed`, avertissement unique.
- `save_clip()` rend son chemin tout de suite, et un thread d'écriture émet `clip_saved` ou `clip_failed`. Le vrai MP4 arrive en V7.
- Réglages validés et bornés (valeurs hors limites ramenées aux bornes, avec avertissement).
- Protections (Q3) : refus sans l'étiquette `playtest` et dans l'éditeur, sauf réglage explicite.
- Source et encodeur factices pour les tests (images unies, « paquets » synthétiques).

**Acceptation** : tests headless de toutes les transitions, y compris les erreurs injectées ; aucune erreur dans la sortie, un seul avertissement par session.

## V4 — Capture Vulkan

- Le chemin B, à partir du prototype de V2.
- Réduction en 720p (rapport conservé) et conversion NV12 sur le GPU (shader de calcul).
- `FramePool` à emplacements fixes ; images perdues comptées, jamais d'attente.
- Thread de rendu séparé supporté.
- Mesure intégrée du coût sur le thread principal et le thread de rendu ; la scène de mesure V0 est reprise avec l'extension.
- Pas d'à-coup au démarrage (relevé en V2 : ≈ 0,1 s) : shader livré déjà compilé en SPIR-V ou compilé sur un thread à part, ressources créées sur plusieurs frames.
- Bandes noires quand le rapport du viewport diffère, et prise en compte d'un viewport redimensionné.
- Retrait des fonctions internes `_probe_*` de V2.

**Acceptation** : moins de 0,1 ms par frame en moyenne sur le thread principal sur la machine de référence, sous 4.6 et 4.7, y compris la frame de démarrage ; images NV12 vérifiées (comparaison avec une capture de référence) ; aucune erreur des couches de validation Vulkan.

**Fait** (`docs/v4-capture-vulkan.md`) : environ 10 µs par frame en moyenne, 0,4 ms au pire démarrage compris, PSNR de 39,2 dB, aucune erreur de validation, mesurés avec llvmpipe. Sur un vrai GPU (RTX 5060 Ti, Windows) : **3,4 µs par frame en moyenne**, 128 µs au pire, aucun écart sur le thread principal.

## V5 — Encodeur Windows (Media Foundation)

- Énumération des MFT matériels, repli sur l'encodeur logiciel de Windows.
- MFT asynchrones et synchrones, NV12, débit plafonné, IDR toutes les 2 s, sans images B.
- Indisponible proprement sur les éditions « N » ou sans encodeur.

**Acceptation** : flux H.264 valide (vérifié par décodage en CI), sur au moins un encodeur matériel testé à la main et sur l'encodeur logiciel en CI.

**Fait en partie** : en CI Windows (Godot 4.6.3 et 4.7.2), l'encodeur **logiciel** de Windows encode toutes les images de synthèse (207 sur 207, 4 à 5 ms par image sur son thread), en H.264 profil Main 1280×720, et `ffmpeg` décode les clips sans erreur. **Reste à tester à la main l'encodeur matériel** (NVIDIA, AMD, Intel), dont le pilotage asynchrone ne peut pas tourner en CI faute de GPU.

Premier essai sur une vraie machine (2 décembre 2026 ; RTX 5060 Ti, Windows 11, Godot 4.6.3, rendu Vulkan) : la démo enregistre, F8 écrit le clip, et le clip se lit dans VLC. La démo affiche ensuite `mf_hardware` : c'est bien l'encodeur matériel de NVIDIA. Mais un clip de 20 s demandé en durait 31,9 : cet encodeur ignore la taille de GOP (`AVEncMPVGOPSize`) et n'émet presque pas d'images IDR, si bien que le clip commence bien plus tôt. Corrigé en demandant une image clé toutes les 2 s (`AVEncVideoForceKeyFrame`) ; la CI vérifie désormais l'écart entre images clés dans les clips. **À vérifier de nouveau sur cette machine.**

## V6 — Capture Direct3D 12

Ajouté le 2 décembre 2026 (Q5) : depuis Godot 4.6, les nouveaux projets Windows utilisent Direct3D 12 par défaut.

- Même méthode que V4 : une ressource partageable créée par l'extension (`ID3D12Resource`), confiée à Godot par `texture_create_from_extension()`, écrite par le shader NV12.
- Passage à Media Foundation sans copie CPU (ressource ouverte par D3D11, `IMFDXGIDeviceManager`).
- Même budget, mêmes protections que V4.

**Acceptation** : comme V4, sous Direct3D 12 ; clip vérifié sur au moins un encodeur matériel testé à la main.

**Fait en CI** (`docs/v6-capture-d3d12.md`) : sur WARP (GPU logiciel de Windows), PSNR de 41,6 dB face à la capture de Godot, aucune image perdue, et un clip du pipeline par défaut décodé sans erreur, sur 4.6.3 et 4.7.2. Écart avec le plan : les images passent par le CPU (thread de lecture) avant Media Foundation, comme avec Vulkan ; le passage sans copie reste une optimisation possible. Sur une vraie machine (RTX 5060 Ti) : 3,4 à 3,7 µs par frame sur le thread de rendu et PSNR de 35,8 dB, mais 17 ms par image pour la lecture par le CPU sur le thread de lecture ; avec une file de copie, 0,26 à 0,42 ms.

## V7 — Tampon circulaire, muxer MP4 et `save_clip`

- `PacketRing` (30 s par défaut), alignement sur les IDR.
- Muxer MP4 minimal, écriture en `.tmp` puis renommage, thread d'écriture.
- `save_clip(seconds)` et `clip_saved` ; plafond d'espace disque ; nettoyage des `.tmp` orphelins.

**Acceptation** : un clip de 10 s demandé après 60 s de jeu dure entre 10 et 12 s, se lit dans un lecteur standard et passe une validation (`ffprobe` en CI, outil de test seulement, pas livré).

**Fait avant V5** (décision du 2 décembre 2026 : V5 ne peut pas être testé dans le conteneur Linux). Testé avec un encodeur de test sans dépendance (I_PCM) et des images de synthèse : un clip de 6 s demandé dure 6,93 à 7,00 s, le tampon entier (10 s) 11,0 s. `ffprobe` et `ffmpeg` les lisent et les décodent sans erreur, en CI comme en local. Le pipeline complet (capture Vulkan, encodeur de test, MP4) a été vérifié sur le rendu du jeu.

## V8 — Encodeur Linux (VA-API)

- `libva` chargée dynamiquement, choix du périphérique et du point d'entrée, écriture des en-têtes H.264.
- Indisponible proprement sans VA-API ou sans profil H.264.

**Acceptation** : flux valide sur Intel (iHD) et AMD (Mesa) testés à la main ; en CI, le chemin « indisponible » est testé.

**Fait en partie** : l'encodeur est écrit (`src/vaapi_encoder.*`, `docs/architecture.md` §4.2), et c'est l'encodeur par défaut sous Linux. En CI, sans GPU, `tests/test_vaapi.gd` vérifie le chemin « indisponible » (une raison, un seul avertissement, `start()` refusé). Les SPS et PPS écrits par le module sont lus sans erreur par ffmpeg (Main, High, Constrained Baseline, 720p et 1080p). **Reste à tester à la main sur Intel et AMD** : le même script y enregistre un vrai clip (`docs/developpement.md`).

## V9 — Garde-fous de performance et de fermeture

- `PerfGuard` : budget du thread principal, chute des fps du jeu : pause puis reprise automatique, et arrêt pour la session après trois arrêts (Q4).
- Fermeture sans blocage : drapeau d'arrêt, attente bornée, threads détachés, bibliothèque épinglée.

**Acceptation** : test de fermeture pendant un encodage et pendant l'écriture d'un clip, sans attente mesurable ; test de chute de fps simulée.

**Fait** : `tests/test_guard.gd` (trois pauses et reprises, puis arrêt pour la session à la quatrième chute) et `tests/test_shutdown.gd` (63 à 75 ms entre `quit()` et la fin du processus pendant l'écriture d'un clip 720p, fermeture de Godot comprise), sur 4.6.3 et 4.7.2. Le garde-fou de coût a été vérifié sur un vrai rendu (`tools/v9/cost_guard.gd`, budget abaissé) : cadence divisée par deux, puis arrêt.

## V10 — Mode segments

- `segment_seconds` : fichiers successifs coupés sur les IDR, avec `clip_saved` pour chacun.

**Fait** : `tests/test_segments.gd`. Avec des segments de 4 s sur 13 s d'enregistrement, on obtient trois fichiers (2 s, puis environ 4 s, puis environ 4 s), contigus à 1 ms près, valides et décodés sans erreur par `ffprobe` et `ffmpeg`, sur 4.6.3 et 4.7.2.

## V11 — Capture Compatibility (OpenGL)

- PBO + `glFenceSync`, réduction par `glBlitFramebuffer`, conversion NV12.
- Mesure du coût avec la scène de mesure en Compatibility.

**Fait** (`docs/v11-capture-opengl.md`) : capture, conversion et clip vérifiés sous Mesa llvmpipe, PSNR de 36,7 dB face à la capture de Godot, sur 4.6.3 et 4.7.2. **Le coût sur le thread de rendu n'a pas pu être mesuré** : avec un GPU logiciel, la copie se fait sur ce thread. Mesure à faire sur un vrai GPU.

## V12 — Démo, intégration et documentation

- Scène de démo : un jeu minimal avec F8 qui enregistre un clip.
- `docs/api.md`, `docs/integration.md` : préréglages d'export « Playtest » et « Release », filtre d'export, vérification que le build Release ne contient aucun code natif.
- Documentation des licences (Media Foundation, libva, et OpenH264 si retenu).

**Fait** :
- `demo/clip_demo/` est la scène principale du projet ; F8 sauve un clip.
- `docs/integration.md` couvre les préréglages, le filtre d'export, la vérification d'un build Release et l'état par plateforme ; `docs/licences.md` couvre les licences.
- Les fonctions `_test_*`, le backend factice, la source de synthèse et l'encodeur de test ne sont compilés que dans les builds `template_debug`.

## Après la v1

- Encodeur logiciel de secours sous Linux (OpenH264 de Cisco), si le besoin se confirme.

## Dans les deux autres dépôts

- **SDK** : détection du module, appel de `start()` quand les trois conditions sont réunies, `save_clip()` sur F8, erreur et crash, file d'envoi des clips, effacement après envoi.
- **Plateforme** : activation par playtest, vidéo dans la liste de ce qui est collecté, réception et stockage des clips, rétention.

Voir `docs/propositions/contrat-video.md`.

## Décisions

Prises le 2 décembre 2026.

- **Q2 — Encodeur logiciel sous Linux. Tranchée : pas de secours en v1.** Sans VA-API, le module est indisponible. OpenH264 (binaire de Cisco chargé à l'exécution) reste possible après la v1, si le besoin se confirme.
- **Q3 — Protections par défaut. Tranchée : oui.** Refus de démarrer sans l'étiquette `playtest` et dans l'éditeur, sauf réglage explicite.
- **Q4 — Chute des fps. Tranchée : pause et reprise automatique**, avec au plus trois arrêts par session avant l'arrêt définitif.
- **Plan après V0. Tranché : capture directe sur le GPU (chemin B)**, avec le prototype V2 avant l'API.
- **Dépendance Vulkan-Headers. Tranchée : acceptée.** En-têtes officiels de Khronos (Apache-2.0, certains fichiers Apache-2.0 ou MIT), en sous-module, utilisés seulement à la compilation, absents de l'archive publiée.
- **Q5 — Direct3D 12. Tranchée : un ticket après la capture Vulkan** (V6, après l'encodeur Media Foundation dont il dépend).
- **API GDScript. Validée telle quelle** (`docs/api.md`).
- **Réglages par défaut. Validés** : 720p, 30 i/s, 3 Mbit/s au plus, 30 s en mémoire, 500 Mo au plus sur disque ; clips de 20 s côté SDK.
- **Release 0.1.0. Attendre un encodeur** : la PR de release reste ouverte jusqu'à ce que le module enregistre vraiment sur au moins une plateforme.
- **Contrat de données vidéo. Validé tel quel** (`docs/propositions/contrat-video.md`), à reporter dans les dépôts `playtrail` et `playtrail-sdk-godot`.
- **Travail dans les autres dépôts. Décidé le 3 décembre 2026** : la même session peut modifier `playtrail` et `playtrail-sdk-godot`, en suivant le `CLAUDE.md` de chacun (la règle « on ne modifie jamais les deux autres dépôts depuis ici » est retirée).
- **V5. Développé et vérifié avec la CI Windows** (encodeur logiciel de Windows) ; l'encodeur matériel sera testé à la main.
- **Ordre des tickets. V7 avant V5** : V5 (Windows) ne se teste pas dans le conteneur Linux ; il attend une machine Windows.
- **Mesure sur un vrai GPU. Plus tard** : notée comme à faire dans `docs/v2-prototype-gpu.md` et `docs/v4-capture-vulkan.md`. Faite le 2 décembre 2026 pour Vulkan sur NVIDIA (`docs/v4-capture-vulkan.md`) ; restent AMD, Intel et OpenGL.
