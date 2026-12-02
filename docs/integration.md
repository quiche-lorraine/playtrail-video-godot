# Intégrer le module dans un jeu

## 1. Copier l'addon

Copier `addons/playtrail_video/` (avec `bin/`, tiré de l'archive de release) dans le projet. Rien d'autre à activer : l'extension se charge au lancement et enregistre le singleton `PlaytrailVideo`.

À la **toute première** ouverture du projet dans l'éditeur après l'ajout, l'éditeur peut planter en se fermant. C'est un défaut de Godot avec toute GDExtension, qui ne touche pas le jeu : voir `docs/developpement.md`.

## 2. Deux préréglages d'export

Dans *Projet > Exporter*, pour chaque plateforme :

| Préréglage | Étiquettes de fonctionnalité (*Features*) | Filtre d'export (*Resources > Filters to exclude*) |
|---|---|---|
| **Playtest** | `playtest` | (rien) |
| **Release** | (rien) | `addons/playtrail_video/*` |

- Le build **Playtest** contient le module et l'étiquette `playtest` : le module accepte de démarrer.
- Le build **Release** ne contient ni le `.gdextension` ni les bibliothèques : **le jeu publié ne contient aucun code natif du module**, et `Engine.has_singleton("PlaytrailVideo")` y vaut `false`.

**Vérifier un build Release** :

- aucun fichier `libplaytrail_video.*` ne doit se trouver à côté de l'exécutable (Godot y copie les bibliothèques des GDExtension exportées) :

  ```bash
  ls build/release/ | grep -i playtrail_video
  ```

  La commande ne doit rien afficher.
- dans le jeu exporté, `Engine.has_singleton("PlaytrailVideo")` doit valoir `false`.

## 3. Avec Playtrail

Rien d'autre à faire : le SDK Playtrail détecte le module et n'appelle `start()` que si les trois conditions sont réunies.

1. Le build est un build de playtest.
2. Le studio a activé la vidéo pour ce playtest.
3. Le testeur est identifié et a accepté la vidéo.

Le SDK appelle `save_clip()` sur F8, sur une erreur et sur un crash, envoie les clips, puis les efface. Ces appels côté SDK et plateforme sont des propositions en attente (`docs/propositions/contrat-video.md`).

## 4. Sans Playtrail

L'API est décrite dans `docs/api.md`. L'essentiel :

```gdscript
var video: Object = null

func _ready() -> void:
    if Engine.has_singleton("PlaytrailVideo"):
        video = Engine.get_singleton("PlaytrailVideo")
        video.clip_saved.connect(func(path: String, info: Dictionary) -> void: print("clip: ", path))
        video.start() # refusé sans l'étiquette "playtest", et dans l'éditeur

func _on_bug_reported() -> void:
    if video and video.is_available():
        video.save_clip(20.0, "bug")
```

C'est le jeu qui envoie les fichiers et qui les efface : le module n'envoie rien sur le réseau.

La scène `demo/clip_demo/` montre l'usage complet (F8). Dans un build de debug, `godot --path . -- --test-encoder` la fait tourner avec l'encodeur de test interne, en attendant les vrais encodeurs.

## 5. Ce qui marche aujourd'hui

| | Windows x86_64 | Linux x86_64 |
|---|---|---|
| Capture Vulkan (Forward+, Mobile) | oui | oui |
| Capture Direct3D 12 | à venir (V6) | — |
| Capture Compatibility (OpenGL de bureau) | oui | oui |
| Encodeur H.264 | Media Foundation : logiciel vérifié en CI, clip vérifié sur une machine NVIDIA ; AMD et Intel à tester | à venir (V8, VA-API) |

Sous Linux, sans encodeur, le module répond `STATUS_UNAVAILABLE` (« no H.264 encoder in this version of the module ») : il ne fait rien, sans erreur. Sous Windows, il répond aussi `STATUS_UNAVAILABLE` sur une édition « N » sans Media Foundation.

Le pilote de rendu par défaut des **nouveaux projets Windows depuis Godot 4.6 est Direct3D 12**. Tant que V6 n'est pas fait, il faut régler *Rendering > Rendering Device > Driver.windows* sur `vulkan` pour enregistrer sous Windows.
