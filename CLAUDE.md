# CLAUDE.md — playtrail-video-godot

Module vidéo **facultatif** de Playtrail : une GDExtension, sous licence **MIT**, qui enregistre des clips de jeu **pendant les playtests uniquement**. Il peut aussi servir hors de Playtrail, comme enregistreur de clips pour n'importe quel jeu Godot 4.

Les deux autres dépôts :
- `quiche-lorraine/playtrail` : la plateforme (Symfony, PostgreSQL/TimescaleDB, stockage S3), sous AGPL ;
- `quiche-lorraine/playtrail-sdk-godot` : le SDK, un addon en **GDScript pur, sans GDExtension**, sous MIT.

Ce module est dans un dépôt à part pour que la règle « pas de GDExtension » du SDK reste intacte. Une même session peut travailler dans les trois dépôts : dans chacun, **on suit son propre `CLAUDE.md`** (plan, une branche et une PR par ticket, tests, analyse statique). Tout changement du contrat de données ou de l'API publique d'un dépôt passe d'abord par une proposition, validée par l'utilisatrice ou l'utilisateur.

## Langue et conventions

- On échange en **français**. La documentation interne (`docs/`, ce fichier) est en français.
- Le code, les identifiants, les messages de commit et les commentaires sont en **anglais**.
- **Conventional Commits** (`feat:`, `fix:`, `docs:`, `ci:`, `chore:`, `perf:`, `test:`…). Les titres alimentent le changelog de release-please.
- **Une branche `feature/...` et une PR par ticket**, dans l'ordre de `docs/plan-v1.md`. La PR est ouverte **en brouillon**, puis passée en **« Ready for review »** quand le ticket est fini et la CI verte.
- Releases avec **release-please**, depuis `main`.

## Règles impératives

1. **Ne jamais faire planter ni ralentir le jeu.**
   - Aucune exception, aucun `ERR_FAIL`/`CRASH_COND` ne sort du module vers le jeu.
   - Toute erreur (pilote, encodeur absent, format non géré, disque plein…) **désactive l'enregistrement pour la session** et se signale **une seule fois** par `push_warning`. Ensuite, silence.
   - Budget : **moins de 0,1 ms par frame en moyenne sur le thread principal**, mesuré, pas estimé. Une PR qui touche le chemin de capture donne ses chiffres.
   - Pas d'E/S disque, pas d'allocation de plusieurs Mo, pas d'attente d'un autre thread sur le thread principal ni sur le thread de rendu.
2. **Aucun blocage à la fermeture.** On abandonne le clip en cours plutôt que d'attendre l'encodeur. Les fils de travail sont arrêtés par un drapeau ; si l'un ne rend pas la main à temps, on le laisse et la bibliothèque reste chargée (« pinned ») jusqu'à la fin du processus.
3. **Licences compatibles MIT.**
   - Autorisés : Media Foundation (fourni par Windows), VA-API / libva (MIT), libvpx (BSD), SVT-AV1 (BSD), code dans le domaine public ou CC0.
   - Interdits : x264, FFmpeg compilé en GPL, toute dépendance GPL.
   - OpenH264 : la couverture des brevets ne vaut **que pour le binaire distribué par Cisco**. Si on l'utilise, on le documente et on charge ce binaire, jamais une compilation à nous.
   - Toute nouvelle dépendance est proposée et justifiée avant d'être ajoutée. **En cas de doute sur une licence : s'arrêter et demander.**
4. **Confidentialité.**
   - Rien n'est enregistré hors des trois conditions d'activation (ci-dessous). Le module ne démarre jamais tout seul : il faut un appel explicite à `start()`.
   - **Pas de son** au départ.
   - Les fichiers sont effacés dès que le SDK les a envoyés (c'est le SDK qui efface). Le module plafonne l'espace disque utilisé et nettoie les fichiers orphelins.
   - Le module n'envoie **rien** sur le réseau.
5. **Versions supportées : les deux dernières mineures de Godot 4**, aujourd'hui **4.6 et 4.7**. La CI tourne sur les deux.

## Activation : seulement en playtest

L'enregistrement ne démarre que si les **trois** conditions sont réunies :

1. **Le module est présent dans le build.** Le studio exporte avec deux préréglages :
   - « Playtest » : inclut `addons/playtrail_video/` et l'étiquette de fonctionnalité `playtest` ;
   - « Release » : exclut ce dossier par le filtre d'export. Le jeu publié ne contient aucun code natif.
2. **Le studio l'a activé pour ce playtest** sur la plateforme (ajout au contrat de données, proposé dans les deux autres dépôts).
3. **Le testeur est en mode identifié** et a accepté la collecte, la vidéo étant listée dans ce qui est collecté. Une session anonyme n'enregistre jamais.

Sans le module, le SDK ne fait rien de plus, sans erreur. Le SDK détecte le module sans le référencer en dur (`Engine.has_singleton(...)`), pour que son code se charge même quand le dossier est absent.

## Ce que fait le module

- Capture l'image du jeu **sans bloquer le thread principal** : lecture asynchrone sur le rendu Vulkan (Forward+ et Mobile), puis un second chemin pour le rendu Compatibility (OpenGL).
- Encode en **H.264** dans un thread à part : Media Foundation sous Windows (encodeur matériel NVIDIA, AMD ou Intel choisi par l'OS), VA-API sous Linux avec un encodeur logiciel de secours.
- Garde une **mémoire tampon circulaire** (30 s par défaut) et écrit un clip MP4 sur demande (retour F8, erreur, crash, appel du jeu). Peut aussi enregistrer la session en segments de quelques secondes.
- Réglages par défaut prudents : **720p, 30 i/s, débit plafonné**. **S'arrête de lui-même si les fps du jeu chutent**, pour ne pas fausser les mesures de performance du playtest.
- L'API GDScript est minimale et documentée dans `docs/api.md` une fois validée. Toute nouvelle méthode, propriété ou signal public passe d'abord par une proposition.

## Organisation du dépôt

- Projet Godot complet à la racine (`project.godot`), `godot-cpp` en sous-module (`godot-cpp/`).
- Sources C++ dans `src/`. L'extension compilée et son `.gdextension` vont dans `addons/playtrail_video/` : c'est **le seul dossier publié**.
- `demo/` (scène de démo, scène de mesure), `tests/`, `tools/`, `docs/` sont exclus de l'archive publiée par `.gitattributes` (`export-ignore`).
- CI GitHub Actions : compilation Windows x86_64 et Linux x86_64, tests headless sur 4.6 et 4.7, archive de release.

## Documents de référence

- `docs/architecture.md` : pipeline, threads, choix techniques.
- `docs/plan-v1.md` : tickets V0, V1… dans l'ordre. On ne saute pas de ticket.
- `docs/v0-mesures.md` : résultats du prototype de mesure, qui conditionnent le chemin de capture.
- `docs/propositions/` : propositions en attente de validation (API, contrat de données). **Rien qui en dépend n'est écrit avant validation.**

## Quand s'arrêter et demander

- Un choix produit (ce qui est enregistré, quand, combien de temps on garde).
- Une licence ou un brevet.
- Un changement du contrat de données ou de l'API publique.
- Des mesures qui dépassent le budget de la règle 1.
