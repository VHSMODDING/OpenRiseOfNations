# Améliorations au-delà du jeu d'origine (pour plus tard)

Idées notées le 2026-12-12, pas commencées. Le jeu de base reste fidèle à l'original : chaque amélioration est une
option, désactivée par défaut, et ne touche que l'affichage. La simulation et le lockstep LAN ne changent pas, chaque
joueur peut donc avoir ses propres réglages.

## Réglages

- Le panneau Graphismes d'origine (OptionsWin, GRAPHICSPANE) ne change pas.
- Un bouton « Avancé » ouvre un panneau séparé, dans le style du jeu, avec toutes les options ci-dessous.

## Zoom

- Aujourd'hui : les 7 niveaux de l'original (`kZoomRatio` dans `apps/shared/game.cpp`, facteurs 0,08 à 1,0).
- Ajouter 2 ou 3 niveaux plus proches (×1,5, ×2, ×3) et un zoom progressif à la molette.
- Limite : les modèles et les textures de 2003 sont en basse résolution. Ça reste correct jusqu'à environ ×2.
  Le filtrage est déjà anisotrope 16×.
- À ajuster en même temps : vitesse de défilement par niveau, brouillard et culling, sélection au clic.

## Effets graphiques (par rapport gain / travail)

1. **Anticrénelage MSAA** (2×, 4×, 8×) sur la cible HDR, pour supprimer les bords en escalier.
2. **Échelle de rendu et Retina** : rendu en pleine résolution des pixels, échelle de 50 à 200 %.
3. **Vraies ombres portées** (shadow map orientée sur le soleil de l'ère, filtrage PCF), à la place des ombres
   simples de l'original.
4. **Occlusion ambiante** (SSAO) : léger assombrissement au pied des bâtiments et dans les creux.
5. **Eau** : reflets et vagues.
6. **Bloom et teintes d'ère réglables** (le bloom existe déjà, `--no-bloom`), limite d'images par seconde ou
   images libres, VSync.

## Ordre proposé

1. Zoom étendu et progressif, MSAA, échelle de rendu Retina.
2. Ombres portées.
3. SSAO et eau.

Chaque étape à faire sur Metal (`platform/metal`) et GL (`platform/gl`, Windows), avec des captures de comparaison.
