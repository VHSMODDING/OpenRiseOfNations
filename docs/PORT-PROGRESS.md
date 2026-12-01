# OpenRiseOfNations : suivi unique du portage

> **Règle : ce fichier est le seul document de suivi.** Chaque action (fonctionnalité, correctif, test, décision,
> simplification) doit y être notée et mise à jour dans la même session, dans la section concernée et dans le
> journal en bas. Les specs techniques restent dans `docs/*-spec.md` ; ici on note l'état, pas le détail.
> (`docs/STATUS.md` a été fusionné ici le 2026-12-01.)

Dernière mise à jour : 2026-12-01. Branche du fork : `VHSMODDING/OpenRiseOfNations` → `lan-multiplayer-skirmish-setup`.
Rien n'est commité depuis `c6246bc` (tout est dans l'arbre de travail).

## Objectif

OpenRiseOfNations jouable sur macOS (app Metal + build SDL2/OpenGL) et Windows (.exe SDL2/OpenGL, cross-compilé
MinGW), avec des parties LAN crossplay Mac ↔ Windows. Pas de compatibilité réseau avec le jeu original.

## Socle hérité (ex-STATUS.md, état au 2026-10-13)

- **Phase 1, rendu du champ de bataille : fait.** `ronmap` rend tout scénario en Metal (terrain, eau, rivières,
  montagnes, forêts, bâtiments / unités, éclairage, HDR, bloom), sélection d'unités.
- **Phase 2, fondations de la simulation : fait.** Règles (`engine/sim/rules*`, identiques au bloc de règles du
  replay), grille du monde (`ron-world` = `worlddump.mjs` sur les 156 scénarios), specs replay / état / sauvegarde /
  boucle de frame / ordres / déplacement.
- **Phase 3, simulation : en cours.** Boucle de frame, unités, ordres, PathFinder, formations, brouillard, combat
  (étapes 1-6), production (étapes 1-11), économie (étapes 1-13), BigHugeScript (compilateur + VM, 472/813 builtins),
  IA adverse (ai-spec étapes 1-11), capture / élimination / victoire. Détails et stubs : `docs/sim-implementation.md`.
- HUD (`ui-port.md`) : barre, ressources, sélection, carte de commandes, minicarte, curseurs ; UI des scripts et
  audio (AVFoundation) ; menu principal avec l'art du jeu.
- Méthode : l'ingénierie inverse produit une spec dans `docs/` (fonctions/adresses citées, pas de code décompilé
  commité) + un outil JS de référence dans `re/tools/` ; le C++ est vérifié octet par octet contre ces références.
- Recherché : des sauvegardes / replays du jeu original (oracle de fidélité, voir `replay-spec.md`).

## Fait (portage Mac / Windows / LAN)

### Plateformes et builds
- `build-mac.sh` (app Metal `ronmap`, outils), `package-mac.sh` (→ `build/OpenRiseOfNations.app` universelle + `.dmg`).
- `build-sdl.sh` (Mac SDL) et `build-sdl.sh windows` (`WIN_DEPS=…/deps-win`, → `build/windows/`, libs statiques).
- Port SDL2 + OpenGL 3.3 (`platform/gl`, `platform/sdl`, `apps/sdl`), rendu identique au Metal.
- Polices : repli sur les polices système quand celles du jeu manquent.
- Workflow GitHub Actions.

### Réseau LAN (`engine/net/`)
- Lockstep déterministe, l'hôte relaie, checksum à chaque frame, protocole v5 (setup joueurs + couleurs, options,
  empreinte des mods).
- `-ffp-contract=off` partout ; maths déterministes dans le générateur de cartes.
- Vérifié : arm64 hôte ↔ x86_64 client (Rosetta) synchronisés (Europe 3000 frames, carte aléatoire 2000 frames).
- Pas encore testé sur un vrai PC Windows.

### Menus
- Écran de configuration de partie comme l'original (Joueur / Nation / Couleur / Difficulté / Équipe + options) en solo
  et en LAN, Mac Metal et SDL (`apps/shared/setup_screen.hpp`).
- Gestionnaire de mods (cases à cocher du jeu, contrôle de compatibilité, choix du dossier Workshop).
- Les joueurs non humains passent à l'IA du jeu (port de l'IA originale).

### Générateur de cartes aléatoires (`engine/mapgen/`)
- Notre propre générateur avec les assets du jeu (mapstyles, tilesets, eau, ressources).
- Résultat identique au bit près entre architectures.
- **Corrigé le 2026-12-01** (artefacts en marches d'escalier) : les rivages étaient encodés en `land 3`, ce que le jeu
  n'utilise jamais. Maintenant c'est de la terre normale avec le drapeau côte et le sous-type `COAST_BASE` du tileset ;
  le demi-eau porte les drapeaux 0x88, et les drapeaux par case (chunk 99 : WATER/COASTAL/OCEAN) sont remplis, si bien
  que la surface de l'eau couvre aussi le plateau peu profond.

### Simulation
- Soins et attrition (`sim/attrition.*`, `process_healing`).
- Garnisons (`sim/garrison.*`) : entrer, sortir, tout éjecter, flèches ; commandes + UI.
- Transports : les unités terrestres embarquent, traversent l'eau et débarquent (propagation du flag de chemin 4 à
  chaque arrivée sur un point, comme `Unit::do_move`). Déterminisme vérifié (Europe 6000 frames, arm64 = x86_64).

### Aviation (`sim/air.*`, 2026-12-01)
- Bases : aérodromes (10 avions), porte-avions (7, pas de bombardiers), silos (missiles) ; les avions produits restent
  dans la base.
- Ordres : patrouille aérienne (LAUNCH_PATROL, opcode 11 : décollage, orbite, engagement des ennemis dans le rayon de
  réponse, avions en priorité), frappe aérienne / changement de base / rappel (FLIGHT, opcode 28).
- Carburant = mana du type (1 par frame en vol) : à sec, retour à la base d'origine ou à la plus proche, atterrissage
  et plein ; sans base, l'avion est perdu. Les bombardiers rentrent après une passe.
- Altitude de croisière 1300 à 1900 au-dessus du sol (montée / descente progressives).
- Interface (Mac + SDL) : Frappe aérienne, Patrouille aérienne, Rappel sur les avions et les bases ; clic droit avec
  des avions = frappe sur un ennemi, sinon patrouille.
- Déterministe (test 3 chasseurs vs 2 chasseurs + 1 fantassin, arm64 = x86_64).
- Simplifié : pas de roulis / tangage (le vol est une trajectoire entière à vitesse constante), tirs en dégâts directs
  sans projectile visible, missiles et nucléaire non branchés, IA qui n'utilise pas encore l'aviation.

### Interface
- **Une seule application pour tous les OS** (2026-12-01) : toute l'appli est dans `apps/shared/` (options de la ligne
  de commande, menus, vue de jeu, HUD, UI des scripts, carte de commandes, LAN) et `platform/common/` (moteur d'UI +
  polices stb_truetype, rendu des unités, quad du logo), écrits contre l'API `ron::gfx`. Par OS il ne reste que le
  moteur de rendu (`platform/metal` / `platform/gl`, même API) et une coquille fenêtre + événements
  (`apps/map-mac/main.mm` ~330 lignes, `apps/sdl/main.cpp` ~200 lignes). Avant : `main.mm` + `frontend.mm` (~6400
  lignes) traduits à la main en `game.cpp` + `frontend.cpp`. Vérifié : captures Mac (Metal) et SDL (OpenGL) identiques
  au pixel près sur le menu, 36 pixels sur 1 024 000 différents en jeu. Les options de test Mac (`--select`, `--option`,
  `--move`, …) marchent maintenant aussi sous Windows. Préférences : fichier `settings.txt` partout (Mac :
  `~/Library/Application Support/OpenRiseOfNations/`, réglages NSUserDefaults importés au premier lancement).
- Bouton DISBAND (dissoudre) dans la carte de commandes, unités et bâtiments (Mac + SDL).

### Héros (en cours, `docs/heroes-spec.md`)
- Liste des héros par joueur (`sim/heroes.*`) : créée à l'init de toute unité héros, libérée à sa mort ; rayon
  d'aura (améliorations des généraux, Parménion, Wellington, Koutouzov, Armée de terre cuite, patriotes) ;
  `find_hero` / `has_general` réels à la place des stubs (déplacement de groupe en marche forcée, LOS Ptolémée /
  PDG, pillage du despote / Spitaménès à la capture). Testé : cegeneral3 (14 généraux), europe, capture, 3000 frames avec IA, arm64 = x86_64.
- Sorts (`sim/spells.*`) : commande SPELL (opcode 23, passe déjà par le LAN), ordre CAST_SPELL, `do_cast`, coût et
  mana (dépense, régénération, bonus français / Memnon / tech), sorts actifs et expiration. Sorts sans cible
  seulement. Sorts de général faits : embuscade, marche forcée (vitesse des troupes dans le rayon, vérifiée sur
  cemicrowars : +19 %), ravitaillement. `ron-sim --spell WHO:o@FRAME/TYPE` (635 embuscade, 636 marche forcée).
- Retranchement (unités militaires inactives dans le rayon, sans ennemi proche, en territoire allié sauf Antipater).
- Interface : boutons Marche forcée / Retranchement / Embuscade (ligne 1, icônes du jeu) sur la carte de commandes,
  Mac et SDL / Windows.
- Reste : leurres, sorts ciblés (espions), STOP_SPELL,
  autres termes d'aura (armure, attaque, soins), héros de gouvernement (apparition / réapparition), IA qui lance des
  sorts.

## Simplifications connues (TODO)
- Transports : au débarquement, les autres passagers ne sont pas éjectés automatiquement.
- Garnisons : placement à la sortie, retour au travail, avions sur aérodromes / porte-avions, ville (assimilation).
- Carte de commandes : ATTACK_TO (attaque-déplacement), REPAIR, ALARM désactivés ; postures, formations,
  exploration auto, patrouille absents.
- Interface : infobulles, panneau bibliothèque, marché, messages de jeu hors scripts, calque territoire de la minicarte.
- Chantiers de construction dessinés comme des bâtiments finis.

## Prochaines étapes
1. **Héros / généraux** : liste, aura, sorts sans cible, embuscade / marche forcée faits ; ensuite boutons UI,
   retranchement, leurres (voir section Héros).
2. Aviation : projectiles visibles, missiles, IA aérienne, roulis / tangage.
3. Sauvegardes.
4. Restes d'interface (voir TODO), règles CBP [H].
5. Test LAN réel Mac ↔ Windows.
6. Restes de simulation : sorts (espions, généraux), packers / routes des caravanes, CTW, terraformation,
   sauvegarde / chargement des scripts, bonus de leader (techs / raretés / merveilles).

## Outils de test
- Jeu sur ce Mac : `/Users/yohanmbp/Library/Application Support/Steam/steamapps/common/Rise of Nations`
  (scénarios dans `scenario/`, ex. `Chess Exercise/cegeneral3.scx` pour les généraux).
  x86_64 : `UNIVERSAL=1 bash build-mac.sh` puis `arch -x86_64 ./build/ron-sim ...`.
- `build/ron-sim <jeu> <scx> --frames N --digest-every K` : empreintes déterministes (comparer arm64 / x86_64).
- `build/ron-lan-sim` : hôte + client LAN simulés.
- `build/ronmap <jeu> "random:STYLE:TAILLE:SEED:JOUEURS:VILLE:EQUIPES" --no-fog --no-hud --snapshot x.png`.
- Ghidra : `re/tools/ghidra-run.sh DecompileFunctions.java re/jobs/<args>.txt`.

## Journal

Une ligne par action, la plus récente en haut : `AAAA-MM-JJ : quoi (fichiers / résultat du test)`.

- 2026-12-01 : unification Mac / Windows : `apps/shared/{app,game,frontend,hud,script_view,launcher,platform,host}`,
  `platform/common/{ui,unit_draw,logo_quad}`, moteur Metal réécrit avec l'API de `platform/gl` (`ron::gfx`), PNG dans
  `engine/render/png`, coquilles `apps/map-mac/{main,platform_mac}.mm` et `apps/sdl/main.cpp`. Builds Mac / SDL / Windows ;
  captures Mac = SDL (menu 0 pixel différent, jeu 36/1 024 000).
- 2026-12-01 : héros étape 3 : carte de commandes commune `apps/shared/command_card.hpp` (Mac + SDL), boutons de
  sort (icônes TEX_* des sorts chargées dans `rules_techs.cpp`, hors image des règles), retranchement. Snapshot Mac
  vérifié (boutons visibles), exe Windows compilé, cemicrowars / cegeneral3 / europe arm64 = x86_64, 0 échec.
- 2026-12-01 : héros étape 2 : `engine/sim/spells.{hpp,cpp}` (SPELL / CAST_SPELL / mana / process_spells /
  embuscade / marche forcée / ravitaillement), vitesse de marche forcée dans `movement.cpp`, `Order.spell/paid`,
  `ron-sim --spell`. Tests : cemicrowars avec sorts, cegeneral3, europe, capture, 3000 frames `--ai-every 8`,
  arm64 = x86_64, scripts 0 échec. Non vérifié explicitement : le refus d'un 2e sort faute de mana.
- 2026-12-01 : héros étape 1 testée : cegeneral3 / europe / capture, 3000 frames, `--ai-every 8`, digests
  identiques arm64 / x86_64, scripts 0 échec.
- 2026-12-01 : héros étape 1 : `engine/sim/heroes.{hpp,cpp}`, `HeroRec`/`hero_mark` dans `game.hpp`, branché dans
  `objects.cpp` (init), `combat_death.cpp` (close), `capture.cpp`, `groups.cpp`, `fog.cpp` ; spec `docs/heroes-spec.md`.
  `build-mac.sh` OK ; tests sim non lancés : l'install du jeu (`~/Games/RiseOfNations`) est absente de ce Mac.
- 2026-12-01 : `docs/STATUS.md` fusionné dans ce fichier, devenu le suivi unique (CLAUDE.md et README mis à jour).
- 2026-12-01 : aviation (bases, patrouille, frappes, carburant), correctif des rivages du générateur de cartes.
