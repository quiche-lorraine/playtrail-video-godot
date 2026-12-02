# V4 — Capture Vulkan

La capture directe validée par le prototype V2 devient le composant définitif (`src/gpu_capture.*`, classe `VulkanCapture`, devenue `GpuCapture` en V6). Le principe est décrit dans `docs/architecture.md` §3.1 ; ce ticket ajoute :

- **Aucun à-coup au démarrage.** Les images de capture, la compilation du shader (GLSL vers SPIR-V) et la création du pipeline se font sur un **thread de construction**. Les fonctions `RenderingDevice` concernées sont protégées par un verrou dans Godot, pas réservées au thread de rendu. Le thread de rendu ne fait que de petites étapes : lire les identifiants Vulkan au départ, vérifier que la construction est finie, puis confier les images à Godot.
- **Taille fixe et bandes noires.** La taille de sortie est fixée au démarrage, car un encodeur ne peut pas en changer. Si le viewport change de taille ou de proportions, l'image garde ses proportions dans la sortie, avec des bandes noires. Le décalage reste pair pour que la couleur (sous-échantillonnée 2×2) reste alignée.
- **Un « puits » d'images.** Le thread de lecture passe chaque image NV12 au puits directement depuis la mémoire GPU, sans copie intermédiaire. Le puits sera l'encodeur (V5, V8).
- **Pause.** En pause (garde-fou de performance, V9), plus rien n'est capturé.
- **Fonctions de test.** Les fonctions internes `_probe_*` de V2 sont retirées. Un backend interne « capture seule » (`_test_use_capture_backend()`) passe par l'API publique (`start()`, `stop()`) ; il compte les images au lieu de les encoder.

## Mesures

Machine et protocole de V0 et V2 : conteneur sans GPU (llvmpipe), Xeon 2,1 GHz, scène `light`, capture à 30 i/s sur un jeu à environ 37 i/s, 3 cycles de 25 s. Les chiffres sont **mesurés par l'extension** : le temps passé sur le thread de rendu, qui est le thread principal en mode par défaut.

### Thread de rendu (µs, trois phases de capture par version)

| | 4.6.3 | 4.7.2 |
|---|---|---|
| Par capture : moyenne | 19,4 / 18,7 / 19,8 | 20,8 / 18,4 / 17,0 |
| Par capture : p95 | 32,0 / 27,3 / 29,3 | 34,8 / 33,1 / 27,1 |
| Toute frame, démarrage compris : maximum | 373 / 141 / 261 | 350 / 362 / 257 |
| Frames de démarrage : maximum | 171 / 114 / 77 | 176 / 188 / 202 |
| Images capturées / perdues | 2 488 / **0** | 2 507 / **0** |

### Projection pour un jeu à 60 i/s capturé à 30 i/s

| | Moyenne par frame | p95 par frame | Pire frame |
|---|---|---|---|
| V4 | **≈ 10 µs** | ≈ 35 µs | ≈ 0,4 ms |
| Budget | 100 µs | | |
| V2 (prototype) | ≈ 12 µs | ≈ 35 µs | **77 à 103 ms au démarrage** |
| V0 (lecture de Godot, cas réel) | ≈ 330 µs | ≈ 700 µs | |

### Hors du thread de rendu

- **Construction** (thread à part) : 85 à 120 ms au premier démarrage, presque tout en compilation du shader et du pipeline par llvmpipe ; 3 à 26 ms aux redémarrages suivants (cache de shaders de Godot).
- **Passage d'une image au puits** : 17 à 21 µs en moyenne. Le puits de test lit un octet sur 256 ; c'est l'encodeur qui en fera le vrai travail.

### Vrai GPU : Windows, NVIDIA (2 décembre 2026)

Machine d'un membre de l'équipe : **GeForce RTX 5060 Ti** (Vulkan 1.4.357), Ryzen 7 5800X, Windows 11 (10.0.26200), Godot 4.6.3 officiel, scène `full` avec 300 objets, jeu plafonné à 60 i/s, capture à 30 i/s, 3 cycles de 10 s (+ 2 s de chauffe). Les trois phases sont données dans l'ordre.

| Thread de rendu (µs) | Valeurs |
|---|---|
| Toute frame : moyenne | **3,4 / 3,4 / 3,4** |
| Toute frame : p95 | 7,4 / 7,7 / 7,4 |
| Par capture : moyenne | 6,0 / 6,3 / 6,2 |
| Par capture : p95 | 8,1 / 8,1 / 7,8 |
| Pire frame, démarrage compris | 128 / 51 / 61 |
| Images capturées / perdues | 358, 359, 360 / **0** |

- Le module coûte **3,4 µs par frame en moyenne**, soit 3 % du budget de 100 µs, et trois fois moins que sous llvmpipe. Les 128 µs ne se produisent qu'une fois, au tout premier démarrage.
- **Thread principal** : aucun écart mesurable. Avec la capture, une frame prend en moyenne 1,09 ms, contre 1,15 ms sans (± 0,006 ms) : la différence est du bruit. Les premières frames après chaque `start()` (1,2 à 1,5 ms) sont les mêmes que les autres : **pas d'à-coup au démarrage**.
- **Construction** (thread à part) : 63 ms au premier démarrage, puis 2 à 4 ms grâce au cache de shaders.
- **Passage au puits** (thread de lecture) : 12 à 13 µs en moyenne.
- La mémoire des images de capture est **cohérente et en cache** sur ce pilote : la lecture par le CPU est rapide, sans vidage de cache à faire.
- Pour comparer : une simple copie de 3,7 Mo (une image RGBA 720p) prend 607 µs sur ce processeur. C'est l'ordre de grandeur que le chemin de V0 aurait coûté.

Non mesuré sur cette machine : la qualité de l'image (`--static=1`, PSNR) et le thread de rendu séparé.

### Thread de rendu séparé

Avec `--render-thread separate` : 354 à 360 captures par phase, aucune perdue, 15,6 à 21 µs par capture, et 0,2 ms au pire au démarrage.

### Qualité de l'image

Avec une scène figée (`--static=1`, scène `full`), l'image capturée est reconvertie en RGB et comparée à la capture de Godot (`get_image()`), mise à la même taille : **PSNR de 39,2 dB** sur 4.6.3 comme sur 4.7.2. L'écart restant tient au sous-échantillonnage de la couleur, propre au NV12.

### Bandes noires

Quand la fenêtre passe de 1280×720 à 800×800 pendant la capture (`--resize-mid=800x800`), le contenu devient une image de 720×720 centrée dans la sortie 1280×720, avec des bandes noires de chaque côté. Aucune erreur, aucune image perdue.

### Validation Vulkan

`--gpu-validation`, sur 4.6.3 et 4.7.2, avec arrêt, relance et changement de taille : **aucune erreur**.

## Reste à faire ailleurs

- **Autres GPU.** Mesuré sur NVIDIA (ci-dessus). Restent AMD et Intel, et la qualité d'image (PSNR) sur un vrai GPU. Commande dans `docs/v2-prototype-gpu.md`, avec `--mode=gpudirect`.
- **Barrière GPU → CPU.** Aucune image perdue ni erreur sur NVIDIA. Reste à vérifier sur les pilotes AMD et Intel.
- **Fermeture pendant la construction.** Si le jeu quitte pendant les 0,1 s de construction, la fermeture attend la fin de la compilation du shader. L'interrompre ferait planter Godot.
