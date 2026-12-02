# V6 — Capture Direct3D 12

Depuis Godot 4.6, les nouveaux projets Windows utilisent Direct3D 12 par défaut. Ce ticket étend la capture directe sur le GPU (V4) à ce pilote, avec le même shader, le même rythme et les mêmes garde-fous.

## Ce qui change

- **Une capture, deux pilotes.** `GpuCapture` (anciennement `VulkanCapture`, `src/gpu_capture.*`) garde tout ce qui est commun : shader NV12, thread de construction, suivi des images par nombre de frames, thread de lecture, garde-fous. Ce qui dépend du pilote, c'est-à-dire les images que le CPU peut lire, passe derrière une interface (`CaptureImages`, `src/capture_images.h`) :
  - Vulkan (`src/vk_capture_images.cpp`) : inchangé, des images en tuilage linéaire dans une mémoire visible par le CPU ;
  - Direct3D 12 (`src/d3d12_capture_images.cpp`, Windows seulement), détaillé ci-dessous.
- **Les images D3D12.** Ce sont des textures `R8` sur le périphérique de Godot, dans un tas « personnalisé » en mémoire système, avec des pages en cache pour le CPU (`WRITE_BACK`, `L0`). Le GPU y écrit directement, comme pour l'image linéaire de Vulkan. Le thread de lecture en recopie les pixels avec `ID3D12Resource::ReadFromSubresource`, sans rien ajouter à la file de Godot.
- **Barrières.** Les textures sont créées pour l'accès simultané : Godot ne pose alors aucune barrière dessus, et elles reviennent d'elles-mêmes à l'état commun à la fin de chaque soumission. Si le pilote refuse cette combinaison, deux variantes de repli sont essayées ; celle retenue est donnée dans les statistiques (`d3d12_variant`).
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
- Lecture par le CPU (`ReadFromSubresource`) : environ 0,18 ms par image sur WARP, sur le thread de lecture.

## Reste à faire

- **Vrai GPU.** Une mesure avec `--rendering-driver d3d12` sur une vraie carte, avec la même commande que pour Vulkan (`docs/v2-prototype-gpu.md`, `--mode=gpudirect`). Le coût de `ReadFromSubresource` est à surveiller sur une carte dédiée, puisque les images sont en mémoire système.
- **Encodeur matériel** sur une vraie machine en Direct3D 12 (la démo affiche l'encodeur utilisé).
