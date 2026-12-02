# Architecture

Ce document décrit le module tel qu'il est prévu. Les décisions prises sont listées en fin de `docs/plan-v1.md`.

## 1. Vue d'ensemble

```
 thread principal / rendu        thread encodeur             thread écriture
 ─────────────────────────       ───────────────             ───────────────
 viewport (GPU)
   │ réduction 720p + RGB→NV12
   │ (shader de calcul, GPU)
   ▼
 lecture asynchrone ──► pool d'images NV12 ──► encodeur H.264 ──► tampon circulaire
 (pas d'attente)        (N emplacements fixes)  (MF / VA-API)      de paquets (30 s)
                                                                        │ save_clip()
                                                                        ▼
                                                                  muxer MP4 ──► fichier .mp4
                                                                        │
 signal clip_saved ◄──────────── call_deferred ─────────────────────────┘
```

Trois idées guident le découpage :

1. **Le thread principal ne fait que déclencher.** Il demande une copie au GPU et repart. Tout le reste (conversion, encodage, écriture) se fait ailleurs.
2. **Le tampon circulaire garde des paquets encodés, pas des images.** 30 s à 3 Mbit/s font environ 11 Mo, contre 1,2 Go en images brutes. L'encodeur tourne donc en continu, et `save_clip()` n'a qu'à recopier les paquets déjà prêts dans un MP4.
3. **Tout est borné.** Le pool d'images, la file vers l'encodeur, le tampon de paquets et l'espace disque ont une taille fixe. Si l'encodeur prend du retard, on **perd des images** (et on le compte), on n'attend jamais.

## 2. Composants

| Composant | Rôle | Thread |
|---|---|---|
| `PlaytrailVideo` (singleton) | API GDScript, machine d'états, réglages, garde-fous | principal |
| `CaptureSource` | Déclenche la copie GPU et récupère les images (une implémentation par moteur de rendu) | rendu (= principal par défaut) |
| `FramePool` | Emplacements d'images NV12 préalloués, sans allocation en régime établi | partagé, sans verrou bloquant |
| `Encoder` | Interface H.264 ; `MediaFoundationEncoder` (Windows), `VaapiEncoder` (Linux) | encodeur |
| `PacketRing` | Paquets H.264 horodatés, alignés sur les images clés (IDR) | encodeur → écriture |
| `Mp4Writer` | Muxer ISO-BMFF minimal (`ftyp`, `moov`, `mdat`), écrit en `.tmp` puis renommé | écriture |
| `PerfGuard` | Surveille les fps du jeu et le coût du module sur le thread principal ; met en pause ou désactive | principal |

Le singleton est enregistré par l'extension (`Engine.register_singleton`). Le SDK le trouve par `Engine.has_singleton("PlaytrailVideo")` puis `Engine.get_singleton(...)` : aucune référence en dur, donc aucun échec de chargement quand le dossier est exclu du build.

## 3. Capture

### 3.1 Rendu Vulkan (Forward+ et Mobile)

Le viewport racine est une texture `RenderingDevice`. Godot propose `RenderingDevice.texture_get_data_async()`, que V0 mesure. Ce que montre le code de Godot 4.6 (`RenderingDevice::_stall_for_frame`) :

- la copie GPU → mémoire de transfert est enregistrée dans la frame courante ;
- deux frames plus tard, **sur le thread de rendu**, Godot attend la barrière de la frame, puis **recopie toute l'image ligne par ligne** de la mémoire de transfert vers un `PackedByteArray` réutilisé, et appelle le callback ;
- si le callback garde une référence au tableau, la frame suivante déclenche une **copie sur écriture** complète du tableau, toujours sur le thread de rendu.

À 720p en RGBA8, cela fait au moins une copie de 3,7 Mo par image capturée sur le thread de rendu (deux si on garde le tableau). C'est ce que V0 chiffre.

V0 a écarté cette lecture : elle dépasse le budget (`docs/v0-mesures.md`). **Le module capture directement sur le GPU**, sans passer par la recopie de Godot. Le prototype V2 a validé ce chemin (`docs/v2-prototype-gpu.md`) :

1. L'extension crée elle-même quelques images (4 par défaut) en tuilage **linéaire**, dans une mémoire **visible par le CPU**, et les confie à Godot avec `RenderingDevice.texture_create_from_extension()`. C'est la fonction qu'utilise OpenXR ; Godot suit alors ces images comme les siennes et pose lui-même les barrières.
2. À chaque capture, sur le thread de rendu (signal `frame_post_draw`), un **shader de calcul** lit la texture du viewport, la réduit à la taille voulue et écrit une image **NV12** (BT.709, plage limitée) dans une de ces images. Il est enregistré dans la frame de Godot par l'API `RenderingDevice` : l'extension ne soumet rien elle-même à la file du GPU.
3. Le thread de rendu ne prend que ce coût d'enregistrement (environ 20 µs par capture), puis repart. Il n'attend jamais le GPU. Le démarrage lourd (images, compilation du shader, pipeline) se fait sur un thread de construction : ces fonctions de `RenderingDevice` sont protégées par un verrou dans Godot, pas réservées au thread de rendu.
4. Une image est sûre à lire quand Godot a attendu la barrière de la frame qui l'a écrite, soit `frame_queue_size` frames plus tard (une de plus par prudence). Un **thread à part** recopie alors l'image NV12 (1,4 Mo à 720p) en mémoire CPU, ou la passera plus tard à l'encodeur.

Points connus :

- Le shader de calcul ne pose pas de barrière « GPU → CPU » (Godot n'en offre pas). On s'appuie sur une mémoire « coherent » et sur l'attente de barrière de Godot ; c'est ce que font les pilotes de bureau en pratique, sans garantie formelle de la spécification. À surveiller avec la validation de synchronisation.
- Le tuilage linéaire en image de stockage `R8` doit être supporté par le GPU ; sinon le module est indisponible.
- La taille de sortie est fixée au démarrage. Un viewport redimensionné garde ses proportions dans la sortie, avec des bandes noires.
- La fermeture attend que le GPU soit inactif (`vkDeviceWaitIdle`) juste avant que Godot ne le fasse lui-même, puis libère les images.
- Si le jeu utilise un thread de rendu séparé (`rendering/driver/threads/thread_model`), tout le chemin tourne sur ce thread : le code ne suppose jamais qu'il est sur le thread principal.

Évolution prévue : la même image pourra être partagée **sans aucune copie CPU** avec l'encodeur (DMA-BUF vers VA-API sous Linux, mémoire partagée vers Media Foundation sous Windows).

Pour mémoire, le chemin A (shader NV12 puis lecture par Godot) laissait encore deux copies de 1,4 Mo sur le thread de rendu.

### 3.1 bis Direct3D 12 (Windows)

Depuis Godot 4.6, les **nouveaux projets Windows utilisent Direct3D 12** par défaut ; Vulkan reste possible par réglage. Réalisé en V6 (`docs/v6-capture-d3d12.md`) avec la même méthode : seules les images changent (interface `CaptureImages`). En D3D12, ce sont des textures `R8` en mémoire vidéo, créées pour l'accès simultané (Godot ne pose pas de barrière dessus). Le thread de lecture les copie dans un tampon en mémoire système avec sa propre file de copie, puis lit ce tampon ; en repli, un tas personnalisé en mémoire système lu par `ReadFromSubresource` (lent sur une carte dédiée). Le passage direct à l'encodeur matériel, sans copie CPU, reste une optimisation possible.

### 3.2 Rendu Compatibility (OpenGL)

Lecture asynchrone classique, réalisée en V11 (`docs/v11-capture-opengl.md`) :

- à la fin de la frame, sur le thread qui a le contexte GL, copie réduite par `glBlitFramebuffer`, puis `glReadPixels` vers un *pixel buffer object* avec une barrière (`glFenceSync`) ;
- une frame suivante mappe le tampon si la barrière est passée, sans attente (`glClientWaitSync` avec un délai nul) ;
- le thread de lecture convertit en NV12 sur le CPU ;
- l'état OpenGL de Godot est enregistré et rétabli autour de chaque intervention.

Le coût sur le thread de rendu reste à mesurer sur un vrai GPU.

### 3.3 Taille et cadence

- La taille de capture vient des réglages (720p par défaut), quelle que soit la résolution du jeu : la réduction se fait sur le GPU, en conservant le rapport largeur/hauteur (bandes noires si besoin).
- La cadence (30 i/s par défaut) est tenue par une horloge propre au module : à 60 i/s de jeu, on capture une frame sur deux ; si le jeu tombe sous la cadence, on capture chaque frame et l'horodatage suit le temps réel.

## 4. Encodage H.264

Commun aux deux systèmes :

- profil Main ou Constrained Baseline, débit plafonné (CBR ou VBR avec plafond, 3 Mbit/s par défaut à 720p30) ;
- **une image clé toutes les 2 s**, pour qu'un clip puisse commencer à moins de 2 s de l'instant demandé ;
- pas d'images B (latence et muxing plus simples) ;
- entrée NV12.

### 4.1 Windows : Media Foundation

- `MFTEnumEx(MFT_CATEGORY_VIDEO_ENCODER, MFT_ENUM_FLAG_HARDWARE | MFT_ENUM_FLAG_SORTANDFILTER, …)` choisit l'encodeur matériel (NVIDIA, AMD, Intel). À défaut, l'encodeur logiciel H.264 de Microsoft, fourni par Windows : pas de dépendance ni de licence à gérer.
- Les MFT matériels sont asynchrones (`METransformNeedInput` / `METransformHaveOutput`) : ils sont pilotés depuis le thread encodeur uniquement.
- Les éditions « N » de Windows n'ont pas Media Foundation : le module passe alors en indisponible, avec un avertissement.

### 4.2 Linux : VA-API

Réalisé en V8 (`src/vaapi_encoder.*`) :

- `libva` (MIT) est chargée **dynamiquement** (`dlopen("libva.so.2")`, `libva-drm.so.2`), jamais déchargée : pas de dépendance au lancement, et le module passe en indisponible si elle manque. Ses messages sont réduits au silence (règle 1). Les en-têtes viennent du sous-module `thirdparty/libva` (2.22.0), pour la compilation seulement.
- Ouverture de `/dev/dri/renderD128` (puis les suivants) jusqu'au premier GPU qui encode le H.264 : profil `Main`, puis `High`, puis `ConstrainedBaseline`, avec `VAEntrypointEncSlice` ou `EncSliceLP` (basse consommation, Intel), format 4:2:0, débit constant (`CBR`, sinon `VBR`). Les GPU NVIDIA n'encodent pas par VA-API : le module y est indisponible.
- La vérification (`is_available`) ouvre les GPU et charge le pilote VA une fois, sur le thread principal, puis garde la réponse pour la session ; l'encodeur ouvre sa propre connexion sur le thread encodeur.
- Le module écrit lui-même SPS et PPS (Main, High ou Constrained Baseline, POC de type 2 sans images B, couleurs BT.709 dans le VUI) et les passe au pilote quand il les accepte (*packed headers*) ; sinon le pilote écrit les siens. Les en-têtes de tranche sont ceux du pilote.
- Une image clé toutes les 2 s, une seule image de référence (la précédente). Jusqu'à 4 images en cours au GPU : l'encodeur récupère celles qui sont finies sans attendre (`vaSyncBuffer` avec un délai nul, ou l'état de la surface), et n'attend la plus ancienne, sur son propre thread, que si les 4 sont prises.
- Envoi de l'image : directement dans la surface si le pilote la laisse mapper (`vaDeriveImage`), sinon par une image intermédiaire (`vaPutImage`).
- **Pas d'encodeur logiciel de secours en v1** (décision Q2) : sans VA-API, le module est indisponible. OpenH264 de Cisco reste possible après la v1.

## 5. Tampon circulaire et clips

- `PacketRing` garde les paquets des `buffer_seconds` dernières secondes (30 par défaut), plus une marge jusqu'à l'image clé précédente.
- `save_clip(seconds)` fige la plage `[maintenant − seconds, maintenant]`, recule jusqu'à l'image clé précédente, copie les paquets concernés (pas les images) et confie l'écriture au thread d'écriture. Il rend **tout de suite** le chemin du fichier à venir ; `clip_saved` est émis quand le fichier est complet et renommé.
- **Mode segments** : quand `segment_seconds > 0`, toutes les `segment_seconds` secondes, le module écrit un fichier avec les groupes d'images **complets** encodés depuis le segment précédent, et émet `clip_saved` (avec `reason` = `"segment"`).
  - Les segments sont contigus, sans recouvrement : chacun commence sur l'image clé où le précédent s'est arrêté, et sa dernière image dure jusqu'à cette image clé.
  - Le premier segment peut être plus court (un seul groupe d'images complet à la première échéance).
  - À l'arrêt ou à la fermeture, le segment en cours (au plus `segment_seconds` + 2 s) est perdu : on n'attend pas l'encodeur.
  - Le tampon garde alors au moins deux segments plus 4 s, pour qu'un thread d'écriture en retard ne perde rien.
- Les noms de fichiers sont horodatés et ne contiennent aucune donnée personnelle. Le fichier est écrit en `.tmp` puis renommé : un fichier `.mp4` visible est toujours complet.
- Espace disque plafonné (`max_disk_mb`) : au-delà, le module refuse les nouveaux clips (et le signale), il n'efface jamais un clip pas encore envoyé. Au démarrage, il supprime les `.tmp` orphelins.

Le muxer MP4 est écrit dans le dépôt (`src/packet_ring.cpp`, quelques centaines de lignes : `ftyp`, `moov` avec `avcC`, puis `mdat`). Le `moov` est placé avant les données, pour que le clip se lise pendant son téléchargement. Les durées des images viennent des heures de capture : une cadence irrégulière reste juste.

Détails de mise en œuvre (V7) :

- Le tampon garde des **groupes d'images entiers** (une image clé toutes les 2 s). Le plus ancien part quand l'image clé suivante sort de la fenêtre, ou quand le plafond de mémoire est atteint (deux fois ce que permet le débit plafond, 64 Mo au moins).
- L'encodeur tourne sur le thread de lecture de la capture. Il convertit chaque image en échantillon MP4 (tailles sur 4 octets, SPS et PPS mis à part pour la boîte `avcC`).
- Les images perdues par la capture sont comptées sur ce même thread : le thread de rendu ne prend jamais le verrou du tampon.
- Un clip est construit en mémoire (quelques Mo), puis écrit par morceaux de 256 Ko : `stop()` l'abandonne entre deux morceaux.
- Les heures du clip (`start_ticks_msec`, `end_ticks_msec`) sont converties de l'horloge de capture vers celle de `Time.get_ticks_msec()`.
- Pour les tests, un **encodeur de test** (`PcmTestEncoder`) produit du H.264 valide sans dépendance : images clés en I_PCM (pixels bruts), images intermédiaires entièrement « sautées ». Il n'est jamais utilisé dans un jeu.

## 6. Garde-fous

### 6.1 Erreurs

- Chaque point d'entrée public et chaque callback est enveloppé : une erreur fait passer le module à l'état `DISABLED` avec une raison, émet `status_changed`, et un **unique** `push_warning("PlaytrailVideo: …")`.
- Le module est compilé sans exceptions C++ qui traversent l'API (les appels COM et libva sont vérifiés un par un).
- Aucune erreur ne passe par `ERR_PRINT` / `push_error` : un playtest ne doit pas remplir les journaux d'erreurs du studio, ni les erreurs captées par le SDK.

### 6.2 Performances

Le garde-fou tourne sur le thread principal (signal `process_frame` de l'arbre de scène). Il décide par tranches d'une demi-seconde :

- **Chute des fps du jeu (décision Q4).** Sous le seuil pendant 3 s, la capture se met **en pause** (`STATUS_PAUSED`), pour ne pas fausser les mesures du playtest. Elle reprend après 5 s au-dessus du seuil. Trois pauses sont permises par session ; une quatrième chute arrête l'enregistrement pour la session (`STATUS_DISABLED`).
- **Le seuil.** C'est `min_game_fps`, ou en automatique 90 % de la cadence visée par le jeu (`Engine.max_fps`, sinon la fréquence de l'écran, sinon 60), sans descendre sous 30 quand la cible le permet.
- **Coût du module.** Sur le thread de rendu, le temps moyen par frame est mesuré par la capture elle-même. Au-dessus de 0,1 ms pendant 5 s, la capture prend une image sur deux ; si ça ne suffit pas, l'enregistrement s'arrête pour la session.
- **Images perdues.** Les images perdues par la capture (encodeur en retard) sont comptées dans `dropped_frames` des clips.

### 6.3 Fermeture

- `stop()` et la fermeture du jeu posent un drapeau d'arrêt et réveillent les threads.
- **Attentes bornées.** À la fermeture, on attend au plus 200 ms le thread d'écriture et le thread de lecture de la capture (`join_with_timeout`, `src/thread_util.h`). En pratique, ils rendent la main en quelques millisecondes : le test de fermeture pendant l'écriture d'un clip 720p mesure 63 à 75 ms entre `quit()` et la fin du processus, fermeture de Godot comprise.
- **Clip en cours.** Il est abandonné entre deux morceaux de 256 Ko ; le `.tmp` sera supprimé au prochain lancement.
- **Thread bloqué.** Un thread encore bloqué (pilote, disque) est **détaché**. Tout ce qu'il utilise reste en mémoire : l'état partagé du thread d'écriture, et le backend entier pour la capture. La bibliothèque est épinglée dès son chargement (`GetModuleHandleEx(GET_MODULE_HANDLE_EX_FLAG_PIN)` sous Windows, `RTLD_NODELETE` sous Linux), pour que son code ne soit jamais déchargé sous ses pieds.
- **Exceptions à la règle.** Deux attentes restent pleines, mais elles sont courtes et bornées par nature : la fin de la compilation du shader, si l'on quitte pendant les 0,1 s de démarrage de la capture, et `vkDeviceWaitIdle`, que Godot fait de toute façon juste après.

## 7. Activation et confidentialité

Le module est générique : il ne connaît ni Playtrail, ni les sessions, ni le consentement. Les trois conditions d'activation sont vérifiées par **le SDK**, qui n'appelle `start()` que si elles sont réunies. Le module ajoute deux protections par défaut (décision Q3) :

- il refuse de démarrer si l'étiquette de fonctionnalité `playtest` est absente (`OS.has_feature`), sauf si le jeu le désactive explicitement dans les réglages (`required_feature = ""`) pour un usage hors playtest ;
- il refuse de démarrer dans l'éditeur, sauf réglage explicite.

## 8. Compilation et versions

- `godot-cpp` en sous-module, compilé contre l'API de **Godot 4.6** (la plus ancienne supportée) ; le `.gdextension` déclare `compatibility_minimum = "4.6"`. La CI charge l'extension dans 4.6 et 4.7.
- SCons, comme godot-cpp. Cibles : `windows.x86_64` (MSVC) et `linux.x86_64` (GCC, glibc ancienne pour la compatibilité).
- Bibliothèques livrées dans `addons/playtrail_video/bin/`, en `template_debug` et `template_release`.

## 9. Ce qui reste hors du module

- L'envoi des fichiers, les nouvelles tentatives et l'effacement après envoi : le SDK, par sa file sur disque.
- Le rattachement du clip à la session et au testeur : le SDK et la plateforme (proposition dans `docs/propositions/contrat-video.md`).
- Le son.
