# Playtrail Video for Godot

Enregistreur de clips vidéo pour Godot 4 (4.6 et 4.7), sous forme de GDExtension. Il garde en mémoire les dernières secondes de jeu et écrit un clip MP4 (H.264) sur demande, sans bloquer le jeu. Licence : MIT.

C'est le module vidéo **facultatif** de [Playtrail](https://github.com/quiche-lorraine/playtrail), la plateforme de suivi de playtests. Il peut aussi servir seul, dans n'importe quel jeu Godot.

> **État : en conception.** Rien n'est encore utilisable. Le plan est dans [`docs/plan-v1.md`](docs/plan-v1.md), l'architecture dans [`docs/architecture.md`](docs/architecture.md).

## Principes

- **Seulement pendant les playtests.** Le module ne démarre jamais tout seul. Avec Playtrail, il faut à la fois que le build soit un build de playtest, que le studio ait activé la vidéo pour ce playtest et que le testeur, identifié, l'ait acceptée. Une session anonyme n'enregistre jamais.
- **Jamais au détriment du jeu.** Moins de 0,1 ms par frame en moyenne sur le thread principal. Toute erreur désactive l'enregistrement pour la session, avec un seul avertissement. Il s'arrête de lui-même si les fps du jeu chutent, et n'attend jamais l'encodeur à la fermeture.
- **Rien sur le réseau.** Le module écrit des fichiers ; c'est le SDK Playtrail (ou votre jeu) qui les envoie, puis les efface.
- **Pas de son**, 720p et 30 i/s par défaut, débit plafonné.
- **Licences compatibles MIT** : Media Foundation sous Windows, VA-API sous Linux. Ni x264, ni FFmpeg GPL.

## Plateformes

| Système | Capture | Encodage |
|---|---|---|
| Windows x86_64 | Vulkan (Forward+, Mobile), puis Compatibility | Media Foundation (matériel NVIDIA, AMD, Intel, ou logiciel de Windows) |
| Linux x86_64 | Vulkan (Forward+, Mobile), puis Compatibility | VA-API (sans VA-API, le module est indisponible) |

## Intégration (prévue)

1. Copier `addons/playtrail_video/` dans le projet.
2. Créer deux préréglages d'export :
   - **Playtest** : ajoute l'étiquette de fonctionnalité `playtest` et garde `addons/playtrail_video/` ;
   - **Release** : exclut `addons/playtrail_video/*` par le filtre d'export. Le jeu publié ne contient alors aucun code natif.
3. Avec Playtrail, il n'y a rien d'autre à faire : le SDK détecte le module et le pilote. Sans Playtrail, voir l'API dans `docs/api.md` (à venir).

## Développement

- `godot-cpp` est un sous-module : `git clone --recursive`.
- La scène de mesure du ticket V0 est dans `demo/v0_capture_bench/`, avec `tools/v0/run_bench.sh` pour la lancer.
- Les règles du projet sont dans [`CLAUDE.md`](CLAUDE.md).
