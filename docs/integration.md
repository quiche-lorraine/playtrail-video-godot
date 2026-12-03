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

Rien d'autre à faire : le SDK Playtrail (à partir de la version qui suit la 0.13.0) détecte le module et n'appelle `start()` que si les trois conditions sont réunies.

1. Le build est un build de playtest.
2. Le studio a activé la vidéo pour ce playtest, dans le dashboard (durée des clips, déclencheurs).
3. Le testeur est identifié et a accepté la vidéo.

Le SDK appelle `save_clip()` à l'ouverture du formulaire F8 (le clip ne part que si le retour est envoyé) et à la première occurrence d'une erreur (au plus un clip par durée de clip) ; il utilise les segments si le studio les a demandés. Il envoie les clips à la plateforme, puis les efface. Un crash ne donne pas de clip : le processus s'arrête avant que le module écrive ; seuls les segments gardent la fin d'une session interrompue.

Le studio regarde les clips sur la page de la session (chacun à sa place dans la frise) et sur la page du retour. Le format des échanges est dans le contrat de données de la plateforme (`quiche-lorraine/playtrail`, `docs/contrat-de-donnees.md`, section 10) ; la proposition d'origine, validée le 2 décembre 2026, reste dans `docs/propositions/contrat-video.md`.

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
| Capture Direct3D 12 | oui (vérifiée en CI sur WARP, à tester sur un vrai GPU) | — |
| Capture Compatibility (OpenGL de bureau) | oui | oui |
| Encodeur H.264 | Media Foundation : logiciel vérifié en CI, clip vérifié sur une machine NVIDIA ; AMD et Intel à tester | VA-API (Intel, AMD) : écrit, à tester sur du matériel ; indisponible sur NVIDIA |

Sous Linux, sans VA-API qui encode le H.264 (pas de libva, GPU NVIDIA, machine sans GPU), le module répond `STATUS_UNAVAILABLE` avec la raison : il ne fait rien, sans erreur. Sous Windows, il répond aussi `STATUS_UNAVAILABLE` sur une édition « N » sans Media Foundation.

Sous Windows, le module enregistre avec les trois pilotes de rendu de Godot : Direct3D 12 (par défaut des nouveaux projets depuis Godot 4.6), Vulkan et OpenGL (Compatibility).
