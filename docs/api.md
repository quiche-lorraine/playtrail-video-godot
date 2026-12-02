# API GDScript du module

> **Statut : validée le 2 décembre 2026, mise en œuvre au ticket V3.** Toute nouvelle méthode, propriété ou signal public passe d'abord par une proposition.

L'API est volontairement minimale : démarrer, arrêter, sauver un clip, connaître l'état. Le module ne sait rien de Playtrail ; c'est le SDK (ou le jeu) qui décide quand appeler `start()`.

## Accès

Un singleton enregistré par l'extension, sans autoload ni classe à référencer :

```gdscript
if Engine.has_singleton("PlaytrailVideo"):
    var video := Engine.get_singleton("PlaytrailVideo")
```

Quand `addons/playtrail_video/` est exclu du build, `has_singleton` renvoie `false` et rien d'autre ne change : aucun script ne mentionne le type, donc aucune erreur d'analyse.

## Méthodes

| Méthode | Retour | Description |
|---|---|---|
| `get_status()` | `int` (`Status`) | État courant. |
| `get_status_reason()` | `String` | Raison lisible du dernier passage à `UNAVAILABLE` ou `DISABLED` (pour les journaux du SDK), vide sinon. |
| `start(settings: Dictionary = {})` | `Error` | Démarre la capture et l'encodage. `OK`, ou `ERR_UNAVAILABLE` (pas d'encodeur, moteur de rendu non géré, étiquette `playtest` absente…), ou `ERR_ALREADY_IN_USE`. Ne bloque pas : l'ouverture de l'encodeur se fait sur son thread, et un échec arrive par `status_changed`. |
| `stop()` | `void` | Arrête tout, sans attendre l'encodeur. Le tampon est vidé ; un clip en cours d'écriture est abandonné. |
| `save_clip(seconds: float = 0.0, reason: String = "")` | `String` | Demande un clip des `seconds` dernières secondes (0 = tout le tampon). Rend **tout de suite** le chemin absolu du futur fichier, ou `""` si rien n'est enregistré. Le fichier n'existe qu'à l'émission de `clip_saved`. `reason` est une courte étiquette libre (`"feedback"`, `"error"`, `"crash"`, `"manual"`…), reprise dans les infos du clip et le nom du fichier (caractères `[a-z0-9_-]`, 32 au plus). |
| `get_settings()` | `Dictionary` | Réglages effectifs, après bornage. |

## Signaux

| Signal | Description |
|---|---|
| `clip_saved(path: String, info: Dictionary)` | Le fichier est complet. Émis sur le thread principal. |
| `clip_failed(path: String, reason: String)` | Le clip demandé ne sera pas écrit (disque plein, plafond atteint, arrêt). Le SDK peut oublier ce chemin. |
| `status_changed(status: int, reason: String)` | Changement d'état. |

`info` contient :

| Clé | Type | Description |
|---|---|---|
| `reason` | `String` | L'étiquette passée à `save_clip`. |
| `duration` | `float` | Durée réelle, en secondes (commence sur une image clé, donc jusqu'à 2 s de plus que demandé). |
| `start_ticks_msec`, `end_ticks_msec` | `int` | Début et fin du clip dans l'horloge de `Time.get_ticks_msec()`, pour que l'appelant puisse le placer dans sa propre chronologie. |
| `width`, `height`, `fps` | `int` | Format effectif. |
| `bytes` | `int` | Taille du fichier. |
| `dropped_frames` | `int` | Images perdues pendant le clip (encodeur en retard, pause pour chute de fps). |
| `encoder` | `String` | `"mf_hardware"`, `"mf_software"`, `"vaapi"`, … |

## États (`Status`)

| Valeur | Nom | Sens |
|---|---|---|
| 0 | `UNAVAILABLE` | Le module ne peut pas enregistrer sur cette machine ou ce build (pas d'encodeur, moteur de rendu non géré, étiquette `playtest` absente). |
| 1 | `IDLE` | Prêt, pas démarré. |
| 2 | `RECORDING` | Capture et encodage en cours. |
| 3 | `PAUSED` | Capture suspendue par le garde-fou de performance (selon Q4). |
| 4 | `DISABLED` | Une erreur a désactivé l'enregistrement pour la session. `start()` renvoie `ERR_UNAVAILABLE` jusqu'au prochain lancement du jeu. |

Les constantes sont exposées sur le singleton (`video.STATUS_RECORDING`), et `is_available()` (`get_status() != UNAVAILABLE and get_status() != DISABLED`) évite au SDK de les connaître.

## Réglages de `start()`

Toutes les clés sont facultatives ; une valeur hors bornes est ramenée aux bornes (un avertissement unique).

| Clé | Défaut | Bornes | Description |
|---|---|---|---|
| `height` | 720 | 240–1080 | Hauteur de capture ; la largeur suit le rapport du viewport (arrondie au pair). |
| `fps` | 30 | 10–60 | Cadence de capture. |
| `max_bitrate_kbps` | 3000 | 500–8000 | Débit plafond. |
| `buffer_seconds` | 30 | 5–120 | Durée gardée en mémoire. |
| `segment_seconds` | 0 | 0 ou 2–60 | Mode segments (0 = désactivé) : un fichier toutes les `segment_seconds` secondes, contigu au précédent, annoncé par `clip_saved` avec `reason` = `"segment"`. Les clips de `save_clip()` restent possibles en même temps. |
| `output_dir` | `user://playtrail_video` | — | Dossier des clips. |
| `max_disk_mb` | 500 | 50–5000 | Au-delà, `save_clip` échoue (`clip_failed`). |
| `min_game_fps` | 0 (auto) | 0–240 | Seuil de chute de fps ; 0 = 90 % de la cadence cible du jeu (`Engine.max_fps`, sinon la fréquence de l'écran, sinon 60), au moins 30 quand la cible dépasse 33 i/s. Sous le seuil pendant 3 s : pause ; au-dessus pendant 5 s : reprise ; à la quatrième chute de la session : `DISABLED`. |
| `required_feature` | `"playtest"` | — | Étiquette exigée (`OS.has_feature`) ; `""` pour un usage hors playtest. **Q3.** |
| `allow_in_editor` | `false` | — | Autoriser l'enregistrement dans l'éditeur. **Q3.** |

Pas de réglage de son : il n'y en a pas.

## Exemple : ce que ferait le SDK

```gdscript
var _video: Object = null

func _maybe_start_video() -> void:
    if not Engine.has_singleton("PlaytrailVideo"):
        return
    if not (_playtest_video_enabled and _consent == "identified" and _video_consented):
        return
    _video = Engine.get_singleton("PlaytrailVideo")
    _video.clip_saved.connect(_on_clip_saved)
    _video.start({"buffer_seconds": _playtest_video_buffer_seconds})

func _on_feedback_submitted(feedback_id: String) -> void:
    if _video and _video.get_status() == _video.STATUS_RECORDING:
        var path: String = _video.save_clip(20.0, "feedback")
        if path != "":
            _pending_clips[path] = {"ref": feedback_id}
```

## Hors de l'API, volontairement

- Pas d'envoi réseau, pas d'effacement des fichiers : c'est l'appelant.
- Pas de capture d'un viewport autre que la fenêtre principale (peut venir plus tard).
- Pas de son, pas de captures d'écran fixes (le SDK le fait déjà pour F8).

## État de la mise en œuvre

- **V3** : l'API, la machine d'états, les réglages, les protections et l'écriture asynchrone des clips sont en place et testés (`tests/test_api.gd`) avec un backend factice réservé aux tests. Sans encodeur, le module répond `STATUS_UNAVAILABLE` (« no H.264 encoder in this version of the module ») et `start()` renvoie `ERR_UNAVAILABLE`.
- **V4** : capture Vulkan. **V11** : capture Compatibility (OpenGL de bureau). **V7** : tampon circulaire et vrais fichiers MP4 (vérifiés avec un encodeur de test).
- **V5** : encodeur Media Foundation. **Sous Windows, le module enregistre** (capture Direct3D 12, Vulkan ou OpenGL, choisie selon le rendu du jeu). Vérifié de bout en bout sur une machine NVIDIA (capture Vulkan, clip lu par VLC) ; reste à confirmer que l'encodeur retenu était le matériel, et à tester AMD et Intel.
- **V6** : capture Direct3D 12, vérifiée en CI sur WARP. **V8** : encodeur VA-API sous Linux (Intel, AMD), écrit et vérifié en CI pour le cas « indisponible », à tester sur du matériel.
- **V10** : mode segments.
- **V9** : l'état `PAUSED` est piloté par le garde-fou de performance (chute des fps du jeu, coût du module), et la fermeture n'attend jamais plus de 200 ms un thread du module.
- Les fonctions `_test_*` (tests et mesures) n'existent que dans les builds `template_debug`.
- Un seul avertissement par session, quel que soit le nombre de problèmes : la raison reste lisible par `get_status_reason()`.
- Les noms de fichiers : `clip_<AAAAMMJJ-HHMMSS UTC>_<4 chiffres hexadécimaux de session><numéro>_<reason>.mp4`.
