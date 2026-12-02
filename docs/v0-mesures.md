# V0 — Mesures de la lecture asynchrone du viewport

**Question** : lire le viewport 720p à 30 i/s avec `RenderingDevice.texture_get_data_async()` tient-il le budget de **0,1 ms par frame en moyenne** sur le thread principal (Forward+) ?

**Réponse courte** : **non**. Le coût est d'environ **0,17 ms par frame en moyenne** dans le meilleur cas, et de **0,33 ms** dans le cas réaliste, pour un jeu à 60 i/s. Le p95 est de 0,4 à 0,7 ms. Le dépassement vient d'une copie CPU de l'image faite par Godot lui-même, sur le thread de rendu, qu'aucun code de notre côté ne peut éviter. **Recommandation : capture directe sur le GPU (chemin B).**

> **Réserve importante.** Ces mesures sont faites dans un conteneur **sans GPU** : le rendu Vulkan y passe par llvmpipe, un GPU logiciel qui exécute le travail du GPU sur le CPU, en partie sur le thread principal. La comparaison avec et sans capture y est donc dominée par le GPU logiciel et ne sert pas de résultat. Les chiffres retenus combinent :
> - les mesures directes, faites sur le CPU et valables quel que soit le GPU ;
> - le coût d'une copie mémoire mesuré sur la même machine ;
> - la lecture du code de Godot 4.6.3 et 4.7.2.
>
> Une confirmation sur une vraie machine modeste reste à faire : voir « Reproduire » en fin de document.

## Machine et protocole

- Conteneur Linux, Intel Xeon 2,1 GHz, 4 cœurs, 15 Go. Vulkan 1.4 par llvmpipe (Mesa 25.2), sous Xvfb.
- Godot **4.6.3** et **4.7.2** officiels, Forward+, fenêtre 1280×720 : le viewport fait 1280×720, format `R8G8B8A8_UNORM`, soit 3,7 Mo par image.
- Scène `demo/v0_capture_bench/` (variante `light` : 20 objets, sans ombres ni post-traitement), sans limite de fps. Le GPU logiciel tient environ 30 i/s, donc la capture à 30 i/s prend **presque chaque frame**.
- 3 cycles de 25 s sans capture puis 25 s avec, 3 s de chauffe ignorées par phase, soit environ 2 000 frames par phase et par passe.
- Trois modes :
  - `discard` : le callback lâche l'image tout de suite. C'est la borne basse.
  - `handoff` : un thread garde l'image 20 ms, comme le ferait un encodeur. C'est le cas réaliste.
  - `gpucopy` : un témoin qui copie la texture sur le GPU sans la lire.
- Une image lue a été vérifiée visuellement (capture correcte).

## Ce que fait Godot (code de 4.6.3 et 4.7.2, identique sur ce point)

`texture_get_data_async()` enregistre une copie de l'image vers une mémoire de transfert. Deux frames plus tard, dans `RenderingDevice::_stall_for_frame()`, donc **sur le thread de rendu**, qui est le thread principal par défaut, Godot :

1. attend la barrière de la frame ;
2. **recopie toute l'image ligne par ligne** dans un `PackedByteArray` (`thread_local`, réutilisé) ;
3. appelle le callback avec ce tableau.

Si le callback garde une référence au tableau (pour le passer à un encodeur), la frame suivante déclenche une **copie sur écriture** de tout le tableau, toujours sur ce thread. C'est la différence entre `discard` (une copie) et `handoff` (deux copies). `buffer_get_data_async()` fonctionne de la même façon.

## Mesures directes (valables quel que soit le GPU)

Par capture, en µs, moyenne / p95 :

| | 4.6.3 `discard` | 4.6.3 `handoff` | 4.7.2 `discard` | 4.7.2 `handoff` |
|---|---|---|---|---|
| Appel de `texture_get_data_async()` (GDScript) | 49 / 79 | 47 / 70 | 48 / 68 | 46 / 63 |
| Callback (GDScript) | 5 / 6 | 38 / 58 | 5 / 6 | 36 / 56 |
| **Total côté script, par frame** | **54 / 86** | **85 / 116** | **52 / 74** | **82 / 109** |

Témoin `gpucopy` (appel de `texture_copy()`) : 8 à 9 µs par capture.

**Copie de 3,7 Mo** (`PackedByteArray` de 1280×720×4) sur cette machine : **280 à 303 µs** (médiane de 60 copies, 6 passes). Cela fait environ 12 Go/s, l'ordre de grandeur d'un portable modeste.

## Comparaison avec et sans capture (non concluante ici)

Écart du temps occupé du thread principal par frame (moyenne ± erreur type, puis p95) :

| | 4.6.3 | 4.7.2 |
|---|---|---|
| `discard` | +2,94 ± 0,12 ms ; p95 +4,51 ms | −2,96 ± 3,97 ms (phase de référence perturbée, inexploitable) |
| `handoff` | +2,38 ± 0,16 ms ; p95 +3,79 ms | +2,49 ± 0,11 ms ; p95 +3,06 ms |
| `gpucopy` (témoin, sans lecture) | +1,47 ± 0,14 ms ; p95 +2,58 ms | +2,96 ± 0,17 ms ; p95 +6,76 ms |

Le témoin, qui ne fait **aucune** lecture vers le CPU, coûte déjà 1,5 à 3 ms. C'est le GPU logiciel qui exécute la copie sur le thread principal. Sur un vrai GPU, ce travail ne coûte rien au CPU. La part qui nous intéresse (0,3 à 0,7 ms) est du même ordre que la dérive entre deux passes (la référence varie de 30 à 38 ms) : ce banc ne peut pas l'isoler sans vrai GPU.

## Estimation sur une vraie machine

Coût par capture sur le thread principal = appel + recopie de Godot + callback (+ copie sur écriture en `handoff`). La copie GPU elle-même ne coûte rien au CPU.

| | Par capture | Moyenne par frame, jeu à 60 i/s, capture à 30 i/s | p95 par frame | Jeu à 30 i/s (capture à chaque frame) |
|---|---|---|---|---|
| `discard` (borne basse) | 47 + 290 + 5 ≈ **0,34 ms** | **≈ 0,17 ms** | ≈ 0,4 ms | ≈ 0,34 ms |
| `handoff` (cas réel) | 46 + 2 × 290 + 37 ≈ **0,66 ms** | **≈ 0,33 ms** | ≈ 0,7 ms | ≈ 0,66 ms |
| Budget | | **0,1 ms** | | **0,1 ms** |

Une frame sur deux porte une capture, donc le p95 par frame est à peu près le coût d'une capture.

Pistes pour rester sur la lecture de Godot (**chemin A** de `architecture.md`), en GDExtension :

- **appel en C++** : quelques µs au lieu de 47 ;
- **réduction et conversion NV12 sur le GPU** : 1,4 Mo au lieu de 3,7 Mo ;
- **une copie vers notre pool** au lieu de la copie sur écriture.

Cela laisse encore deux copies de 1,4 Mo (celle de Godot, puis la nôtre) : environ **0,22 ms par capture, soit environ 0,11 ms par frame** à 60/30 sur cette machine. C'est encore au-dessus du budget, et plus loin encore sur un jeu à 30 i/s ou une machine lente. Cette part est fixée par le code de Godot : nous ne pouvons pas la réduire.

Autre risque, non mesuré : sur certains pilotes, la mémoire de transfert n'est pas en cache CPU. La lecture y est alors plusieurs fois plus lente.

## Conclusion et changement de plan proposé

Le budget est dépassé d'un facteur 2 à 3 dans le meilleur cas, et de 3 à 7 dans le cas réel. **La lecture asynchrone de Godot ne convient pas**, même optimisée.

Proposition : **chemin B, capture directe sur le GPU** (`architecture.md` §3.1).

- L'extension récupère `VkDevice`, `VkQueue` et la `VkImage` du viewport (`RenderingDevice.get_driver_resource`).
- Après la frame (`frame_post_draw`), elle soumet **sa propre** commande : réduction et NV12 par un shader de calcul, puis copie vers un tampon à elle, visible par le CPU.
- Le thread principal ne paie qu'une soumission, de l'ordre de 10 à 30 µs par capture (à mesurer). Cela fait environ 0,01 ms par frame à 60/30.
- C'est le thread encodeur qui attend la barrière et lit le tampon. Plus tard, l'image peut passer à l'encodeur sans aucune copie CPU (DMA-BUF vers VA-API, mémoire partagée vers Media Foundation).

Risques du chemin B, à lever par un prototype **avant** l'API :

- connaître la disposition (« layout ») de l'image du viewport après la frame, un détail interne de Godot, sur 4.6 et 4.7 ;
- partager la `VkQueue` avec Godot sans conflit (même thread que le rendu, ou une file de transfert à part) ;
- le thread de rendu séparé.

Conséquence sur `plan-v1.md`, **validée le 2 décembre 2026** :

1. V1 (squelette, CI) ne change pas.
2. Un nouveau ticket **V2 — prototype du chemin B** est inséré : capture directe en C++, mesurée avec la même scène.
3. L'API devient V3, et la capture Vulkan V4 reprend le prototype.

Si le prototype échoue, il reste le chemin A optimisé, avec un budget revu ou une cadence plus basse : la décision reviendra à la responsable du projet.

Le rendu Compatibility (OpenGL, PBO + barrière) n'a pas cette recopie imposée par Godot : il sera mesuré à son ticket.

## Reproduire

Il faut un vrai GPU, Godot 4.6.x ou 4.7.x, et Python 3 pour l'analyse :

```bash
tools/v0/run_bench.sh /chemin/vers/Godot_v4.6.3-stable --scene=full --objects=300
```

Par défaut, le jeu est limité à 60 i/s et la capture est à 30 i/s, avec 3 cycles de 10 s. Les résultats vont dans `tools/v0/results/<version>/` (CSV par frame, JSON de la machine, `summary.txt`). Sous Windows, sans Bash, on lance la scène directement, une fois par mode (`discard`, `handoff`, `gpucopy`) :

```bash
Godot_v4.6.3-stable_win64.exe --path . -- --mode=handoff --scene=full --objects=300 --out=C:/tmp/v0/handoff.csv
```

puis :

```bash
python tools/v0/analyze.py C:/tmp/v0/discard.csv C:/tmp/v0/handoff.csv C:/tmp/v0/gpucopy.csv
```

Sur un vrai GPU, l'écart avec et sans capture de `handoff` moins celui de `gpucopy` donne directement le coût CPU de la lecture.
