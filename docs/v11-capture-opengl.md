# V11 — Capture Compatibility (OpenGL)

Le rendu Compatibility n'a pas de `RenderingDevice` : la capture passe par OpenGL 3.3 (`src/gl_capture.*`, classe `GlCapture`), sur le thread de rendu, avec le contexte de Godot.

## Fonctionnement

1. **Sur le thread de rendu, à chaque capture :**
   - copie réduite (`glBlitFramebuffer`) de la texture du viewport vers notre tampon d'image à la taille de sortie ;
   - `glReadPixels` vers un *pixel buffer object*, ce qui est asynchrone ;
   - pose d'une barrière (`glFenceSync`).

   Godot ne voit rien changer : son état OpenGL (tampons d'image liés, tampon de lecture, alignement, texture et *renderbuffer* liés, test de ciseaux) est enregistré avant et rétabli après.
2. **À une frame suivante**, si la barrière est passée (vérifié avec un délai nul, sans attente), le tampon est mappé en lecture.
3. **Le thread de lecture** convertit les pixels RGBA en NV12 (BT.709, plage limitée, calcul entier), avec les bandes noires, et passe l'image à l'encodeur.
4. **La frame suivante** démappe le tampon et le remet en service.

Les fonctions OpenGL sont chargées à l'exécution depuis le contexte courant (GLX ou EGL sous Linux, `opengl32.dll` sous Windows). Les quelques constantes nécessaires sont déclarées dans `src/gl_api.h`, sans en-tête ni bibliothèque à lier.

Seul le pilote `opengl3` (OpenGL de bureau) est accepté ; `opengl3_es` et `opengl3_angle` répondent « indisponible ».

## Vérifié (Godot 4.6.3 et 4.7.2, Mesa llvmpipe sous Xvfb)

- **Pipeline complet** (`tools/v11/gl_clip.gd`, scène figée) : capture OpenGL, encodeur de test, MP4. Aucune image perdue, aucune erreur.
- **Sens et couleurs.** La dernière image du clip, comparée à la capture d'écran de Godot (`get_image()`), donne un **PSNR de 36,7 dB**, contre 39,2 dB pour Vulkan, où la conversion se fait sur le GPU en flottants. Un premier essai a montré que Godot range les textures de viewport en Compatibility ligne du haut en premier : la copie n'inverse donc pas l'image.
- **Sans OpenGL** (headless, ou un autre pilote) : `UNAVAILABLE`, avec la raison.

## Ce qui n'a pas pu être mesuré ici

Avec llvmpipe, OpenGL est rendu par le CPU : la copie et la lecture s'exécutent sur le thread de rendu lui-même. Le coût relevé, environ 3 ms par frame, est donc celui du pilote logiciel, pas celui du module. Sur un vrai GPU, `glReadPixels` vers un *pixel buffer object* rend la main tout de suite, et la copie est faite par le GPU. **La mesure du coût sur une vraie machine reste à faire** avant de considérer ce chemin comme tenant le budget, comme pour Vulkan.

Autres limites connues :

- **Conversion sur le CPU.** Le passage en NV12 coûte environ 4 ms par image sur le thread de lecture (ici), soit environ 12 % d'un cœur à 30 i/s. Un shader de conversion sur le GPU le supprimerait ; à décider après la mesure.
- **Taille du viewport.** Lue avec `glGetTexLevelParameteriv`, qui n'existe qu'en OpenGL de bureau.
- **Thread de rendu séparé.** Non testé avec Compatibility.
