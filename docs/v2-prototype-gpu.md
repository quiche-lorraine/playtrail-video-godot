# V2 — Prototype de capture directe sur le GPU

**Question** : capturer le viewport sans la recopie imposée par Godot (V0) tient-il le budget de **0,1 ms par frame en moyenne** sur le thread principal ?

**Réponse courte** : **oui, largement**. Le coût est d'environ **25 µs par capture** (p95 32 à 38 µs). Pour un jeu à 60 i/s capturé à 30 i/s, cela fait environ **0,012 ms par frame en moyenne**, huit fois sous le budget et 15 à 25 fois moins que la lecture asynchrone de Godot. Une seule réserve : l'initialisation compile un shader sur le thread de rendu, ce qui provoque un à-coup unique au premier `start()` (voir « Limites »).

> **Même réserve qu'en V0.** Le conteneur n'a pas de GPU : Vulkan y passe par llvmpipe, un GPU logiciel qui exécute le shader sur le CPU, en partie sur le thread principal. La comparaison avec et sans capture (+3,5 à +4,2 ms ici) est donc dominée par ce GPU logiciel et ne vaut rien pour une vraie machine. Les chiffres retenus sont **mesurés dans l'extension elle-même** : le temps passé par le module sur le thread de rendu, qui ne comprend que l'enregistrement des commandes, pas leur exécution par le GPU. Confirmé depuis sur un vrai GPU (NVIDIA RTX 5060 Ti, 3,4 µs par frame en moyenne) : voir `docs/v4-capture-vulkan.md`.

## Ce qui a été construit

Le détail est dans `docs/architecture.md` §3.1. En bref :

1. **Les images de capture.** L'extension crée 4 images `R8` en tuilage linéaire, dans une mémoire visible par le CPU (en cache et « coherent » ici). Elle les confie à Godot par `texture_create_from_extension()`, et Godot pose lui-même les barrières.
2. **La capture.** À chaque capture, sur le thread de rendu, un shader de calcul lit la texture du viewport et écrit une image **NV12** en 720p (BT.709, plage limitée). Il est enregistré dans la frame de Godot.
3. **La lecture.** Un thread à part recopie l'image NV12 (1,4 Mo) quand Godot a attendu la barrière de la frame qui l'a écrite (`frame_queue_size` + 1 frames plus tard). Le thread de rendu n'attend jamais.
4. **Le pilotage.** Des fonctions internes `_probe_*` du singleton pilotent le prototype depuis la scène de mesure (mode `gpudirect`). Elles ne font pas partie de l'API publique et disparaîtront.

## Mesures (Godot 4.6.3 et 4.7.2, Forward+, 1280×720 → NV12 720p)

Même machine qu'en V0 (Xeon 2,1 GHz, 4 cœurs, llvmpipe). Scène `light`, sans limite de fps : le jeu tourne vers 37 i/s, et la capture à 30 i/s prend presque chaque frame. 3 cycles de 25 s sans capture puis 25 s avec.

### Coût sur le thread de rendu, mesuré par l'extension

Le thread de rendu est ici le thread principal (mode par défaut). Les valeurs sont en µs, sur 3 phases de capture par version.

| | 4.6.3 | 4.7.2 |
|---|---|---|
| Par capture : moyenne | 24,1 / 24,1 / 25,7 | 25,4 / 26,3 / 23,4 |
| Par capture : p95 | 37,0 / 32,0 / 33,0 | 36,7 / 38,4 / 32,9 |
| Par capture : maximum | 325 / 537 / 390 | 274 / 2 456 / 320 |
| Par frame, capture active (moyenne) | 22,0 / 21,6 / 24,6 | 23,1 / 23,8 / 22,0 |
| Captures, images perdues | 2 464, **0** | 2 461, **0** |

Le maximum de 2,5 ms est un cas isolé sur environ 2 500 captures (préemption du thread dans le conteneur, à revoir sur une vraie machine).

### Projection

| Jeu | Capture | Moyenne par frame | p95 par frame |
|---|---|---|---|
| 60 i/s | 30 i/s (une frame sur deux) | **≈ 12 µs** | ≈ 35 µs |
| 30 i/s | 30 i/s (chaque frame) | ≈ 25 µs | ≈ 35 µs |
| Budget | | **100 µs** | |
| Rappel V0 (lecture de Godot, cas réel) | | ≈ 330 µs | ≈ 700 µs |

### Hors du thread de rendu

- **Lecture de l'image NV12** par le thread à part : 240 à 270 µs en moyenne (p95 315 à 355 µs) pour 1,4 Mo. Elle ne touche pas le jeu.
- **Initialisation** au premier `start()` : **77 à 103 ms** sur le thread de rendu, presque toute dans la compilation du shader (GLSL vers SPIR-V) et la création du pipeline par llvmpipe. Un redémarrage dans la même session coûte 3 à 4 ms.

### Thread de rendu séparé

Avec `--render-thread separate`, sur 4.6.3 et 4.7.2 : 350 à 360 captures par phase, aucune perdue, 22 à 26 µs par capture sur le thread de rendu.

Un premier essai a montré que Godot émet alors `frame_post_draw` sur le **thread principal**. Le prototype appelait donc le `RenderingDevice` depuis le mauvais thread : Godot refusait, et le module s'est désactivé proprement avec son avertissement unique. C'est corrigé : le travail passe au thread de rendu par `RenderingServer.call_on_render_thread()`.

### Validation Vulkan

Avec `--gpu-validation` (couches de validation Khronos), sur 4.6.3 et 4.7.2, en arrêtant et relançant la capture : **aucune erreur**.

Avec un thread de rendu séparé, la fermeture signale des objets Vulkan non détruits, mais ils appartiennent à Godot. Godot échoue lui-même à finaliser son `RenderingDevice` dans ce mode (`finalize can only be called from the render thread`), y compris **sans** notre module. Aucune image du module n'y figure.

### Tests headless

`tests/run.sh` vérifie, sur 4.6.3 et 4.7.2 :

- sans GPU (headless), `_probe_start()` répond `ERR_UNAVAILABLE` dès l'appel, avec **un seul** avertissement et aucune erreur ;
- la capture ne redémarre pas dans la même session.

## Limites et suites

- **L'à-coup d'initialisation** (≈ 0,1 s ici, sans doute moins sur un vrai GPU) est contraire à la règle « ne jamais ralentir le jeu ». À corriger au ticket V4 : livrer le shader déjà compilé en SPIR-V (ou le compiler sur un thread à part), et créer les ressources sur plusieurs frames.
- **Aucune barrière GPU → CPU.** Godot n'en offre pas. On s'appuie sur une mémoire « coherent » et sur l'attente de barrière de Godot. Les pilotes de bureau suivent cette pratique, mais la spécification Vulkan ne la garantit pas formellement. À vérifier sur NVIDIA, AMD et Intel.
- **Le tuilage linéaire** en image de stockage `R8` doit être supporté par le GPU ; sinon le module est indisponible. C'est le cas de llvmpipe et des GPU de bureau courants, à vérifier sur Intel ancien.
- **Le format.** La taille suit le rapport du viewport au démarrage, sans bandes noires. Un viewport redimensionné pendant la capture n'est pas encore géré (le shader étire l'image).
- **Vulkan seulement.** Direct3D 12, le pilote par défaut des nouveaux projets Windows depuis Godot 4.6, n'est pas couvert : c'est la question Q5 du plan.

## Reproduire

Il faut un vrai GPU et l'extension compilée (`scons platform=linux target=template_debug`) :

```bash
Godot_v4.6.3-stable_linux.x86_64 --path . -- --mode=gpudirect --scene=full --objects=300 --out=/tmp/v2/gpudirect.csv
```

```bash
python3 tools/v0/analyze.py /tmp/v2/gpudirect.csv
```

Les chiffres de l'extension sont dans `/tmp/v2/gpudirect.json` (clé `gpudirect`), et l'image capturée dans `/tmp/v2/v2_gpudirect_sample.png`. Sur un vrai GPU, la différence avec et sans capture donne aussi le coût total.
