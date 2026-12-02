# V6 — Capture Direct3D 12

Depuis Godot 4.6, les nouveaux projets Windows utilisent Direct3D 12 par défaut. Ce ticket étend la capture directe sur le GPU (V4) à ce pilote, avec le même shader, le même rythme et les mêmes garde-fous.

## Ce qui change

- **Une capture, deux pilotes.** `GpuCapture` (anciennement `VulkanCapture`, `src/gpu_capture.*`) garde tout ce qui est commun : shader NV12, thread de construction, suivi des images par nombre de frames, thread de lecture, garde-fous. Ce qui dépend du pilote, c'est-à-dire les images que le CPU peut lire, passe derrière une interface (`CaptureImages`, `src/capture_images.h`) :
  - Vulkan (`src/vk_capture_images.cpp`) : inchangé, des images en tuilage linéaire dans une mémoire visible par le CPU ;
  - Direct3D 12 (`src/d3d12_capture_images.cpp`, Windows seulement), détaillé ci-dessous.
- **Les images D3D12 et leur lecture**, selon l'architecture que rapporte Direct3D 12 (l'autre façon sert de repli ; la façon retenue est dans les statistiques, `d3d12_readback`) :
  - **carte dédiée** (`copy_queue`) : des textures `R8` en mémoire vidéo. Une fois passée la barrière de Godot pour la frame qui les a écrites, le thread de lecture les copie dans un tampon de lecture (`READBACK`, mémoire système en cache) avec **sa propre file de copie**, attend cette copie sur son thread, puis lit le tampon. Rien n'est ajouté à la file de Godot ;
  - **mémoire unifiée** (`cpu_heap` : GPU intégré, WARP) : des textures dans un tas « personnalisé » en mémoire système (`WRITE_BACK`, `L0`), où le GPU écrit directement, lues avec `ID3D12Resource::ReadFromSubresource`. Rapide là (0,2 ms par image sur WARP, contre 16 ms avec la file de copie), mais 17 ms par image sur une carte dédiée (voir plus bas).
- **Barrières.** Les textures sont créées pour l'accès simultané : Godot ne pose alors aucune barrière dessus, et elles reviennent d'elles-mêmes à l'état commun à la fin de chaque soumission, ce qui permet à la file de copie de les lire. Si le pilote refuse cette combinaison, d'autres variantes sont essayées ; celle retenue est donnée dans les statistiques (`d3d12_variant`).
- **Fermeture.** Une barrière (`ID3D12Fence`) est signalée sur la file de Godot, puis attendue **500 ms au plus**. Au-delà, les images sont gardées jusqu'à la fin du processus plutôt que libérées trop tôt (règle 2).
- **Pas de nouvelle dépendance.** Direct3D 12 est atteint par ses interfaces COM, sur le périphérique de Godot : pas de bibliothèque d'import, aucune DLL chargée par le module.

## Écart avec le plan

Le plan prévoyait de passer la texture **directement** à l'encodeur matériel de Media Foundation, sans copie CPU (ressource partagée ouverte par D3D11). V6 passe d'abord par le CPU, comme Vulkan :

- tout le reste du pipeline (encodeur, tampon, MP4, garde-fous) est partagé et déjà vérifié, et l'encodeur logiciel de secours de Windows ne prend que des images en mémoire ;
- la copie se fait sur le thread de lecture, jamais sur le thread principal ni sur le thread de rendu.

Le passage sans copie reste une optimisation possible si une mesure sur un vrai GPU montre que la copie pèse.

## Mesures en CI (WARP)

Les machines Windows de GitHub n'ont pas de GPU : Godot y tourne en Direct3D 12 sur **WARP**, le GPU logiciel de Windows (« Microsoft Basic Render Driver », niveau 12_0). Les chiffres de temps ne valent donc pas pour une vraie machine ; la vérification porte sur l'exactitude.

| | Capture seule | Pipeline complet (Media Foundation) |
|---|---|---|
| Variante retenue | accès simultané, état initial « render target » | idem |
| Images capturées / perdues | 61 / 0 | 128 / 0 |
| Thread de rendu, moyenne par frame | 21 µs | 13 µs |
| Thread de rendu, pire frame (démarrage compris) | 0,24 ms | 0,11 ms |
| Construction (thread à part) | 7 ms | 10 ms |
| PSNR face à la capture de Godot | **41,6 dB** | |

- Le clip produit par le pipeline par défaut du module (capture choisie selon le rendu, encodeur Media Foundation) est lu et décodé sans erreur par `ffprobe` et `ffmpeg`.
- Lecture par le CPU (première version, `ReadFromSubresource`) : environ 0,18 ms par image sur WARP, sur le thread de lecture.

## Mesure sur un vrai GPU (2 décembre 2026)

RTX 5060 Ti (Direct3D 12, niveau 12_0), Ryzen 7 5800X, Windows 11, Godot 4.6.3, scène `full` avec 300 objets, jeu à 60 i/s, capture à 30 i/s, 3 cycles de 10 s. Première version (tas en mémoire système, `ReadFromSubresource`).

| | Valeurs (trois phases) |
|---|---|
| Thread de rendu, moyenne par frame | **3,7 / 3,5 / 3,4 µs** |
| Thread de rendu, pire frame | 95 / 66 / 78 µs |
| Images capturées / perdues | 360 par phase / 0 |
| Thread principal, avec et sans capture | 1,17 contre 1,15 ms (+17 µs ± 7) |
| PSNR face à la capture de Godot (`--static=1`) | 35,8 dB |
| **Lecture par le CPU (`ReadFromSubresource`)** | **17,2 ms par image** |

Le thread de rendu tient le budget comme avec Vulkan (3,4 µs sur la même carte). Mais lire une texture d'un tas en mémoire système sur une carte dédiée est très lent : 17 ms par image sur le thread de lecture, soit la moitié d'un cœur à 30 i/s. D'où la file de copie sur les cartes dédiées, qui ramène cette lecture à une copie GPU et une lecture de mémoire en cache.

Même carte, même protocole, avec la file de copie (`d3d12_readback` : `copy_queue`) :

| | Valeurs (trois phases) |
|---|---|
| **Lecture (copie GPU, attente, lecture du tampon)** | **0,28 / 0,42 / 0,26 ms par image** (p95 0,39 à 0,64 ms) |
| Thread de rendu, moyenne par frame | 4,1 / 4,0 / 4,7 µs |
| Thread de rendu, pire frame | 96 / 58 / 115 µs |
| Images capturées / perdues | 357 à 360 par phase / 0 |
| Thread principal, avec et sans capture | 1,44 contre 1,42 ms (+28 µs ± 12) |

La lecture coûte 40 à 65 fois moins qu'avec le tas en mémoire système. Le thread principal reste sous le budget de 100 µs. La machine était plus chargée pendant cette mesure que pendant les précédentes : une frame sans capture y prenait 1,42 ms contre 1,15 ms, et la copie de référence de 3,7 Mo 808 µs contre 612 µs. L'écart de +28 µs n'est donc pas comparable tel quel aux mesures Vulkan. La CI teste les deux façons sur WARP (la file de copie y est forcée par `PLAYTRAIL_VIDEO_D3D12_READBACK=copy_queue`, réglage des builds de debug seulement).

## Reste à faire

- **Encodeur matériel** sur une vraie machine en Direct3D 12 (la démo affiche l'encodeur utilisé).
