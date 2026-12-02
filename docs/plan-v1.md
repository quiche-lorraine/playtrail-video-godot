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

**Fait** : le chemin B tient le budget dans le conteneur (Vulkan logiciel). Une mesure sur un vrai GPU reste à faire.

## V3 — API publique et machine d'états ⏸ (API et contrat à reconfirmer avant de commencer)

- L'API validée (`docs/propositions/api-gdscript.md` → `docs/api.md`).
- États `UNAVAILABLE`, `IDLE`, `RECORDING`, `DISABLED`, transitions, `status_changed`, avertissement unique.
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

## V5 — Encodeur Windows (Media Foundation)

- Énumération des MFT matériels, repli sur l'encodeur logiciel de Windows.
- MFT asynchrones et synchrones, NV12, débit plafonné, IDR toutes les 2 s, sans images B.
- Indisponible proprement sur les éditions « N » ou sans encodeur.

**Acceptation** : flux H.264 valide (vérifié par décodage en CI), sur au moins un encodeur matériel testé à la main et sur l'encodeur logiciel en CI.

## V6 — Tampon circulaire, muxer MP4 et `save_clip`

- `PacketRing` (30 s par défaut), alignement sur les IDR.
- Muxer MP4 minimal, écriture en `.tmp` puis renommage, thread d'écriture.
- `save_clip(seconds)` et `clip_saved` ; plafond d'espace disque ; nettoyage des `.tmp` orphelins.

**Acceptation** : un clip de 10 s demandé après 60 s de jeu dure entre 10 et 12 s, se lit dans un lecteur standard et passe une validation (`ffprobe` en CI, outil de test seulement, pas livré).

## V7 — Encodeur Linux (VA-API)

- `libva` chargée dynamiquement, choix du périphérique et du point d'entrée, écriture des en-têtes H.264.
- Indisponible proprement sans VA-API ou sans profil H.264.

**Acceptation** : flux valide sur Intel (iHD) et AMD (Mesa) testés à la main ; en CI, le chemin « indisponible » est testé.

## V8 — Garde-fous de performance et de fermeture

- `PerfGuard` : budget du thread principal, chute des fps du jeu : pause puis reprise automatique, et arrêt pour la session après trois arrêts (Q4).
- Fermeture sans blocage : drapeau d'arrêt, attente bornée, threads détachés, bibliothèque épinglée.

**Acceptation** : test de fermeture pendant un encodage et pendant l'écriture d'un clip, sans attente mesurable ; test de chute de fps simulée.

## V9 — Mode segments

- `segment_seconds` : fichiers successifs coupés sur les IDR, avec `clip_saved` pour chacun.

## V10 — Capture Compatibility (OpenGL)

- PBO + `glFenceSync`, réduction par `glBlitFramebuffer`, conversion NV12.
- Mesure du coût avec la scène de mesure en Compatibility.

## V11 — Démo, intégration et documentation

- Scène de démo : un jeu minimal avec F8 qui enregistre un clip.
- `docs/api.md`, `docs/integration.md` : préréglages d'export « Playtest » et « Release », filtre d'export, vérification que le build Release ne contient aucun code natif.
- Documentation des licences (Media Foundation, libva, et OpenH264 si retenu).

## Après la v1

- Encodeur logiciel de secours sous Linux (OpenH264 de Cisco), si le besoin se confirme.

## Hors de ce dépôt (propositions seulement)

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

## Questions ouvertes

- **Q5 — Direct3D 12 sous Windows.** Depuis Godot 4.6, les nouveaux projets Windows utilisent Direct3D 12 par défaut. Le chemin Vulkan ne les couvre pas. Proposition : un ticket « Capture Direct3D 12 » après V4 (même méthode, ressource partageable confiée à Godot, passée sans copie à Media Foundation). Sans lui, le module serait indisponible sur la plupart des jeux 4.6+ sous Windows.
