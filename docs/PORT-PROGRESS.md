# OpenRiseOfNations : suivi unique du portage

> **Règle : ce fichier est le seul document de suivi.** Chaque action (fonctionnalité, correctif, test, décision,
> simplification) doit y être notée et mise à jour dans la même session, dans la section concernée et dans le
> journal en bas. Les specs techniques restent dans `docs/*-spec.md` ; ici on note l'état, pas le détail.
> (`docs/STATUS.md` a été fusionné ici le 2026-12-01.)

Dernière mise à jour : 2026-12-12. Branche locale : `main`. Dépôt : `VHSMODDING/OpenRiseOfNations`.
État git au 2026-12-12 (soir) : `main` a 25 commits non poussés (c7ca185..éditeurs) et 1 commit distant à
récupérer (56b5802, README) ; arbre de travail propre après le commit des éditeurs. Dernière release publiée : v0.1.1 ;
`VERSION` = 1.0.0 (release en attente).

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
- Sélection : attaque et armure avec bonus, portée minimale et maximale, statistiques des défenses actives.
- Combat (Mac + SDL) : barre de vie des unités ennemies visibles visées par les unités locales sélectionnées.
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
- Lockstep déterministe, l'hôte relaie, checksum à chaque frame, protocole v10 depuis le 2026-12-12 (salon : noms des
  pairs, messages de salon ; découverte UDP 47625), v9 avant (empreinte étendue, règles multijoueurs, setup joueurs + couleurs, options,
  empreinte des mods, reprise, Cannon Time, verbe Drop). Un client perdu en partie est abandonné (Player::drop),
  la partie continue ; la perte de l'hôte termine encore la partie.
- `-ffp-contract=off` partout ; maths déterministes dans le générateur de cartes.
- Vérifié : arm64 hôte ↔ x86_64 client (Rosetta) synchronisés (Europe 3000 frames, carte aléatoire 2000 frames).
- Pas encore testé sur un vrai PC Windows.

### Menus
- Pages du menu principal identiques à topmenu.xml (bloc EE) depuis le 2026-12-10 : mêmes boutons, mêmes titres, rien
  de grisé, logo du projet « Open Rise of Nations » par défaut depuis le 2026-12-12 (le logo EE du jeu avec
  `RON_EE_LOGO=1`), barre de mise à jour et ligne de crédit en bas. Les fonctions absentes (QuickMatch, classements, GameSpy) répondent par un message ; éditeur de scripts et éditeur de scénarios ouverts depuis le 2026-12-12 (voir le journal) ; « Navigateur de
  parties » / « LAN » ouvrent la NetSearchWin de l'original depuis le 2026-12-12 (liste des parties du réseau local,
  Rejoindre, Rejoindre IP, Créer, Retour ; Observer grisé), puis le salon multijoueur dans SetupWin (toutes les
  options, chat, cases Prêt, synchronisé entre l'hôte et les clients). « Bataille rapide » ouvre directement la
  configuration (carte aléatoire), comme SetupWin ; l'ancien écran inventé « Bataille rapide » (liste de cartes) n'est
  plus atteint par aucun menu ; les cartes Custom sont dans « Charger un scénario ». La barre « Dossier du jeu » reste.
- « Charger un scénario » et « Charger une partie » ouvrent la fenêtre LoadWin de l'original depuis le 2026-12-12
  (interface.xml LOADWIN : ruban titré, cadre, liste de fichiers et dossiers, champ du nom, Charger / Suppr. /
  Retour), à la place de l'ancien écran de liste inventé.
- Écran de configuration de partie à la mise en page de setupwin.xml depuis le 2026-12-10 (SetupWin : fenêtres
  joueurs / règles / options, combos rulesN remplis par les CATEGORIES de rules.xml, préréglages de Règles du jeu,
  options grisées sous Standard, masquées sous Scénario), solo et LAN, Mac Metal et SDL (`apps/shared/setup_screen.hpp`,
  `iface_layout_resized`). Manquent : description du scénario, chaîne de version, boutons Options / Inviter, cases
  à cocher des options, observateurs, mods, styles d'équipes autres que Diplomatie / Équipes perso, préréglages 6/7/8/10/11.
- Partie personnalisée, en solo et en LAN : si les âges se croisent, le dernier choix est conservé et
  l'autre âge s'aligne sur celui-ci. Les parties sur un seul âge restent possibles.
- Fenêtre Steam Workshop du jeu (WorkshopWin + PaneModManager, workshopwin.xml) depuis le 2026-12-12 : liste
  des mods installés (priorité, couleurs du jeu), Activer / Désactiver, priorité, fichiers et tags Steam calculés
  comme le jeu, « Recharger les actifs » ; Désinscrire / Publier grisés (Steam). `apps/shared/workshopwin.*`.
- Écrans d'origine depuis le 2026-12-12 : « Apprendre à jouer » (TutorialWin), À propos (AboutBox), popups au
  gabarit BasePop (fond parchemin, marges et boutons du jeu).
- Les joueurs non humains passent à l'IA du jeu (port de l'IA originale).

### Générateur de cartes aléatoires (`engine/mapgen/`)
- Notre propre générateur avec les assets du jeu (mapstyles, tilesets, eau, ressources).
- En escarmouche, les départs Small Town et Large Town conservent la ville et les citoyens du préréglage.
  L'IA suit l'ouverture City Center Only pour construire les bâtiments que le générateur ne place pas encore.
- Résultat identique au bit près entre architectures.
- **Corrigé le 2026-12-01** (artefacts en marches d'escalier) : les rivages étaient encodés en `land 3`, ce que le jeu
  n'utilise jamais. Maintenant c'est de la terre normale avec le drapeau côte et le sous-type `COAST_BASE` du tileset ;
  le demi-eau porte les drapeaux 0x88, et les drapeaux par case (chunk 99 : WATER/COASTAL/OCEAN) sont remplis, si bien
  que la surface de l'eau couvre aussi le plateau peu profond.

### Simulation
- Animaux gaïa (`sim/animals.*`, 2026-12-10) : troupeaux des ressources (Herds::init_herd, Herd::create_units,
  dérive Herd::process), Animal::process / work / do_idle (pâture, retour vers le troupeau, animaux de ferme), oiseaux
  (patrouille + Animal::think_bird), volées `Objects::add_flock`, visibilité AnimalData::is_seen. Joueurs 8 et 9
  valides comme dans Game::init_rules_and_teams.
- Fermes : sélection, infobulle d'effectif et ordres de travail sur la carte, sans sprite supplémentaire.
- Apparence des bâtiments : mise à jour du modèle en place lors des changements d'âge ou de type.
- Rendu des troupeaux de ressources (Mac + SDL) : variantes choisies par la simulation, sans cible de clic.
- Barre de vie de la cible visible des troupes et défenses sélectionnées, bâtiments compris.
- Pertes de PV des unités locales : repère rouge temporaire et barre de vie, même hors sélection.
- Soins et attrition (`sim/attrition.*`, `process_healing`).
- Noms de villes : les graines de scénario sur 32 bits restent valides pour les villes suivantes.
- Garnisons (`sim/garrison.*`) : entrer, sortir, tout éjecter, flèches ; commandes + UI.
- Transports : les unités terrestres embarquent, traversent l'eau et débarquent (propagation du flag de chemin 4 à
  chaque arrivée sur un point, comme `Unit::do_move`). Déterminisme vérifié (Europe 6000 frames, arm64 = x86_64).
  Transformation en barge (`sim/transport.*`, sort 0x28a, cast_transport / eject_contents) : la barge reprend ordres
  et chemin, l'unité ressort à terre avec eux ; la sélection suit l'unité dans la barge et au débarquement.

### Aviation (`sim/air.*`, 2026-12-01)
- Bases : aérodromes (10 avions), porte-avions (7, pas de bombardiers), silos (missiles) ; les avions produits restent
  dans la base.
- Ordres : patrouille aérienne (LAUNCH_PATROL, opcode 11 : décollage, orbite, engagement des ennemis dans le rayon de
  réponse, avions en priorité), frappe aérienne / changement de base / rappel (FLIGHT, opcode 28).
- Carburant = mana du type (`Unit::process` : +1 par image en vol ; dans la base, plein par AIR_UNIT_MANA_RECHARGE et
  soin tous les AIRCRAFT_HEAL_RATE[niveau] images, 2/3 pour les bombardiers). À sec : retour (`check_fuel`) vers la
  base d'origine ou la plus proche, approche alignée sur la piste (bâtiments : par le sud dans la moitié nord de la
  carte ; porte-avions : leur cap), atterrissage (`land_plane`) ; sans base, l'avion est perdu (3689).
- Vol (`Unit::do_air_physics` complet, 2026-12-03) : altitude de croisière tirée toutes les 8 images ((13..19) × 100,
  1600 pour les bombardiers) ; `bank_aircraft` (roulis = part de la vitesse de virage × 55 × 0,33, 10°/image, à plat
  sous 200 au-dessus du sol, virage = `air_turn_speed` du roulis, ralenti à 3/4 en retour incliné) ; `pitch_aircraft`
  (tangage ±2°/image jusqu'à 40, montée = tangage × 25 / 20, chasseurs étagés au-dessus / au-dessous de leur cible
  aérienne, piqué à mi-altitude sur une cible au sol, plané d'approche, vitesse réduite en montée raide et divisée par
  2 dans les 0x600 finaux) ; passe de mitraillage (cible trop proche pour tourner : tout droit puis demi-tour) ;
  évitement du bord de carte ; cercle de combat tournoyant (`dogfight`).
- Patrouille (`do_air_patrol`) : points de passage (relatifs au porte-avions d'origine), orbite du dernier, l'ordre
  suivant de la file prend le relais ; toutes les 16 images cible près du dernier point (avions en chemin, le reste
  une fois arrivé) → STRAFE en tête ; toutes les 32 images bâtiment ennemi vu au point courant → STRAFE. STRAFE
  (`do_strafe`) : anticipation d'un avion à plus de 0xc00, cible perdue → retour à la patrouille ou à la base ; STRAFE
  sans cible = rappel / changement de base (vide la file à l'atterrissage).
- File de lancement (`Object::do_launch`, FRAMES_BETWEEN_LAUNCHES = 15 lu dans .data) : les ordres donnés à des avions
  dans une base y attendent ; un avion plein part toutes les 15 images (changement de base vers une base pleine →
  patrouille au-dessus ; STRAFE sans cible ni point → abandonné). Les ordres restent à l'atterrissage (non explicites) :
  l'avion refait le plein et repart. Silo : le missile lance le compte à rebours du silo (sa recharge), puis
  `Build::do_missile_launch` (événement 20 : son MISSILE_LAUNCHED, « missile détecté » 0x8fc, « nucléaire lancé »
  0x8e8 / « détecté » 0x8d4 + sons).
- IA aérienne de `do_launch` (joueurs non humains, toutes les 32 images) : meilleure cible entre villes attaquées
  (alliées × 2), forts et merveilles ennemis (pondération des merveilles, ×10 / ×100), en évitant la DCA 0x20b à
  0x900 sans STEALTHBOMBER ; les avions de la base y patrouillent (chasseurs seuls au-dessus d'un allié). Silo (toutes
  les 128 images) : nucléaire sur villes (bâtiments × (pv + 1000)), forts, merveilles sans unité amie à 0x1800 et pas
  à l'Armageddon ; autres missiles : villes attaquées (sinon 1 fois sur 10, ÷ 50), forts, merveilles, bâtiments.
- Interface (Mac + SDL) : Frappe aérienne, Patrouille aérienne, Rappel sur les avions et les bases ; clic droit avec
  des avions = frappe sur un ennemi, sinon patrouille.
- Déterministe (test 3 chasseurs vs 2 chasseurs + 1 fantassin, arm64 = x86_64).
- Tirs (2026-12-03) : vrais projectiles (`fire_ammo`) ou animation d'attaque (bombes larguées par les événements
  d'animation), recharge du type ; les bombardiers paient `bombing_mana_cost` de carburant par passe (plus de « une passe
  et retour »).
- Attaque au sol des avions (AIR_ATTACK_GROUND, `Group::action_air_attack_ground`) : avions, et avions / missiles dans
  les aérodromes, porte-avions et silos sélectionnés ; un missile par ordre, un groupe avec des bombes nucléaires ne lance
  qu'elles ; refus avec message (bouclier antimissile, territoire en paix, hors de portée = carburant × vitesse,
  « plus de carburant »). Le missile meurt en tirant. Bouton ATTAQUER LE SOL (1,0) sur les avions, (3,3) sur les bases
  (emplacement original non confirmé).
- Missiles : bouclier antimissile à l'impact (messages 0x690 / 0x6a4) ; nucléaire (`sim/nuke.*`, Nuke::add_nuke /
  do_damage) : onde de choc de 100 à SPLASH × 0xc0 (délai 10, 30 images), dégâts une fois par objet, déclaration de
  guerre des IA touchées sur leur sol, Armageddon +1 à 110 images ; `nukes_in_flight`.
- Réactions : une base touchée fait décoller son dernier chasseur plein (`Object::attempt_launch`, compteur de lancement
  plein, rien en cours) ; porte-avions en patrouille → `Group::action_scramble` (avions au repos et pleins en patrouille
  au-dessus) ; un porte-avions neuf arrive avec ses chasseurs-bombardiers (le maximum) ; ralliement (`Build::train`) :
  tous les points valides deviennent des points de passage, le premier sur un bâtiment ennemi → STRAFE (missile refusé
  par un bouclier : 0x99c en rouge), sur une autre de nos bases → changement de base ; les attaques de groupe recadrent
  les STRAFE en cours. Tir anti-aérien : FLY_LOW à moins de 0x900 de la cible / du point / de la base
  (`is_flying_low`), sinon FLY_HIGH.
- Rendu nucléaire (NukeOut, événement 21) : anneaux de feu / de poussière suivant l'onde, champignon (tige, chapeau),
  éclair d'impact, tremblement de la caméra, sol brûlé permanent (`nukescorchedearth1..4.tga`, modèles `nukestem`,
  `nukecap`, `nukeglowring`, `nukedustring`). Formes approchées (les shaders de bruit de l'original ne sont pas portés).
- Avions dessinés à leur altitude avec roulis et tangage. Simplifié : relief du cratère (`terraform_for_nuke` non
  décompilé), animation d'atterrissage (spec anim), oiseaux gaia.

### Interface
- Textes traduits : alignement des entrées sur les identifiants de la table de base pour les fichiers réordonnés.
- Aide en jeu : âges, catégories de recherche de la bibliothèque, sorts, survol des unités locales et revenus
  de la ville, du marché et de la raffinerie.
- **Commandes** : limites de fermes, bonus de temple et de général selon les recherches et ressources.
- **Merveilles** : points et effets dans les infobulles des 17 merveilles selon les règles de la partie.
- **Infobulles et effectifs** : la carte de commandes affiche les descriptions disponibles des bâtiments et unités.
  La sélection et le survol indiquent les places occupées et la capacité de nos bâtiments de collecte en activité.
- **Ordres des citoyens** : Maj + clic droit sur un chantier ou un bâtiment endommagé ajoute le travail à la file.
  Le bouton Réparer accepte aussi Maj au clic sur la cible. La règle de simulation pour la collecte reste inchangée.
- **Une seule application pour tous les OS** (2026-12-01) : toute l'appli est dans `apps/shared/` (options de la ligne
  de commande, menus, vue de jeu, HUD, UI des scripts, carte de commandes, LAN) et `platform/common/` (moteur d'UI +
  polices stb_truetype, rendu des unités, quad du logo), écrits contre l'API `ron::gfx`. Par OS il ne reste que le
  moteur de rendu (`platform/metal` / `platform/gl`, même API) et une coquille fenêtre + événements
  (`apps/map-mac/main.mm` ~330 lignes, `apps/sdl/main.cpp` ~200 lignes). Avant : `main.mm` + `frontend.mm` (~6400
  lignes) traduits à la main en `game.cpp` + `frontend.cpp`. Vérifié : captures Mac (Metal) et SDL (OpenGL) identiques
  au pixel près sur le menu, 36 pixels sur 1 024 000 différents en jeu. Les options de test Mac (`--select`, `--option`,
  `--move`, …) marchent maintenant aussi sous Windows. Préférences : fichier `settings.txt` partout (Mac :
  `~/Library/Application Support/OpenRiseOfNations/`, réglages NSUserDefaults importés au premier lancement).
- Sélection et survol (Mac + SDL) : ressource des marchands et pêcheurs locaux en cours de collecte.
- Bouton DISBAND (dissoudre) dans la carte de commandes, unités et bâtiments (Mac + SDL).
- Carte de commandes (2026-12-01, `UnitOut::make_options` relu) : ATTACK_TO (attaque-déplacement : MOVE_TO avec
  `orders = 2`, ou attaque si on clique un ennemi), REPAIR (citoyens, SWARM_AROUND ordre 13 ; clic droit d'un citoyen
  sur un bâtiment allié : construire un chantier / réparer un bâtiment abîmé), exploration auto (UNITMASK 0x100,
  orange quand active), et avec le **menu avancé** (bouton `advanced_options` de la barre, réglage `AdvancedMenu`) :
  PATROL (4,0), STANCE (2,2) et FORM (3,2) qui montrent la posture / formation la plus fréquente (icônes TEX_ORDERS_0,
  orange si mélangées ; clic = suivante, Maj = précédente). Curseurs Attack To / Repair pendant le ciblage.
- Minicarte : ruines visibles et gisements disponibles. Survol des ressources rares et des poissons sur le terrain.
- Alarmes (`sim/alarm.*`, ALARM opcode 27) : bouton ALARM_PEASANT des citoyens (chacun file dans le bâtiment ami le
  plus proche qui a de la place, filtre FILTER_CAN_GARRISON = 21 porté dans `valid_filter`), et ALARM / ALL_CLEAR des
  villes en (4,0) : les citoyens dans le rayon de la ville s'y abritent jusqu'à sa capacité (ville + bâtiments de sa
  liste), puis la fin d'alerte vide les bâtiments. Bâtiments : BACK_TO_WORK (1,3), EJECT_ALL (2,3), DISBAND (4,3)
  remis aux places de la spec.
- Bulles sur la carte pour les découvertes, les arrivées de caravanes et l’assimilation des villes.
- Infobulles (ui-spec 6.5) sur la carte de commandes : après 2 ticks immobile, boîte en bas à gauche au-dessus du
  HUD (plaque « scroll » teintée noir, largeur ≤ moitié de l'écran, polices helpbox_size1..5), titre NAME + DESC
  d'options.xml, et pour former / rechercher / construire le nom du type et son coût en icônes (blanc si payable,
  rouge sinon). Balisage `{ } [ ] {*n #ICONn` et plaque « scroll » dans `platform/common/ui` (réutilisés par
  `script_view`).
- Survol des six ressources de base : aide de collecte et exemples avec stock et revenu actuels.
- Marché (ui-spec 6.2, `draw_market_area` / `draw_market_button` / `on_button_clicked`) : volet gauche du panneau
  des ressources, titre Acheter | Vendre (noms d'options.xml), une paire de boutons par bien du marché (nourriture,
  bois, métal, pétrole) avec le prix en richesse par lot de 100 (chiffres jeu 1, teinte achat 0x006C1E / vente
  0x007B9B, x2/3 si désactivé). Clic = BUY 57 / SELL 60 (Maj = x5, Alt = tout) via `issue_buy / issue_sell`. Les
  trois volets (marché / ressources / infrastructure) s'ouvrent et se ferment au clic, état gardé dans `ResourcePanel`.
- Minicarte : clic et infobulle des boutons citoyens inactifs, militaires, généraux et objectifs.
- Minicarte : calque territoire (render_borders) : couleur de bordure du propriétaire par demi-wcoord, alpha 0x50
  dedans / 0xC8 sur les bords (voisin non possédé ou non allié), sous le brouillard ; recalculé toutes les 15 frames.
- Simulation : patrouille au sol (`sim/patrol.*` : PATROL opcode 10, ordre GROUP_PATROL, `do_patrol`,
  `redo_patrol_order` dans `finish_insert`), UNITMASK opcode 32 (`group_action_unitmask`).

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
- Leurres (cast_create_decoy, durée decoy_time, attrition en vue ennemie), STOP_SPELL (opcode 29), auras d'armure
  (UnitData::armor), d'attaque (UnitData::attack) et de soins (Antipater / Wellington, héros de gouvernement), IA :
  branche héros de think_spellcaster + Army::use_generals (2026-12-02).
- Aura de LOS (Ptolémée, PDG) : déjà portée dans `object_los` (fog.cpp). Vitesse de siège ×2 près de 0x162 et
  repli de l'infanterie moderne seulement sans général en marche forcée (movement.cpp) faits le 2026-12-04.
- Chariots de ravitaillement (2026-12-04) : liste `Supplies` (`supplies_init` / `close` / `find_supply` /
  `supply_radius`, sim/heroes.*) tenue par Unit::init, Unit::close et Unit::set_type ; branchée sur l'attrition
  (`process_supply` : chariot, ou Darius / Koutouzov / 0x16e), les soins (supply_heal_rate, + français, Versailles) et
  `in_supply` (cadence de tir du siège). SUPPLY_HEAL_RATE vaut 0 dans les règles livrées : seuls les Français et
  Versailles soignent par les chariots, comme l'original.
- Héros de gouvernement (2026-12-04) : FILTER_GOV_HERO (23) dans valid_filter, `find_gov_hero` ; apparition à
  l'achèvement du Sénat (Build::activate), conversion du héros vivant ou formation quand le Sénat finit un
  gouvernement (Build::finished), Sénat d'une ville assimilée, minuteur de réapparition gov_hero_respawn × 15 à la
  mort (Unit::close) ; drapeau de l'espion du Kremlin à sa mort.
- Bouton de sort grisé quand tous les lanceurs sont occupés ou lancent déjà ce sort (indicateur d'Options::add) ;
  l'arrêt passe par la touche QUEUE (STOP_SPELL), comme l'original, qui n'a pas de bouton dédié.
- Sorts ciblés (2026-12-04, `heroes-spec.md` 4) : corruption, contre-espionnage, agent double, sabotage, tireur
  d'élite (get_range, is_valid_target @6763c0, do_cast ciblé avec approche, révélation et durée, casts et
  remboursements). Ciblage dans l'interface (Options::do_spell / target_spell : mode de visée, curseurs par sort,
  clic sur la cible). IA : branches espion et unité spéciale de think_spellcaster, Army::use_spies / use_scouts,
  FILTER_SPELL_TARGET (20) et ObjectsData::find (`objects_find`).
- Pillage (2026-12-04, `sim/plunder.*`) : Unit::plunder @605b00 (bonus aztèque de massacre, THEDESPOT /
  SPITAMÉNÈS, généraux / caravanes / chariots, remboursement inca), Build::plunder @623660 (valeur et bien du type,
  part construite d'un chantier, part du despote, vol russe, mines allemandes, Tikal), appelés comme l'original par
  Object::take_damage, Object::do_damage, Object::disband (marque aztèque 0x4000) et la démolition (cast_disband) ;
  ScenarioData::plunder et l'échelle de pillage par leader (+0x914) avec les builtins plunder_enable / _disable,
  set / get_plunder_scale. Messages 26 / 27 (« Pillage : +N ... », sons CARAVAN / BUILDING_PLUNDERED).
- THECITIZEN (0x164) : les villes ennemies dans son rayon s'assimilent plus vite (Build::process @61ff27 :
  minuteur d'assimilation reculé de thecitizen_assimilation_speed - 1 par image). Le sort Assimilate (cast_assimilate
  @671820) et le vol (PILFER, cast_pilfer @673e80) n'ont aucun lanceur dans les règles livrées (FROM None, aucune
  exception dans is_castable) : non portés, comme inutilisables dans l'original.
- BuildData::attack @62e610 : tours, forts et villes + general_building_attack avec un général dedans, Obsidienne,
  + antipater_garrison_attack_bonus avec Antipater en garnison.
- Héros CtW faits le 2026-12-11 (soin, alerte 2683, popup à sa mort : `docs/ctw-spec.md` 4.6). Cibles d'agent double de FILTER_SPELL_TARGET
  résolues le 2026-12-10 (bâtiment actif à garnison > 0).

## Simplifications connues (TODO)
Les défauts de raccordement des réglages, scripts, garnisons, défenses, victoires et sauvegardes relevés
le 2026-12-12 sont corrigés et couverts par `ron-regression`. Le choix des destinations de traversée et la
reprise des barges sont opérationnels ; la reproduction exacte de toutes les variantes de transport du jeu
d’origine demande encore des comparaisons dédiées. Le LAN sur un vrai PC Windows reste à vérifier.
L'audit du 2026-12-12 (journal) liste les écarts confirmés : menus absents (tourelles faites le 2026-12-12)
(rush rules, brouillage, pousseurs, régénération des escouades, provocations, déclarations de guerre des styles
d'équipes et IA think_scout / think_civilian_transport faits le 2026-12-12). Les 813 fonctions de script ont toutes une implémentation depuis
le 2026-12-12 (journal « Fonctions de script restantes »).

## Reste à faire (par priorité)

1. **Interface**
   - Menus réels (2026-12-03) : pages de topmenu.xml (MAINMENU / SOLO / MULTI / OPTIONS) avec help.xml, Options et
     profils (optionswin.xml, six volets, `apps/shared/optionswin.*`, réglages appliqués en jeu : vitesse, couleurs
     de relation, verbosité, volumes / musique, vitesse de défilement, départ en pause, options de leader), menu de
     jeu de MainMenu::go (Options, Charger, Astuces, Abandonner = Verb::Resign, Stats, Quitter), fenêtre d'astuces,
     crédits, À propos. Résolutions natives (modes de l'écran, plein écran) et langue (langues présentes dans Data/,
     polices CJK de secours). Libellés Fenêtré / Plein écran / Profils / Noms des joueurs traduits (loc 0x13fc4, 0x13fb0, 0xee98, 0xeeac).
   - Bibliothèque : terminée (2026-12-03 : codes 2 à 4 d'`options_disabled` morts dans l'exe ; techs au-delà de
     l'âge de fin vérifiées).
   - Messages et alertes du jeu hors scripts (MessageWin) : faits pour les techs (recherche terminée, âge d'un autre
     joueur, gouvernement), les captures de villes, les défaites et les alertes d'attaque (2684..2691) ; rencontres, diplomatie (tiers et coéquipiers), ruines, attrition, carburant, assimilation, croissance des villes et
     caravanes faites (2026-12-02) ; cité fondée, capitale déplacée, merveilles (finie / capturée / abandonnée), unités créées, limites de
     population / caravanes, recherche nucléaire, capitale perdue / reprise faites (2026-12-03) ; le 2026-12-05,
     événement générique 29 (`sim::game_message`) et la quasi-totalité des autres sources de la simulation (commerce,
     réparation, construction, bonus de bâtiments, récupération, attrition, ressource rare, victoire / minuteries,
     plafonds, file, sorts, aviation, garnison, dissolution, abandon d'un joueur, vitesse) et les validations côté
     console (garnison, collecte, file, refus de guerre, corruption / informateur). Faits le
     2026-12-10 : do_notice, Cannon Time, verify_trade, do_spell, conseils d'`execute_at_cursor` (collecte, université,
     réparation en territoire ennemi, ressources rares, transport maritime), abandon d'un pair (0xf0f0), protection
     contre le flood (0xb298). Faits le 2026-12-10 (suite) : 0x35d4 (portée des avions), 0x35e8 / 0x35fc (point de
     ralliement des bâtiments sur un objet : université avec une cité, bâtiment de la sélection), 0x36c4..0x36ec
     (marchands / pêcheurs sur une ressource). 0xd0ac n'est pas une migration d'hôte : c'est la ligne de journal du bouton Quitter d'EndGameWin (faite le 2026-12-10).
   - Mode HUD réduit : fait (2026-12-02) ; panneau de sélection réduit fait (2026-12-05 : barre de progression et file
     seules, rectangles `*_streamlined`, rognés par la fenêtre droite).
   - Minicarte : couleurs de relation et filtre par onglet faits (2026-12-02) ; panneau de statistiques : onglets 0 (scores),
     7 (statut diplomatique) et 8 (merveilles) faits (2026-12-06), onglets 1-6 faits (2026-12-10) ;
     noms et icônes de groupes (update_name) faits le même jour ; clics (Spot : diplomatie directe, groupes,
     CYCLE_BUILDING) et infobulles des lignes de chefs faits le 2026-12-10.
   - Infobulles : objets de la carte (nom, propriétaire, PV), minicarte, plafonds et boutons de barre (help.xml)
     faites (2026-12-02) ; OPTION_STATX / GOOD / QUEUE / UNIT_INFO, terrain (OPTION_LAND) et frontières faits le 2026-12-10
     (niveaux de verbosité faits le 2026-12-03 : Scene::load_help_key, LV/MV/NV/V, $HOTKEYSTRING). Raccourcis : table par
     défaut faite (2026-12-02), personnalisation faite (2026-12-03 : volet Raccourcis, `keymap.cpp`, prefs
     « Hotkey.NOM », touche affichée dans les infobulles). Chat (ChatBox, Verb::Chat, « Dialoguer ac alliés / tous /
     ennemis »), ping (Verb::Ping = process_ping, pic d'un point, anneau minicarte + son PING), OPTION_LEFT / RIGHT
     (do_rotate : formation ±60°), CYCLE_PATRIOT (héros de gouvernement), touche QUEUE faits le 2026-12-03.
     Modificateurs faits (QUEUE Maj -5 / Ctrl -10 ; rotation Alt 45° / Maj 30° / Ctrl 20° / 60°). Arcs de ping (PingSplineGenerator, glisser) faits le 2026-12-05.
   - Diplomatie : fenêtres principale et de négociation faites (diplo.cpp), résumé (draw_summary) et biens
     échangeables (draw_current_resources) faits le 2026-12-02 ; chat fait (2026-12-03 : journal STRINGBOX, EDITBOX,
     Dialoguer / ac allié / ac tous, colonne chat_state 0/1/2 = normal / destinataire de « Dialoguer » / ignoré),
     titres (Diplomatie / Négocier), boutons exiger / tribut affichant les montants (on_button_redraw), titres de
     draw_titles, verrou des équipes 0xe740, war_blocked, say_no_war (0x5f00 / 0x5f14 / 0x5f28, corrigé le 2026-12-05). Fenêtre de fin de partie (EndGameWin), écran de statistiques
     (AchieveWin : onglet Partie, 6 tableaux, 6 graphiques) et nubs (misc_point) faits le 2026-12-10. Chronologie complète
     (batailles, nukes, minuteries de victoire) et compteurs de vitesse synchronisés (commande PLAYER_SPEED) faits le
     2026-12-11 : l'interface est terminée.
2. **Carte de commandes** : terminée le 2026-12-03 (patrouille QUEUE_LAST, tir au sol des avions, emballage /
   déballage de l'artillerie, messages « hors de portée » / « territoire allié »). Historique : GUARD, FOLLOW, ATTACK_GROUND et ADVANCE faits (2026-12-02). Transformation en barge
   simulée (2026-12-02). Boutons TRANSPORT / DISEMBARK et barge de marines faits
   (2026-12-02 ; bonus de vitesse fait le 2026-12-10 dans `update_speed`, vérifié contre @6055c0 le même jour). Chaînes uber vérifiées.
3. **Héros** : terminés hors CtW (pillage, THECITIZEN, attaque des bâtiments avec général faits le 2026-12-04).
4. **Aviation** : terminée le 2026-12-03 (voir la section Aviation).
5. **Sauvegardes / chargement** : terminées le 2026-12-04. Format v3 (`apps/shared/savegame.*`) : instantané de tout
   l'état de la simulation (`engine/sim/snapshot.*`, compressé zlib, 0,7 Mo pour europe à f3000) en plus des
   commandes ; le chargement l'applique sur une partie neuve du même départ (≈ 2 ms au lieu du rejeu). Les commandes
   restent le repli (autre build : empreinte de disposition `snapshot_layout` différente, fichiers v1 / v2) et
   l'historique des sauvegardes suivantes. Pendant une rediffusion, la sauvegarde conserve les entrées
   d'interface déjà rejouées, sans les entrées à venir. Reste hors périmètre : le format natif `.rsv` de l'original (non lu).
6. **Test LAN réel Mac ↔ Windows** sur un vrai PC (seulement simulé avec Rosetta jusqu'ici).
7. **Simulation** : bonus de leader faits le 2026-12-10 (nations, raretés, merveilles, techs dans PV / armure /
   attaque / portée / vitesse, `engine/sim/unit_stats.cpp` ; effets d'achèvement des merveilles ; sorts « Aux armes »,
   Raser, Immortels…) ; animaux gaïa le 2026-12-10. Routes des caravanes faites le 2026-12-10.
   Commerce automatique : visibilité et accès au commerce extérieur corrigés le 2026-12-13. Terraformation au
   placement et victoire par la course aux techs faites le 2026-12-11. Reste : CTW (étapes 1, 2a, 2b, 3a et 3b faites le
   2026-12-11 : données, mise en place, scripts, tours, IA, diplomatie, cartes, échange nucléaire, styles de
   bataille, issue des batailles, carte, joueurs, scripts et résultat du jeu tactique, effets des cartes, barbares, interface 2D (4) et sauvegardes par journal (5) ; renforts, actions du joueur, négociation et barges des armées sur l'eau faits ; avions des armées, conquest_wonders, popup Talleyrand, héros CtW, noms de villes et cartes de grands penseurs faits le même jour ; carte 3D non portée par choix ; bulles d'aide (PointerWin), fenêtre ConquestStartWin et tribut des alliés faits le 2026-12-12). (« Règles CBP » retiré le
   2026-12-11 : rien de ce nom dans l'exe ni les données ; un mod de règles passerait par les fichiers de Data/.)
8. **Simplifications à reprendre** : soldées le 2026-12-10 (garnisons complètes avec avions, prélude
   ignore_orders, alertes / Armies::emergency, escorte d'artillerie IA, marché Maj / Alt, volet infrastructure,
   bibliothèque, fin d'âge « Information précoce ») ; reliquat dans « Simplifications connues ».

## Outils de test
- Jeu sur ce Mac : `/Users/yohanmbp/Library/Application Support/Steam/steamapps/common/Rise of Nations`
  (scénarios dans `scenario/`, ex. `Chess Exercise/cegeneral3.scx` pour les généraux).
  x86_64 : `UNIVERSAL=1 bash build-mac.sh` puis `arch -x86_64 ./build/ron-sim ...`.
- `build/ron-sim <jeu> <scx> --frames N --digest-every K` : empreintes déterministes (comparer arm64 / x86_64).
- `build/ron-sim <jeu> "random:STYLE:TAILLE:GRAINE:JOUEURS:VILLE:" --all-ai --ai-every K` : partie IA contre IA sur une
  carte aléatoire (toutes les places à l'IA), état de chaque IA toutes les K images (audit du 2026-12-12).
- `build/ron-sim ... --snap-at F` : instantané de l'état à l'image F, rechargé dans une partie neuve (re-sauvegarde
  comparée), la suite continue dans la partie chargée ; avec l'auto-contrôle, vérifie la sauvegarde complète.
- `build/ron-lan-sim` : hôte + client LAN simulés (`--save` / `--load`, `RON_NO_SNAPSHOT=1` : reprise par rejeu).
- `build/ronmap <jeu> "random:STYLE:TAILLE:SEED:JOUEURS:VILLE:EQUIPES" --no-fog --no-hud --snapshot x.png`.
- Ghidra : `re/tools/ghidra-run.sh DecompileFunctions.java re/jobs/<args>.txt`.

## Journal
- 2026-12-02 : diplomatie, négociation : résumé d'après `IFaceDiploNeg::draw_summary` @00801e30 (en-tête selon
  l'état : rien / don / exigence / proposition, entrante ou envoyée, chaînes 0x8b4c..0x8cc8 ; une ligne par bien
  hors connaissance « You give them / They give you N bien (Corruption: P%) », P = 100 − clamp(epoch[2] ×
  commerce_tribute + base_tribute, 1, 100) du donneur ; « Everyone declare war on X » par attaque commune ; pied en
  bas ; états 1 / 2 clignotants rouge / vert ↔ blanc toutes les 8 graphic ticks ; police 12 gris 188). Biens d'après
  `draw_current_resources` @00802e10 : lignes arrêtées au premier bien non disponible aux deux (type_avail), stock
  moins notre offre tant que nous n'avons pas accepté, chiffres bitmap. `update_click_stamp` @00803520 est vide (pas
  de flash au clic). Test : `RON_DIPLO_DEAL=0:100,1:-200,T:1,Z` (offres / traité / accords posés directement, test
  seulement) avec `RON_DIPLO_WHOM=1 --diplo` : capture vérifiée (« Incoming PEACE Proposal » en rouge, deux lignes à
  49 %, nourriture 300 → 200, ACCEPT / REJECT ; métal et pétrole masqués à l'âge 1). Non fait : verrou de
  team_style, exe Windows.
- 2026-12-02 : bibliothèque terminée. `draw_button_underlays` @00806960 relu : conforme (bande décalée selon le type
  d'âge, −4 px aux extrémités). Messages `options_disabled` (@00817990 carte, @00806b50 bibliothèque), partie
  bâtiments : `sim::build_options_disabled` (`costs.cpp`) : 1 « Captured! Assimilating » (+ m:ss restant pour une
  ville, d'après Build::process), 5 « Needs Nearby City » (hors `scenario_mode`) ; `State.disabled / disabled_msg`,
  la bibliothèque s'affiche alors en carte vide, message en police 18 blanc ombré noir centré sur les rangées 0-2,
  seuls EJECT_ALL / ALARM / ALL_CLEAR / BACK_TO_WORK / GATHER / DISBAND restent, rangée 3. Outils de test de l'appli :
  `--spawn-build WHO@TYPE@X,Y` (bâtiment fini, affiche son o) et `--end-tech N`. Captures : bibliothèque hors ville
  (carte aléatoire AFRICA et ceaging1) → « Needs Nearby City » + bouton Dissoudre ; bibliothèque dans la ville de
  ceaging1 avec `--end-tech 5` → âges II-VI éclairés, VII-VIII sombres. Format exact de `say_short_timer` supposé
  (m:ss), non vérifié en image. Exe Windows non recompilé.
- 2026-12-02 : bibliothèque, `draw_button_underlays` (@00806960, `re/decomp/library2`) : si la partie ne couvre pas
  les 8 âges (starting_technology ≠ 0 ou ending_technology ≠ 7), `hud::Library::partial_span` fait dessiner sous chaque
  bouton d'âge visible sa bande 46×39 de `age_underlay` (décalée de 47 px par âge, à rect − (5, 1), −4 px à gauche du
  premier et à droite du dernier). Compile (Mac) ; non vérifié en image (aucun scénario de test à période partielle).
- 2026-12-02 : diplomatie, popup de déclaration (Options::do_declare_war @007216b0, `re/decomp/diplo2`) :
  `MapRenderer::confirmDeclare` (diplo.cpp) : « Declare war on X? The cost is … » / « Cancel alliance with X? … »
  (coût du type 0x29c + whom, +8 en alliance, biens disponibles « n Bien » joints par « , »), Oui / Non modal
  (`runPopupLive`, hors sauvegarde : décision locale avant la commande), sinon warn_resources ; déjà en guerre :
  rien ; moins de ally_to_war_delay après une rupture : ligne rouge 0xe72c. Compilé (Mac, Windows) ; NON vérifié
  par capture (le --click sans dessin n'atteint pas la fenêtre diplo). Restent équipes verrouillées (0xe740),
  war_blocked, say_no_war, titre du popup.

- 2026-12-02 : interface, messages de jeu : GameEvents 10-18 émis par la simulation (présentation seulement, hors
  empreinte) : rencontre (`leader_meet`, say_meet), diplomatie (`leader_set_diplo`, set_diplo : lignes entre deux
  tiers rencontrés, DARK_ORANGE supposé (255,140,0)), coéquipier qui suit (ally_diplo : « War declared with … » /
  « Alliance cancelled with … »), ruines (`explore_goody`), attrition (`unit_suffer_attrition`, une fois par partie et
  par leader via `Game::attrition_warned`, 2 lignes blanche + rouge, Russie / usine), avions sans base (`fly_home`),
  assimilation (`city_assimilate`), croissance (`city_check_upgrade`), première caravane (`city_new_caravan`).
  `MapRenderer::eventMessage2` (chaînes traduites, couleurs neon / texte du leader, sons) ; `ron-sim` les affiche.
  Décompilés dans `re/decomp/messages`. Test europe 6000 images avec IA : événements présents, auto-vérification de
  déterminisme OK (digest `67ea3ed3`) ; `ronmap` : lignes « … have gone to war. », « War declared with … ». Pas de
  comparaison arm64 / x86_64 cette fois. Restent les bulles de texte et say_full_name.

- 2026-12-02 : interface, infobulles : `help.xml` chargé par `Hud::init` (ENTRY → STRING, BULLET = ligne « • »),
  `Hud::help_key` (Scene::load_help_key : clé, +MV, +NV), `help_key_at` (minicarte IFACEMINIMAP_MOUSEOVER, display
  MAIN, POPCAP / CITYCAP, boutons de barre, aide, menu) ; objets de la carte (`State::object_tip`,
  OPTION_MOUSEOVER_OBJECT simplifié : nom, propriétaire, points de vie ; 3 ticks d'attente). Captures ceaging1
  vérifiées (minicarte, éclaireur « Scout (Player) Hit Points: 50/50 »).

- 2026-12-02 : interface, minicarte : couleurs de relation (pref 0x100, OPTION_TOGGLE_FF_COLORS Alt+C, préférence
  `RelationColors` : soi bleu, allié cyan, ennemi rouge, neutre blanc) pour les points et le territoire
  (`minimapColor_rgb`) ; onglet des statistiques (`_statShown` / `_statMode`, Options::exec 0x7b / 0x7c / 0x87-0x90 :
  F12 / Maj+F12, Alt+Maj+0..9, préférences `StatShown` / `StatMode`) : territoire en bords seulement hors onglet
  Normal, unités filtrées (1 militaires, 2 économiques à soi et aux alliés, inactives clignotantes, 4 aucune).
  Capture cemicrowars vérifiée (bleu / rouge inversés). Le panneau de statistiques (onglet 0) est dessiné depuis le 2026-12-06.

- 2026-12-02 : interface, mode HUD réduit (IFaceMainBase::update_visibility @00811d40, on_redraw @00811600,
  décompilés dans `re/decomp/streamlined`) : `Hud::opened_` (OPTION_TOGGLE_IFACE_MAIN 317 : bouton display ou Alt+I,
  préférence `HudOpened`) ; réduit : minicarte au bout droit du rect droit, panneau droit à x = bord du panneau gauche
  (362 px à 1024), panneaux gauche / droit masqués sans sélection, barre seulement au-dessus du panneau gauche, pas
  d'horloge ni de boutons de barre, bords `left_tile_only` + `streamlined_end_cap`, flèches gauches ; le bouton display
  est dessiné après la minicarte. Captures ceaging1 vérifiées (sans sélection, ville sélectionnée, retour au mode
  ouvert). Simplification : le panneau de sélection garde son dessin normal (l'original n'y montre que la file).

- 2026-12-02 : interface, raccourcis clavier : `re/tools/keymap.mjs --cpp` génère `apps/shared/keymap_table.hpp`
  (≈290 entrées KeyMap par défaut, hors console et IDE de script). `MapRenderer::handleHotkey` (Console::exec_keymap) :
  mot de touche VK | Maj / Ctrl (ou Cmd) / Alt (lettres d'après le caractère, donc AZERTY respecté ; le reste d'après
  la position), mode 1 = menu de construction ; une entrée qui nomme un bouton de la carte de commandes l'exécute s'il
  est affiché et actif (TRAIN / RESEARCH / BUILD par lignée `type_is`, SPELL → kOptSpell), sinon option globale
  (`runGlobalOption_param` : F10 / F11 menu, pause, vitesse -/= (`_speed`, timings 200/125/67/50 ms, solo seulement,
  mot de vitesse dans l'horloge), zoom PgUp / PgDn, Alt+I interface, Alt+R/M/E volets, Maj+Y menu avancé, F9 diplo,
  Échap, Ctrl+Suppr, cycles et sélections `cycleSelect_how` (citoyens inactifs / actifs, militaires inactifs,
  généraux, éclaireurs, espions, bâtiments par lignée, recherches en cours ; Ctrl = sans centrer, Maj = tous), Home /
  Ctrl / Maj / Alt+Home), achat / vente au marché sélectionné. Touches de débogage déplacées : brouillard et bloom
  sur Ctrl+Alt+F / B (H et F libérés pour HALT / ADVANCE). Option de test `--key [shift+][ctrl+][alt+]X@F`.
  Captures ceaging1 vérifiées : C (ville sélectionnée et centrée), C puis V (citoyen en production), Alt+Maj+.
  (5 citoyens), B puis F (pose d'une ferme), = (horloge « Fast ») ; exe Windows compilé.

- 2026-12-02 : carte de commandes, GUARD / FOLLOW / ATTACK_GROUND / ADVANCE : `engine/sim/guard.{hpp,cpp}`
  (Group::action_guard @6fcd30, Unit::add_guard_order / update_guard_order / do_guard @5e5c70 avec la rotation du
  décalage de formation lue dans l'asm ; action_follow / do_follow @5e65d0 (suivi d'un passager via son navire) ;
  action_attack_ground @704520 / do_attack_ground @5f1410, `can_attack_ground` @61db20, `LeaderData::is_peace`
  @6e1200), verbes 9 / 30 / 31 (`issue_*`, `process_*`), `Order.guard_* / accuracy / attack_unit`, branchés dans
  `do_job` et `finish_insert` (QUEUE_FIRST). Carte : ADVANCE (2,0), GUARD (3,0), ATTACK_GROUND ((0,1), ou (1,0) en
  mer) en menu avancé (UnitOut::make_options @615fc0) ; ADVANCE = attaque-déplacement à 0x480 devant le groupe
  (Options::exec, asm @71aab1) ; curseurs 5 (tir au sol), 8 (patrouille : TODO retiré), 30 (garde).
  `ron-sim --guard / --follow / --attack-ground`. Notes : MoveOrder +0x24 = timer ; l'angle `- 0x10000000` du
  décompilé est un pointeur de 8 octets (= +180°). Tests cemicrowars : char qui escorte le général jusqu'à
  (8952, 21672), voiture blindée qui suit et s'arrête à ~1270, artillerie qui tire au sol toutes les ~110 images ;
  une cible lointaine en diagonale est refusée (vector_dist surestime de ~6 %, comme l'original). Empreintes 1500
  images avec IA identiques arm64 / x86_64 (`e1bb5e42`) ; exe Windows compilé. Boutons de la carte non vérifiés par capture.

Une ligne par action, la plus récente en haut : `AAAA-MM-JJ : quoi (fichiers / résultat du test)`.

- 2026-12-13 : les sauvegardes de partie et de campagne (y compris automatiques) passent par un fichier
  temporaire dont on vérifie la fermeture avant de remplacer la sauvegarde précédente. Test sur macOS avec
  une limite de 12 octets par fichier : les deux sauvegardes restent intactes, puis se rechargent après un
  nouvel enregistrement sans limite.

- 2026-12-02 : sauvegardes : format « rejeu » (`apps/shared/savegame.{hpp,cpp}`, `.ronsave` : Setup, siège local,
  image, commandes avec image et siège, réponses aux popups de script) rangé dans Application Support /
  %APPDATA% / ~/.local/share `OpenRiseOfNations/Saves`. `CommandManager::Record` garde le siège, `replay()` ;
  `net::encode_setup / decode_setup` factorisés (WELCOME du LAN inchangé) ; `MapRenderer::saveGame / resumeFrom`
  (rejeu image par image sans présentation, puis messages et événements de script ignorés) ; menu en jeu « Save
  Game » (hors LAN), menu principal « Load Game » (écran de liste `load`), `App::frontEndLoad`, options `--save
  PATH@F` / `--load FILE`, somme de contrôle affichée. Test : cemicrowars avec 3 déplacements, sauvé à f600 :
  partie continue et partie rechargée identiques à f1200 (`83315c30`) ; captures du menu principal (7 boutons) et de
  l'écran Load Game vérifiées. Exe Windows compilé.

- 2026-12-02 : interface, pings et sons des messages du jeu : `View::add_event` (ping minicarte dans la couleur du
  message, 180 ticks supposés, ANNOUNCE_CIRCLE ; jusqu'à 200, sans effacer les autres) et `View::play_global`
  (SoundGlobal) ; `MapRenderer::messageExtras`. Sons : RESEARCH_COMPLETE / AGE_ADVANCE_* / GOVERNMENT_CHANGE_*,
  YOU_CAPTURED_CITY / YOUR_CITY_CAPTURED, YOUR_CAPITAL_ATTACKED / ALLY_UNDER_ATTACK / CITY_BEING_ATTACKED /
  RAID_ATTACKED / SCOUT_ATTACKED / BEING_ATTACKED. Localisés : recherche (bâtiment), capture (ville), attaques
  (cible) ; `GameEvent` kind 8 porte x / y. Tests : cemicrowars `--play 1` f919 son + ping visible (capture),
  ceaging1 f201 RESEARCH_COMPLETE ; cemicrowars 2000 frames self-check OK ; exe Windows compilé. Écarts : AIR_RAID (attaquant avion) et les
  variantes de son de recherche (slots 0x34 / 0xc du type) non distingués ; durée du ping (ping_times) supposée.

- 2026-12-02 : simulation + interface, alertes d'attaque : estampilles de `Object::do_damage` @64a480 portées
  (`attack_stamps` dans `combat_damage.cpp` : seuil hits/4 ou /10 pour forts / tours / centres-villes, ville normale /
  capitale / raid, citoyen au travail sur un bâtiment de ville, propriétaire du territoire, unités / raids ; nouveaux
  `Leader.capital_stamp / ally_stamp`, `City.attack_stamp / raid_stamp` écrits) ; `GameEvent` kind 9 (+ x / y / city),
  affiché par `ron-sim` et traduit dans `eventMessage` (2684..2691, blanc, filtrage par joueur / allié). Tests :
  cemicrowars f918 « We are under ATTACK by Player! » (capture vérifiée en `--play 1`), tut2 / cemicrowars /
  cegeneral3 self-check OK. Notes : estampilles du leader à 0 au départ (mise à zéro supposée de LeaderData), donc
  pas d'alerte avant l'image 300 ; type d'éclaireur = 69 ; non faits : branche héros CtW (2683), `Armies::emergency`,
  ping / cercle, sons, `do_notice`. Exe Windows compilé.

- 2026-12-02 : interface, messages de capture et de défaite : `MapRenderer::eventMessage` (GameEvent 1 / 2, d'après
  `Cities::capture_city` @00733380 et `Leader::defeat` @006ecb00) : 275 / 274 / 270 (captureur : sans butin, un bien,
  capitale pillée), 277 / 272 (victime), 2306 « defeated » (gris, durée -2, clignotant : `Message.blink`, rythme
  `graphic_tick & 8` supposé). Tests tut2 : « City of Ethandun lost. » (f284, capture vérifiée), en `--play 1`
  « City of Ethandun captured. Plunder: +125 Metal » (f266) ; tut2 1000 frames self-check OK ; exe Windows compilé.
  Non faits : bulles, événements des alliés, `do_notice` ; défaite non vue à l'écran (ping et son ajoutés depuis).

- 2026-12-02 : interface, messages du jeu (1re tranche) : `gain_tech` notifié consigne un `GameEvent` kind 8 (journal
  outil, hors simulation) ; `MapRenderer::techMessage` (d'après `Leader::gain_tech` @006dcb60) : 2295 « research
  complete » (néon du joueur), 2298 âge d'un autre (rouge), 2299 / 2300 gouvernement ; `View::game_message` (durée
  standard), `MapRenderer::locStrings` partagé. Appelants de MessageWin listés par Ghidra (`re/jobs/callers_msgwin.txt`).
  Test : ceaging1, Written Word fini à f201, ligne affichée (capture vérifiée) ; cemicrowars 3000 frames self-check OK ; exe Windows compilé.
  Non faits : nom complet / « Computer », sons, `do_notice`.

- 2026-12-02 : interface, bibliothèque, vue des techs finales (exe Windows compilé) (« jeopardy ») : `Library.finals / fin[4]` (cellules
  40..43, types 579..582) dans `hud_library` (condition de `update_visibility` @008081e0 : `has_preq(579)`, pas de
  game_rules 11 ni de flags bit 31), `Hud::draw_final_techs` (d'après `on_redraw` @008071d0 / `on_button_redraw`
  @00807b00 : jep_back0, bouton allumé, étoile + overlay_complete, barre teintée par ligne, bouton éteint au survol
  si désactivé). Outils : `--tech T` et `--stock N` (appli, tests seulement). Captures ceaging1 vérifiées (580
  acquise, 579 lancée par clic avec barre, 581 / 582 disponibles). Écart : la condition `semaphore[1] & 8` d'`on_redraw`
  n'est pas modélisée.
- 2026-12-02 : commit `0e66529` (mini-bibliothèque, panneau bibliothèque, marché, alertes, infrastructure).

- 2026-12-02 : interface, bibliothèque. Mini-bibliothèque (`hud_mini_library` dans `game.cpp`, d'après
  `IFaceMiniLibrary::update_visibility` @008145a0 ; `Hud::draw_mini_library`, `on_redraw` @00814210 / `toggle`
  @00813860) : prochain âge et prochaine tech de chaque ligne, crans `epoch[cat]`, progression teintée (ORANGE âge,
  HOT_RED / CYAN / GREEN / YELLOW par ligne), clic = QUEUE_UP à la première bibliothèque, réduction persistée
  (`MiniLibraryOpen`), infobulle RESEARCH ; la ligne de messages des scripts descend à 100 px quand elle est ouverte.
  Panneau bibliothèque (`hud_library`, d'après `IFaceLibrary::update_visibility` @008081e0 ; `Hud::draw_library`) à la
  place de la carte pour une bibliothèque terminée : grille âges × lignes (colonne = TechTypeData age), boutons non
  dessinés quand le fond `_library_full` les montre déjà, acquis / en cours teintés (`get_tech_color` @72bd80),
  colonne de catégories = raccourci vers la tech disponible ; clic = OPTION_RESEARCH. Outil : `--click X,Y@F`
  (`MapRenderer::testClick`). Tests ceaging1 : mini-bibliothèque (Written Word mis en recherche, ressources débitées,
  barre de progression), réduction / réouverture, panneau (Code of Laws lancé depuis le panneau, infobulle Coinage).

- 2026-12-02 : interface, marché et ressources : `update_visibility` @0081ba60 relu (activation = `can_buy_sell`,
  achat si prix <= richesse, vente si stock >= 100 : déjà conforme ; sans échange, prix -1 donc pas de chiffres,
  corrigé). Infobulles des boutons du volet (`Hud::draw_tooltip` via `on_button_move` @0081b720 ; achat / vente :
  chaînes traduites 2719 / 2722 et 2715 / 2717 d'`Options::describe` @724460, lues par `StringTables`). Flash rouge
  (`MapRenderer::warnResources`, d'après `LeaderOut::warn_resources` @6d3650 / `Console::flash_resource` @7cb8e0)
  et jaune clignotant au-dessus du plafond (`draw_resource`). Correctif : `--hover` n'était pas gardé si le premier
  dessin ne trouvait rien sous la souris. Tests : captures caribbean (« Click to Buy 100 Food for 113 »), ceaging1
  (boutons sans prix ; Colosse trop cher → richesse en rouge, texte noir) ; exe Windows compilé.

- 2026-12-02 : interface, volet infrastructure : `infra_workers` (`econ_gather.cpp`, d'après `draw_infra_area`
  @00818270), `workers / worker_limit` dans `LeaderEconView`, `LeaderView` et `hud::Resources` (limite =
  `gather_slots`, caravanes = `get_caravan_limit(who, 1)`), lignes dessinées dans `Hud::draw_resources` (`draw_infra`
  @00817f30). Capture ceaging1 vérifiée (fermiers 3/3, bûcherons 2/3, autres 0/0). Moteur sim inchangé hors vue.

- 2026-12-01 : section « Reste à faire » réécrite (remplace « Prochaines étapes ») ; état des commits corrigé
  (`b5c476d` poussé sur la PR #1).

- 2026-12-01 : interface, marché : `Hud::res_button_rect / res_button_at`, volet marché dans `draw_resources`, clics
  des 3 bascules et des 8 boutons achat / vente dans `mouse_down / mouse_up` (`apps/shared/hud.*`), prix et
  `can_trade` dans `hud::Resources`, options 57 / 60 / 314-316 et préférence `ResourcePanel` dans `game.cpp`,
  `--option 57:BIEN@F / 60:BIEN@F` (achat / vente) et `315@F` (bascule) dans `app.cpp`. Correctif : `set_res_flags`
  invalide le cache de `layout()`. Tests : capture ceaging1 (boutons grisés, pas de marché), caribbean : achat de
  bois + vente de nourriture → bois 300→400, nourriture 300→200, richesse 408→359, prix mis à jour ; exe Windows
  compilé. Attention : chaque `--option 315` bascule la préférence enregistrée d'un lancement à l'autre.

- 2026-12-01 : minicarte, calque territoire : `MapRenderer::updateMinimapTerritory` (texture MINIMAP_TERRITORY),
  `State.has_territory`, couche dans `Hud::draw_minimap`. Capture ceaging1 vérifiée (territoire rouge autour de la
  ville). Vérification des étapes 1-2 : empreintes arm64 = x86_64 (ceaging1 avec alarmes, cemicrowars avec
  patrouille / exploration / ATTACK_TO, cegeneral3, cemicrowars 3000 frames IA), exe Windows compilé.
- 2026-12-01 : vérifié que les chantiers sont déjà dessinés (sous-couche CONSTRUCTION puis échafaudages selon
  l'avancement ; captures ceaging1, camp de bûcherons à f20 / f60 / f100) : TODO périmé retiré ici et dans `ui-port.md`.
- 2026-12-01 : interface étape 3, infobulles : `UiRenderer::markup / markup_width / scroll` (`platform/common/ui.*`),
  `Hud::draw_tooltip`, `hud::Tip`, `State.describe`, icônes `icon_texs.xml`, DESC d'options.xml, coût par
  `get_cost` dans `game.cpp`, option `--hover X,Y` de l'appli pour les captures. Captures Mac vérifiées (bouton
  Citoyen : nom + coût nourriture ; bouton Alarme : nom + description).
- 2026-12-01 : interface étape 2, alarmes : `engine/sim/alarm.{hpp,cpp}` (`group_action_alarm`,
  `group_action_alarm_peasant`), verbe 27 + `issue_alarm`, FILTER_CAN_GARRISON (21) dans `ai_setup.cpp`
  (`valid_filter`, jump table lue dans l'exe @67e44d), carte (ALARM_PEASANT / ALARM / ALL_CLEAR / BACK_TO_WORK),
  `ron-sim --alarm` et mention « inside » dans `--dump-every`. Tests ceaging1 : alarme des citoyens (bûcherons à
  l'abri), alarme de la ville (5 citoyens à l'abri à f150) puis fin d'alerte (sortie, retour au travail) ; capture
  de la carte d'une ville vérifiée.
- 2026-12-01 : interface étape 1, carte de commandes : `engine/sim/patrol.{hpp,cpp}` (PATROL / GROUP_PATROL /
  `do_patrol` / `redo_patrol_order`, UNITMASK), verbes 10 et 32 dans `commands.*`, `Order.wp_x/wp_y/wp_index`,
  `unit_is_busy` exposé (`production.hpp`) ; `command_card.hpp` (ATTACK_TO, REPAIR, AUTO_EXPLORE, PATROL / STANCE / FORM
  en menu avancé, couleur orange, icônes IFACETEX), `hud.*` (bouton advanced_options, `Option.iface/orange`),
  `game.cpp` (ciblages, `commandRepairAt`, curseurs, réglage `AdvancedMenu`), `--advanced` (appli), `ron-sim --patrol /
  --attack-to / --explore`. Tests : patrouille cemicrowars (allers-retours x 5 900 ↔ 9 000), exploration (EXPLORE_TO),
  ATTACK_TO arrivé à (20000, 20000) ; empreintes arm64 = x86_64 (cemicrowars avec les 3 commandes, cegeneral3,
  cemicrowars 3000 frames `--ai-every 8`) ; capture Mac de la carte vérifiée ; exe Windows compilé. Pas de comparaison
  avec les empreintes d'avant (pas d'ancien binaire) : la logique ne change que si ces commandes sont données.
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
- 2026-12-02 : diplomatie : verbes TREATY (37), DECLARE (38), CLEAR_ALL (40) (`issue_treaty`, `issue_clear_all`,
  traitements `process_treaty` @9473c0 / `process_declare` @9472b0 / `process_clear_all` @9470b0 vers
  `leader_action_*`) ; fenêtre IFaceDiplo (`apps/shared/diplo.cpp`, DIPLOWIN d'interface.xml) : titres, une ligne par
  leader (statut allié / paix / guerre, contact avec drapeau en couleur d'équipe, « Computer » / « Not Encountered »
  tant que non rencontré, bouton déclarer, nation, icône d'âge), Fermer ; ouverte par le bouton diplo de la barre
  (OPTION_DIPLO 163), Échap ferme ; option de test `--diplo`. Statut / déclarer envoient DECLARE directement (le
  popup de coût de `Options::do_declare_war` reste à faire), ainsi que la négociation, le chat et les clous décoratifs.
  Capture vérifiée, exe Windows compilé.
- 2026-12-02 : sauvegardes en LAN : « Save Game » disponible en LAN (setup de l'hôte : sièges et joueurs, commandes
  de tous les sièges) ; reprise : l'hôte en lobby choisit « Load Game », le nombre de joueurs doit être celui de la
  sauvegarde ; `Setup.resume` transporte le fichier `.ronsave` entier dans WELCOME (protocole 6, absent des anciens
  fichiers), les clients le gardent sous `Saves/LAN game.ronsave` et chaque pair rejoue jusqu'à l'image sauvegardée
  puis relance le lockstep (`Lan::begin`). `savegame::parse / read_file`. `ron-lan-sim` : `--save FILE`,
  `--load FILE`, ordres de test dérivés de l'image (reprenables). Test : 1200 images d'affilée et 600 + sauvegarde +
  reprise + 600 donnent le même état (`1ef3529e`), hôte et client synchronisés. Exe Windows compilé.
- 2026-12-02 : fenêtre de négociation IFaceDiploNeg (DIPLOWIN/NEGOTIATE, `drawDiploNeg`), ouverte par le bouton
  contact d'un leader rencontré : Demand / Offer par ressource (100, Maj 500, Alt tout le stock ou 1000 :
  on_button_clicked @00804320), stock et montants en jeu, cases Peace / Ally (proposer ou retirer le traité :
  on_check_clicked @00803bd0), attaques communes (nouveau verbe PROPOSE_ATTACK 45 -> `leader_action_attack`), bouton
  statut (déclarer), résumé simplifié, boutons accept / clear avec les libellés d'update_visibility @00804890
  (PROPOSE, SEND GIFT, DEMAND TRIBUTE, ACCEPT / REJECT, PAY TRIBUTE / REFUSE, CANCEL PROPOSAL / DEMAND), Back, Close.
  Correctif : le bit 2 des leaders signifie « en vie » (va), pas « éliminé ». Bornes sur `whom` dans les traitements
  TREATY / DECLARE / CLEAR_ALL. Test : `RON_DIPLO_WHOM=n ... --diplo`. Capture vérifiée, exe Windows compilé.
- 2026-12-02 : transports amphibies (`sim/transport.*`) : une unité terrestre capable de transport qui entre dans l'eau
  lance le sort 0x28a (Unit::set_new_location @5f8f30, Unit::do_cast) ; SpellType::cast_transport @670db0 crée une
  TRANSPORTBARGE (MERCHANTFLEET pour les caravanes) qui reprend ordres et chemin, même ratio de dégâts
  (Unit::same_damage, UnitData::total_damage) ; à terre, eject_contents rend les ordres (uber : via set_up_insert /
  finish_insert) et la barge vide meurt. UI : `MapRenderer::followTransports` remplace l'unité sélectionnée par sa
  barge puis la resélectionne au débarquement. Test caribbean `--move 0:16@48000,22000@5` : embarque vers f300-500,
  débarque (47880,22296) vers f1750 puis récolte. Digest 2000 frames `4aa7f64d` identique arm64 / x86_64, exe Windows
  compilé. Non vérifié : chaînes uber, capture de la sélection.
- 2026-12-02 : boutons TRANSPORT et DISEMBARK : verbe SET_TRANSPORT (14, `group_action_set_transport` @7024b0,
  `issue_set_transport`, `units_can_transport` = GroupData::can_transport @70b5b0) ; carte (UnitOut::make_options
  @615fc0) : TRANSPORT (1,2) pour les unités terrestres transportables et les barges chargées (grisé sous le niveau
  de transport du leader, orange quand actif ; bascule comme Options::do_transport @71c500), DISEMBARK (4,1) sur les
  barges chargées : clic au sol = SET_TRANSPORT 1 + MOVE_TO avec disembark = 1 (Options::picked_spot @721c40),
  curseur 29. `ron-sim --set-transport WHO:o@FRAME/flag` et `--disembark WHO:o@X,Y@FRAME`. Tests caribbean : sans
  ordre de transport, empreinte inchangée (`4aa7f64d`) ; transport désactivé : le citoyen ne prend pas la mer ;
  DISEMBARK de la barge 0:9 à f700 : retour, débarquement vers f1200, reprise du travail (`cfc37ae9`). Corrigé au
  passage deux fautes qui empêchaient la compilation dans le travail en cours sur la bibliothèque (`hud_library` :
  `_game` -> `g` ; `hud.cpp` sous-couches : `p.x` -> `p.left`). Non faits : capture de la carte, comparaison x86_64,
  exe Windows.
- 2026-12-02 : barge de marines : quand l'unité qui embarque est des marines (is 0x77), SpellType::cast_transport
  @670db0 pose `unit_masks2` 0x200 (`umask2::kMarineBarge`) sur la barge, puis update_hits @60e930 (+
  `americans_marine_hp_bonus`) et update_speed (terme marines toujours en TODO, comme le bonus de transport militaire).
  `ron-sim --spawn WHO:0@TYPE@X,Y@FRAME` (test seulement, `init_unit` hors commandes) ; le dump des unités
  embarquées affiche PV, vitesse et masks2 de la barge. Test caribbean : marines et citoyen apparus en (26500, 4500) et
  envoyés en mer : barges à 120 PV (bit 0x200) contre 50 ; régression `--move 0:16` inchangée (`4aa7f64d`).
- 2026-12-02 : chaînes uber au débarquement vérifiées : marines apparus (0:7 capitaine, 0:8 et 0:9 suiveurs) envoyés
  en (48000, 22000) : toute la chaîne embarque, traverse et sort à terre vers f1900 autour de (48086, 22086). Les
  suiveurs gardent leur ordre 14 tant qu'ils sont à bord (sans effet visible). Simplification « autres passagers non
  éjectés » retirée : chaque barge ne porte qu'une unité et `transport_unload` vide tout son contenu.
- 2026-12-02 : transports vérifiés : caribbean `--move 0:16@48000,22000@5` (`4aa7f64d`), + `--set-transport 0:16@1/0`
  (`defe53e1`, le citoyen reste à terre), + `--disembark 0:9@26000,8000@700` (`02ffa2d3`), marines apparus 2400 images
  (`5f6753f8`) : arm64 = x86_64 sur les quatre. Captures : bouton TRANSPORT orange sur le citoyen, barge resélectionnée
  en mer avec DISEMBARK. Exe Windows compilé.
- 2026-12-02 : héros : STOP_SPELL (Group::action_stop_spell @6fd7a0, `issue_stop_spell`, `ron-sim --stop-spell
  WHO:o@FRAME`) ; leurres (SpellType::cast_create_decoy @674370, durée de vie et attrition dans Unit::process) ;
  auras UnitData::armor @610160 et UnitData::attack @6103c0 dans `obj_armor` / `obj_attack` ; soins Antipater /
  Wellington et héros de gouvernement 0x161 / 0x163 / 0x165 dans `process_healing` ; IA : branche héros de
  Unit::think_spellcaster @5f27a0 (leurres à l'arrêt, marche forcée / embuscade en mouvement) et Army::use_generals
  @6f4c30 (`army_add_unit` exporté). `ron-sim` affiche les leurres vivants. Tests cemicrowars : leurres du général
  0:62 = 8 unités, disparues avant f3000 (decoy_time 2500) ; STOP_SPELL à f50 annule le sort ; partie IA 3000 / 4000
  images déterministe ; caribbean inchangé (`4aa7f64d`). Non vérifié : un lancer de l'IA (dans cemicrowars ses
  généraux ne sont dans aucune armée), les valeurs d'aura contre le jeu original. Partie IA + leurres 3000 images :
  `ef128e6e` identique arm64 / x86_64 ; exe Windows compilé.
- 2026-12-03 : carte de commandes terminée et aviation. Patrouille QUEUE_LAST (`Group::action_patrol` : départ de
  `get_loc_to`, point ajouté aux patrouilles en cours). Événement 19 « retour d'ordre » (texte rouge + INVALID_ORDER) :
  0x83a4 territoire allié, 0x11f58 cible injoignable, 0x83b8 / 0x83cc / 0x83e0 missiles et carburant. Emballage
  (sorts 651-658, `cast_pack` / `cast_unpack`, remappage par type, temps turc / Napoléon, général 0x162 ×2,
  animations PACK / UNPACK) : déballage avant de tirer (fight, attaque au sol), au repos (do_guard 70 / 30,
  think_attack 21 / 7 / 3 en PACKER_AUTO), emballage avant de bouger (`work`) ; `is_packing*` réels. Aviation : voir
  la section (projectiles, AIR_ATTACK_GROUND, missiles, nucléaire `sim/nuke.*`, attempt_launch, ralliement, roulis /
  tangage, altitude au rendu). `ron-sim --spawn` crée aussi des bâtiments finis (type >= 414) et range un avion créé
  sur une base. Décompilés : `re/decomp/packers`, `re/decomp/nuke`, `re/decomp/airai`. Tests cemicrowars :
  artillerie 0:57 attaque au sol → UNPACK (anim 24, ~90 images) puis tirs ; déplacement → PACK (anim 23) puis marche.
  Aviation (cemicrowars + `--spawn` aérodrome 447 / silo 520) : bombardier lancé par ATTACK_GROUND sur la base →
  vol, bombes (anim 12, alertes d'attaque chez L1), retour quand le carburant est dépensé ; bombe nucléaire depuis le
  silo → vol jusqu'au point, explosion f192, onde de choc sur 1:53 puis les unités voisines (multiplicateur 256 → 116).
  Correctif : un missile (sans MAX_RANGE) explose seulement au-dessus du point. Partie IA 3000 images `--ai-every 8` :
  autovérification de déterminisme OK. Non testés : exe Windows / SDL, comparaison arm64 / x86_64, rendu du roulis.
- 2026-12-03 (suite) : aviation terminée. `sim/air.cpp` réécrit d'après `re/decomp/air`, `air2` (nouveau :
  Build::do_missile_launch, Group::action_scramble, Unit::do_patrol, Build::process, Unit::process, NukeOut::draw) et
  `airai` :
  - vol complet (`do_air_physics`, `bank_aircraft`, `pitch_aircraft`, `air_turn_speed`, `check_fuel` avec approche
    de piste, `land_plane`) ;
  - patrouille à points de passage, STRAFE en tête de file, rappel / changement de base = STRAFE sans cible ;
  - file de lancement `Object::do_launch` (FRAMES_BETWEEN_LAUNCHES = 15) et son IA (aérodromes / porte-avions toutes
    les 32 images, silos toutes les 128) ; `Build::do_missile_launch` (événement 20, messages et sons) ;
  - carburant / plein / soin dans `Unit::process` ; `attempt_launch` réel ; scramble des porte-avions en patrouille ;
    aile complète des porte-avions neufs ; ralliement complet ; `is_flying_low` dans les tirs anti-aériens ;
  - rendu nucléaire (événement 21 : anneaux, champignon, éclair, tremblement de caméra, sol brûlé).
  `ron-sim` : `--patrol` sur des avions ou une base envoie LAUNCH_PATROL ; les unités `--spawn` sont suivies ; le dump
  affiche z / roulis / tangage / carburant / RTB des avions. Tests cemicrowars :
  - aérodrome + 3 chasseurs, patrouille : décollages f20 / f35 / f50, montée, orbite inclinée (roulis ±55), retour à
    sec (f420), atterrissage, plein (−2 / image), redécollage, second retour f1270 → atterrissage f1520 ;
  - silo + bombe nucléaire : compte à rebours, vol, explosion sur 1:51 (f240) ;
  - déterminisme OK : 500 images et partie IA 3000 images.
  Non testés : rendu à l'écran (Mac / SDL), comparaison arm64 / x86_64.
- 2026-12-03 (interface) : vrais menus et options. `frontend.cpp` lit les pages de topmenu.xml (boutons non portés
  grisés avec une aide), `optionswin.cpp` (nouveau) porte OptionsWin (six volets, art d'optionswin.xml, réglages en
  prefs « opt.* » avec les valeurs par défaut de PlayerProfile::default_*), `keymap.cpp` (nouveau) les raccourcis
  personnalisables (table régénérée par `re/tools/keymap.mjs --cpp` : 328 entrées, masque de groupes). Langues :
  `available_languages`, UTF-16 des fichiers chinois, police CJK de secours (ui.cpp), choix RON_LANG > prefs > langue
  système. Résolutions : `Host::display_modes` / `set_fullscreen` (Mac + SDL), l'UI suit la résolution choisie.
  Menu de jeu de MainMenu::go, Options en jeu (F11), astuces (help.xml TIPS), `Verb::Resign` (leader_defeat 6).
  Captures FR vérifiées : menu principal, Solo, Options (Partie, Raccourcis, Graphiques, Joueur), menu de jeu,
  Options en jeu, astuces. ron-sim caribbean : auto-contrôle de déterminisme OK.
- 2026-12-03 (interface, suite) : options appliquées au lancement (`applyOptions` + `sendLeaderOptions` à la fin de
  `startInteractive` : volumes effets / musique, musique en jeu, départ en pause, vitesse de défilement × scroll_speed/6).
  Raccourcis : chat (82..85, boîte de saisie, `textInput` relayé par App::text), ping (86, loc 0xe9c0 en consigne,
  clic = `issue_ping`), Verb::Ping (50) / Verb::Chat (75, texte encodé dans le paquet LAN seulement pour ce verbe),
  GameEvent 40 / 41 (sons PING, INCOMING_CHAT / MY_OWN_CHAT, visibles des alliés / selon l'audience), rotation de
  formation (21 / 22), CYCLE_PATRIOT (325 / 326), QUEUE (166). Test : `RON_CHAT_TEST=texte ronmap ... --frames 30`
  (ligne « King Ferdinand V: ... », anneau de ping sur la minicarte). Décompilés : `re/decomp/hotkeys2`, `re/decomp/ping`.
  Remarque : les offsets loc se lisent avec StringTables (un regex naïf sur translated_strings.xml est décalé d'un).
  ron-sim caribbean : auto-contrôle OK ; build SDL OK.
- 2026-12-03 (diplomatie + raccourcis) : fenêtre diplo et négociation complétées (`drawDiploChat` : légende police 22,
  journal de chat, saisie, boutons d'envoi ; colonne chat_state ; montants sur les boutons exiger / tribut ; titres
  « Exiger » / « Tribut » / « Proposer : » / « Attaque mutuelle : » ; noms d'attaque tronqués). Chat personnalisé :
  audience 4 + masque (Command.mask, GameEvent.o). `confirmDeclare` : war_blocked, verrou 0xe740, say_no_war.
  Raccourcis : modificateurs de QUEUE et de rotation (GetKeyState). Options : libellés traduits. Captures FR
  vérifiées (diplo, négociation avec offre). ron-sim caribbean 600 images : digest inchangé `86b41ab5410d35b4`.
  .app reconstruit (package-mac.sh).
- 2026-12-03 (bibliothèque + messages) : `options_disabled` codes 2 à 4 : code mort dans l'exe (seul Build passe le
  test vslot 8, et son get_wallc renvoie le Build lui-même, donc l'état vslot 0x60 vaut toujours 0 ; vtables Unit
  @b417d0, Build @b42174, Wall @b42cf8 vérifiées). Techs au-delà de l'âge de fin : comme l'original (update_visibility
  ne cache que les boutons d'âge hors période ; les techs sont réparties par `techs_per_age` et `get_preq` retire leurs
  prérequis d'âge) ; capture ceaging1 `--end-tech 3` vérifiée. Messages (décompilés `re/decomp/messages2`) : événements
  22 (Build::activate : cité fondée, capitale déplacée, merveille finie / capturée / abandonnée), 23 (Build::train :
  « $UNITTYPE0(s) créé(s). »), 24 (Build::do_queue : limite de population / caravanes, une fois par partie), 25
  (recherche d'armes nucléaires des autres), et affichage des événements 5 / 6 (capitale perdue / reprise, mode
  élimination 1). Noms de cités : City::generate_name @735c90 porté (liste <CITIES> des fichiers de nation dans
  `Tribe::cities`, compteur partagé, LFSR 0x170 sur tribu + World.seed = `Game::world_seed`, « <nation> N » au-delà) ;
  les cités fondées en partie n'avaient pas de nom. Test ronmap ceaging1 (`--spawn-build` merveille 526, cités 414) :
  « Pyramides terminé(e) ! », « Cité de Cuenca fondée. », « Citoyen(s) créé(s). » (file de 25 citoyens, 700 images). ron-sim caribbean 600 images : A/B avec / sans ces changements
  identique (`a845769a2431ef42`, auto-contrôle OK). Non faits : bulles de texte, sons d'unité S_CREATED, do_notice,
  les ~50 autres sources (sorts d'espion, pause, abandon / déconnexion, victoire, guerre autorisée, attrition...).
- 2026-12-03 (garnisons) : `Object::eject_contents` @64cd20 porté avec ses paramètres (`object_eject_contents(kill,
  only_type, clear)`) : tout éjecter d'un bâtiment passe par l'éjection différée (`kEjecting`, une unité par image)
  hors éditeur ; filtre par type (citoyens, plus la milice si les ordres sont gardés) ; « retour au travail » = ordres
  gardés + repath, la milice lance le sort civil 659 (redevient citoyen) ; ordres effacés sinon ; occupant bloqué tué
  si `kill` ; ordre STRAFE en sortant d'un aérodrome. `Group::action_eject_all` @710b40 : bases aériennes ignorées,
  `back_to_work` = citoyens seulement avec leurs ordres, barges / transports vides détruits. La fin d'alerte de la
  ville passe par ce chemin (le TODO du sort civil retiré). Le placement à la sortie était déjà fidèle
  (`unit_come_out`). Test ceaging1 (`--alarm 0:2000@10 --alarm 0:2000@200`) : 5 citoyens à l'abri, tous ressortent
  à f200, 3 reprennent les fermes ; 0:4 / 0:5 partent marcher loin vers le nord-ouest (non expliqué). Déterminisme OK ;
  caribbean 600 images inchangé (`a845769a2431ef42`). Restent : branche capture (milice / autre ville), fin de transport.
- 2026-12-04 (héros) : chariots de ravitaillement (liste Supplies @73ab50.., attrition, soins, in_supply), héros de
  gouvernement (Sénat : apparition, conversion au changement de gouvernement, réapparition gov_hero_respawn × 15,
  ville assimilée ; FILTER_GOV_HERO 23), vitesse de siège 0x162, repli de l'infanterie moderne, bouton de sort grisé
  pendant le sort. Décompilés : `re/decomp/supplies`, `re/decomp/heroes5`. Tests : cemicrowars (find_supply trouve les
  chariots du joueur 1 pendant le combat) ; europe `--starting-resources 12 --build 0:0,1,2,3@438@71400,50400` :
  Despote formé à f1047 à l'achèvement du Sénat, devenu Monarque à f1967 (Monarchie finie), et avec
  `--disband 0:344@2000` mort à f2000 puis Monarque reformé à f2449. Déterminisme OK (europe 3000 images
  `cbcbc621b95fbbb2`) ; caribbean 600 images inchangé (`a845769a2431ef42`). Non testé : arm64 / x86_64.
- 2026-12-04 : espions : sorts ciblés (`spells.cpp` : spell_get_range, spell_is_valid_target @6763c0, do_cast ciblé,
  cast_bribe / counterintel / informer / sabotage, sniper ; `ron-sim --spell WHO:o@TWHO:TO[@FRAME]/TYPE`). Ciblage
  Mac + SDL (`apps/shared` : `_targetSpell`, commandSpellAt, curseurs 0x1f / 0x21 / 0x3b / 0xc / 4, bouton enfoncé
  pendant la visée). IA : think_spellcaster (humain : contre-espionnage auto des spéciaux ; ordinateur : espions
  camouflés contre-espionnage puis corruption à 5x la portée, spéciaux tireur d'élite puis contre-espionnage),
  use_spies / use_scouts, filtre 20 FILTER_SPELL_TARGET, `objects_find` (@65c6b0). Décompilés :
  `re/decomp/spies`, `re/decomp/spies2`. Tests cemicrowars : tireur d'élite sur le général 1:57 (kill crédité),
  corruption du général (passé à L0), contre-espionnage d'un espion ennemi à f187 (seulement avec un éclaireur
  détecteur à côté : l'espion n'est pas détecteur), agent double sur 1:57 à f445. Europe 6000 images : l'espion IA
  0:343 corrompt 4:41 (f1816) et 3:27 (f2328). Déterminisme : caribbean 600 inchangé (`a845769a2431ef42`), europe
  3000 sans options `ace123221c6f4500` (avant IA espions : `a710aaee2f390ec4`), auto-contrôles OK. Reste ouvert :
  un espion lancé sur une cible lointaine (base ennemie, ~12 000 unités) n'avance pas (chemin non trouvé ?).
- 2026-12-04 (sauvegardes) : format v2 (`savegame.*`, v1 toujours lu) : `fillScriptInput` enregistre chaque image où il
  change l'état d'interface lu par les scripts (sélection, commande armée, curseur, caméra, touches, rectangles,
  avertissements de l'image ; par différences d'octets), plus les réponses is_on_screen dans l'ordre ;
  `replayScriptInput` les rend au chargement. Test tut1 (sélection, zooms, regard, curseur ; sauvegarde f450) :
  empreinte de script `30a74e78` identique après chargement, `f1339769` sans les entrées (v1). Empreinte de script
  ajoutée à la ligne « state checksum » (ronmap --save / --load). Popups LAN : BasePop::exec décompilé
  (`re/decomp/popup`), réponse locale comme l'original (question ouverte 2 de script-spec close). Temps de
  chargement mesuré : europe 6 000 images en 5 s.
- 2026-12-04 (héros) : pillage (`sim/plunder.*`, décompilés `re/decomp/heroes6`), THECITIZEN (assimilation 4x),
  BuildData::attack, builtins plunder_* / *_plunder_scale, messages 26 / 27. Trace `RON_PLUNDER_TRACE=1`. Europe
  8 000 images : 18 pillages de bâtiments (métal) et 1 de général (+100 richesse). Déterminisme : caribbean 600
  inchangé (`a845769a2431ef42`), europe 3000 `d5c17fdb1ccf83ac` (avant : `ace123221c6f4500`, le pillage change la
  partie), auto-contrôles OK, arm64 = x86_64 (europe 3000). Espion lointain : non reproduit (cemicrowars, cible à 17 700 ; europe, cible à 14 000 :
  l'espion avance et suit sa cible). Assimilate et PILFER sans lanceur dans les règles livrées : non portés.
- 2026-12-04 (sauvegardes, instantané) : `engine/sim/snapshot.*` : parcours de tout l'état (`snap::Ar`) : types
  trivialement copiables en octets, conteneurs récursifs, `blob` = les octets d'une structure sauf ses membres non
  triviaux listés (un champ trivial ajouté plus tard est pris sans rien changer), pointeurs exclus et reconstruits
  (ptype, blocklist), `shared_ptr` partagés une fois puis par index (valeurs de script, nœuds XML), recherches de
  chemin découpées (`SavedSearch`, nœuds par index dans pathfinder.cpp), tables de règles réécrites par les scripts
  (own_rules), variables statiques et déclencheurs des scripts par fichier source. Non gardés : `Game::events`,
  `local_play`, `ScriptInput` (rempli par l'interface à chaque image), statistiques des scripts. Sauvegarde v3 :
  instantané zlib + `snapshot_layout` ; `MapRenderer::resumeFrom` l'applique (journaux d'entrées / popups / regards
  et commandes repris tels quels, `finishResume` commun), sinon rejoue ; `App::makeGame` relance la partie et rejoue
  si l'instantané ne se charge pas. `ron-sim --snap-at F` (instantané, partie neuve, chargement, re-sauvegarde
  comparée octet à octet, puis la suite dans la partie chargée ; `RON_SNAP_TRACE=1` liste les décalages) ;
  `ron-lan-sim` écrit et lit l'instantané (`RON_NO_SNAPSHOT=1` force le rejeu). Tests : re-sauvegarde identique et
  empreintes identiques à la partie continue sur europe 3000 (`d5c17fdb1ccf83ac`, instantané à f1 et f1500) et 8000
  (f5000), caribbean 600 (`a845769a2431ef42`), cemicrowars, cegeneral3, ceaging1, les 7 tutoriels ; ronmap
  `--save`/`--load` : europe f3000 → f6000 `1f969832` / script `010c56d3`, tut1 f450 → f1200 `bb2c245f` / `2ef7f304`,
  cemicrowars `2b8c9e04` (aussi sauvé en arm64, chargé en x86_64) ; LAN cemicrowars f600 → f1200 `1ef3529e` en sync
  par instantané, par rejeu et en mixte (hôte rejeu, client instantané). Chargement europe f3000 : 1,4 s app comprise.
  Instantané : 2 à 6 Mo, écrit en 1 à 3 ms. Exe Windows compilé.
- 2026-12-04 (garnisons, bâtiments détruits) : décompilés `re/decomp/garrison3` (Object::close, kill_contents,
  Build::swap_team, Unit::die_uber, is_special, in_a_building, is_peasant). Object::close : occupants d'un bâtiment
  éjectés (`eject_contents(1, -1, 0, 1)`), ceux d'un transport ou d'un porte-avions tués (`object_kill_contents` :
  come_out puis `unit_die_uber`) ; unité qui meurt dedans : `remove_from_inside`. Un bâtiment détruit continue
  d'éjecter un occupant par image après sa mort (`build_process_ejection` appelé par objects_process_all sur les
  bâtiments morts, l'emplacement reste tenu : +1 / -1 par image, comme Objects::process_all @65dce0). take_damage :
  éjection quand dégâts >= PV, et alerte IA de la ville (ordinateur, get_diff > 1, bâtiment de collecte ou ville, pas
  déjà en alerte : Group::action_alarm). Build::swap_team : silo vidé (kill_contents), autres occupants éjectés de
  l'ancien bâtiment. Branche capture d'eject_contents portée (citoyens : milice si la lignée est recherchée, sinon
  marche vers la cité amie la plus proche de la région) ; elle n'est atteinte que dans l'éditeur (tout appel avec
  kill éjecte tout le monde, ce qu'un bâtiment diffère). Compteurs « dans un bâtiment » (Leader +0xa28..+0xa34 :
  `garr_peasants / stable / special / barracks`) tenus par insert_inside / remove_from_inside, déduits des bonus
  lakota et américain (economy-spec 3). `ron-sim --garrison WHO:o@TWHO:TO@F` ; `RON_GARRISON_TRACE=1` (éjections,
  fermetures, occupants et compteurs toutes les 50 images). Tests : ceraiding1 `--disband 1:2031@500` : université
  détruite à f757 avec 5 érudits, sortis un par image f758..f762 ; instantané pris à f759 (en pleine éjection) :
  suite identique ; ceaging1 alerte : 5 citoyens comptés puis 0. Empreintes inchangées : caribbean 600
  (`a845769a2431ef42`), europe 3000 (`d5c17fdb1ccf83ac`) et 8000 (`bc70f953c36f6432`), cemicrowars 1500
  (`b94b217309ebc0dd`).
- 2026-12-04 (garnisons, do_garrison) : `Unit::find_garrison_build` @605040 décompilé (`re/decomp/garrison3`) et
  porté. do_garrison : une ville n'accepte que si elle est assimilée (race == propriétaire, sinon ligne 0x12048) et
  au-dessus d'un dixième de ses PV (0x1205c) ; bâtiment plein avec un ordre « chercher » (+0x14, alarme) : ordre
  reporté en tête vers le bâtiment de la ville le plus proche qui a de la place (find_garrison_build), sinon ligne
  0x12070 ; territoire hostile : ligne 0x12084 (événements 19). La fin de transport d'eject_contents était déjà portée
  dans `transport_unload` (TODO de garrison.cpp périmé) ; son test `get_army < 0` est fait (une unité de l'IA hors
  armée reprend le groupe de sa barge) : europe 3000 passe à `191a8959aff05ec7` (la même partie sans ce test redonne
  `d5c17fdb1ccf83ac`), instantané à f1500 identique. Inchangés : caribbean 600, cemicrowars 1500 ; ceraiding1 1500
  `6d6b6e002095b992`.
- 2026-12-04 (alarme) : Group::action_alarm @70ec30 relu : la collecte ne parcourt que les cases du cercle qui
  appartiennent à la ville (`find_city_at`), y prend les citoyens sur la carte dans le rayon et, pour un bâtiment de
  collecte (BuildType vslot 0x90), tous ses collecteurs citoyens (liste gather_down, sans test de distance) ; type
  citoyen par tribe_can_type / get_graft. Fin d'alerte : les milices dans les bâtiments de la ville redeviennent
  citoyens tout de suite (`SpellType::cast_civilian` @6704a0, décompilé dans `re/decomp/garrison3` et porté : type
  d'origine `rare` ou citoyen de la tribu, current_upgrade, rapport de dégâts gardé, formation 9) puis sortent. Le
  sort civil (659) n'était lancé par personne : il est branché dans do_cast (retour au travail des milices
  d'eject_contents). Sons S_SOUND_ALARM / S_ALL_CLEAR : événement 28 (une fois par commande), joués par le front end
  pour le joueur local. Tests : ceaging1 (milice 0:6 créée, mise en garnison, alerte f10 puis fin f200 : redevenue
  citoyen et repartie) ; empreintes inchangées : caribbean 600, europe 3000 (`191a8959aff05ec7`), cemicrowars 1500,
  ceraiding1 1500.
- 2026-12-04 — Déballage des marchands. Décompilés dans `re/decomp/merchant` : `Unit::unpack_merchant` @6038e0,
  `Unit::find_merchant_spot` @603ab0, `UnitData::good_merchant_spot` @6068a0, `UnitData::calc_gather` @609180.
  - `unit_collect` prend une position facultative, le (x, y) de calc_gather ; le test d'encombrement compte aussi les
    unités emballées en train de se déballer (p8 + `unit_is_unpacking`).
  - Bon emplacement : les 2x2 tuiles dont (tx, ty) est le coin bas-droit sont libres (pas de 0x4000, pas d'eau, pas de
    0x80) et un marchand y collecterait.
  - `find_merchant_spot` cherche dans le cercle r le premier emplacement valide (invalid_loc) et sans collision.
  - `unpack_merchant` ajoute UNPACK (0x28c, QUEUE_NEW) avec un MOVE_TO vers le coin en tête de file.
  - Dans `spell_cast`, pour un marchand : au déballage, plus rien si l'emplacement n'est plus bon, sinon recalage sur le
    coin et blocage des 4 tuiles ; au remballage, déblocage. Dans les deux cas, kRecompute sur le leader.
  - Trace : `RON_MERCHANT_TRACE=1`.
  - Tests sur ceraiding1 :
    - les 15 marchands IA se déballent entre f84 et f121 près de leur position ;
    - 1:109 déplacé à f300 se remballe à f379 ;
    - l'instantané à f400 se resauvegarde à l'identique.
  - Empreintes :
    - ceraiding1 1500 → `b27a64de2dbb7436` (était `6d6b6e002095b992`, changement attendu : marchands déballés) ;
    - inchangées : caribbean 600, cemicrowars 1500, europe 3000 (`191a8959aff05ec7`).
- 2026-12-04 — think_fish (@5f4c60, décompilé dans `re/decomp/merchant`) : un bateau de pêche déjà sur la meilleure case,
  de type emballable (unit_flags2 & 4) et emballé, lance UNPACK (0x28c, QUEUE_FIRST) et rend 1. Trace FISH sous
  `RON_MERCHANT_TRACE`. Jamais déclenché sur europe 8000 ni caribbean 6000 : aucun bateau de pêche des règles livrées
  n'est emballable (le drapeau 4 est celui de l'artillerie). Empreintes inchangées : caribbean 600, cemicrowars 1500,
  ceraiding1 1500 (`b27a64de2dbb7436`), europe 3000.
- 2026-12-04 — Avertissement de ressources : `LeaderOut::warn_resources` @6d3650 porté en entier dans
  `MapRenderer::warnResources` (apps/shared/game.cpp). Décompilés dans `re/decomp/merchant` et `re/decomp/warnres` ;
  le vslot 0x88 du type est `TypeData::get_limiting_resource` @667730.
  - Ressource limitante (la seule qui manque, -1 s'il en manque plusieurs) :
    - plusieurs : « Not enough resources. You need: n Bien, n Bien » (loc 0xb07c / 0xb090 / 0xb0a4 ; 0xb0b8 sans
      type) et son NOFF_NOFF_RESOURCES ;
    - une seule : « Not enough Bien. You need n. » (0xb0cc / 0xb0e0), puis « Research Commerce » (0xb108) si le
      revenu est plafonné (over_cap 1, hors savoir), puis un conseil par bien (0xb11c–0xb234), puis le son NOFF_NOFF_*
      du bien.
  - Les conseils comparent les unités du joueur (collecteurs aux fermes / camps / mines / pétrole, caravanes en route
    commerciale ou non, érudits dans une université) aux places de collecte des bâtiments actifs des villes.
  - Le message s'affiche en ligne de retour (set_feedback) ; en mode sans fenêtre, il est imprimé.
  - Correctif chaînes : parse_xml rognait tout texte, donc les chaînes traduites perdaient leurs espaces (« , »,
    « » seul). Le texte brut est maintenant gardé dans `#raw` et utilisé pour la table traduite seulement (la table
    interne reste rognée).
  - Test : ronmap ceaging1 `--stock 10 --option 0:0:T@10` (Pyramides, camp de bûcherons, université, bibliothèque) :
    messages et sons attendus, espaces corrects.
  - Empreintes inchangées : caribbean 600, ceraiding1 1500.
- 2026-12-05 — Interface, messages MessageWin hors scripts (gros morceau de « Reste à faire » 1).
  - Socle : `GameEvent` gagne `duration` (durée d'add_message) et `style` (0 ligne, 1 ligne de retour, 2 bulle seule,
    3 ligne + bulle) ; événement 29 = toute ligne MessageWin, posé par `sim::game_message(g, who, str, couleur, son, x, y,
    p1, p2, p3)` (who -1 = tous ; couleurs `kMsgWhite / Red / Yellow / Feedback / Neon / Text`). Le front
    (`MapRenderer::gameMessage`, apps/shared/game.cpp) remplit les $JETONS par offset, choisit la couleur (néon du joueur,
    texte), montre bulle / retour / ligne, joue le son et le ping. L'événement 19 (retour d'ordre) passe par le même
    chemin. `ScriptView::set_feedback` prend une couleur, `add_bubble` ajouté. `ron-sim` imprime FEEDBACK et MESSAGE.
  - Sources portées (simulation) : do_trade 0x11f80/94/a8 ; do_repair 0x11f6c ; Wall::do_construct bloqué 0x123a4,
    bâtiment fini 0x123b8 ; Wall::process 0x123cc ; group_action_build 0x832c (raison say_blocked) / 0x8340 / 0x8354 /
    0x8368 ; action_disband 0x8534 ; attrition 0x12110..0x12174 (+ say_no_war la première fois, minuterie de 900
    images `attrition_warn_frame`) ; reveal_fog ressource rare 0x123e0 ; marchand sans place 0x11f30 ; éclaireur
    inactif 0x11f44 (masqué s'il est sélectionné) ; city_gather 0x8444 / 0x8494 ; Build::start merveille 0x780 ;
    **Build::do_bonus** (0x794, prime de ferme / camp / mine / université / puits / marché, bonus allemand) — change
    la simulation ; récupération 0xd124 ; échange de bâtiments de ville 0x15f4 ; bibliothèque 0x910 ; file
    0x924 / 0x938 / 0x94c / bulles 0xa3c / 0xa64 ; unqueue 0x988 ; buildmask 0x8624 / 0x8638 ; déjà en recherche
    0x8264 ; point de ralliement 0x855c / 0x8570 / 0x8584 ; victoire (merveilles 0x68d8 / 0x6914, territoire 0x693c /
    0x6964, limite de temps 0x698c / 0x69a0 / 0x69b4) ; garnison 0x84e4 / 0x84f8 ; attaque 0x837c / 0x8390 ; guerre
    autorisée 0x5f50 ; limite de population 0xc878 (`Leaders::end_process_all`, `pop_cap_frame`) ; plafond de revenu
    0xb720 ; déclaration 0xb518 ; réponse de l'IA 0xc60c ; sorts 0x85d4 / 0x85e8 / warn_resources ; vol 0x864c /
    0x8674 ; abandon d'un joueur 0xf104 (S_YOU_RESIGN pour lui) ; vitesse 0x11abc + nom.
  - `GroupOut::validate_disband` @70a4a0 complet dans `group_action_disband` (0x8098, 0x80ac, 0x80fc, 0x80c0,
    0x80d4, 0x80e8 ; `CityData::is_disbanding` @7380a0 / `num_city_buildings` @737ae0 décompilés dans
    `re/decomp/messages5`). Reste le test is_castable(DISBAND).
  - `GroupOut::validate_spell` @7095e0, prélude corruption / agent double dans `group_action_spell` (0x8110..0x81b0) ;
    le front laisse passer ces deux sorts pour que la simulation explique le refus.
  - **Correctif** : 0x83a4 (« bombarder un territoire allié », seul Group::action_attack_ground) était utilisé à tort
    pour say_no_war. Pseudo-offsets `kMsgSayNoWar` (-3, Game::say_no_war @592b00 : 0x5f00 / 0x5f14 / 0x5f28 + âge
    543 + rush_rules) et `kMsgTellNoWar` (-4, Console::tell_no_war @7cb6e0 : say_no_war ou 0x35ac / 0x35c0 avec le
    raccourci Diplomatie) résolus par le front (`MapRenderer::sayNoWar`) ; corrigés dans ai_diplo, attrition, air
    (missile) et la fenêtre diplo.
  - Validations côté console (front, lecture seule) : `orderFeedback` (RED + S_INVALID_ORDER) ;
    `GroupData::test_garrison` @70b320 dans `commandGarrisonAt` (0x805c / 0x8070 / 0x8084) ; **clic droit de collecte**
    (`commandGatherAt`, GroupOut::issue_gather @70aa20 : citoyens / érudits sur un bâtiment de collecte fini, Maj =
    QUEUE_LAST, « Building is FULL. » 0x8084) — le clic droit n'envoyait aucun GATHER avant ; clic droit sur un
    neutre : ping rouge + tell_no_war, pas d'ordre ; `GroupOut::issue_queue_up` @708c90 (`validateQueueUp` :
    impayable = warn_resources sans ordre, sinon S_QUEUE_BUILDING, ou 0x8278 / 0x828c / 0x82a0 / 0x82b4 / 0x82f0 /
    0x8304 / 0x8318). `--option 47:TYPE@F` / `48:TYPE@F` de ronmap forment / recherchent aux bâtiments sélectionnés.
  - **Clic droit des caravanes** sur une ville (`commandTradeAt`) : TRADE vers le meilleur partenaire (avant : aucun
    ordre TRADE depuis l'interface), S_TRADE_ACK et ping vert ; Console::verify_trade @7c4fa0 : nation ni nous, ni
    l'équipe, ni en paix mutuelle 0x355c, autre nation sans FOREIGN_TRADE (684) 0x3570 + la tech, S_INVALID_TRADE.
    Restent « routes pleines » (filtre 0x11 non porté, 0x3598) et la forme à deux villes (0x3584).
  - Options::do_spell : invite de ciblage en instructions (0xe7f4 corruption, 0xe830 pillage, 0xe808 leurre, 0xe81c
    informateur, 0xe844 sabotage, 0xe858 parachutage, sinon 0xe86c), effacée au clic, au clic droit et par CANCEL.
  - Panneau de sélection réduit : `IFaceSelected` décompilé dans `re/decomp/streamlined2` (on_redraw, update_queue,
    draw_progress, setup_progress_bar_and_button, update_visibility) : réduit, le panneau prend `main_streamlined`
    (626×158) et ne dessine que la barre de progression (`progress_bar_streamlined`, texte
    `progress_bar_text_streamlined`) et la file (`queue_streamlined` 0 puis 1..10 en ligne à y 130, pas 33) ; cadre,
    nom, statistiques, PV et texte sont réservés au mode ouvert. Porté dans `Hud::draw_selected` / `queue_index_at`
    (la fenêtre droite réduite va du bord du volet gauche à la minicarte, IFaceMainBase::update_visibility ; les
    boutons qui dépassent sont rognés). Vérifié : caribbean, université 0:2003, `--key alt+i@2`, 1024×768 : « Savant
    5% », barre, bouton de file infinie et file en bas ; mode ouvert inchangé.
  - **Arcs de ping** (re/decomp/ping : PingSplineGenerator::add_coord / issue_spline / add_arrow / draw_all / init,
    Options::picked_spot) : en mode ping, presser puis glisser enregistre le chemin (points du sol bornés à la carte,
    ignorés à moins de 2 cases du précédent, un sur deux retiré au-delà de 32) ; au relâché, moins de 3 points = PING
    au point, sinon le verbe **SPLINE 76** (`CommandManager::issue_spline`, points en paires i32 dans `text`, transporté
    en LAN et dans les sauvegardes comme le chat ; présentation seule) → événement 42 pour le pingueur et ses alliés
    (état de chat 2 ignoré). `ScriptView::add_ping_arc` : Catmull-Rom, bande SPLINEARROW large de 50 unités monde,
    pointe sur les 150 dernières, couleur néon du joueur, 180 ticks graphiques (fondu sur le dernier quart), add_event
    au bout (cercle d'annonce + minicarte), S_PING ; aperçu pendant le glisser ; Échap / clic droit annulent.
    Test : `RON_PING_TEST=1` (presser, 12 glissés, relâcher par les vrais gestionnaires) : caribbean « ping path by 0,
    10 point(s) », arc rouge avec pointe vérifié sur la capture. Non porté : flood du chat (0xef24) et gestes souris.
  - Vérifié sans fenêtre (europe, ville 0:2000, `--option 47:50@F`) : S_QUEUE_BUILDING à chaque ordre puis le refus
    de population de la simulation ; unité 400 « Cette option n'est pas encore disponible. », âge 544 en ville
    « Option incorrecte. ». (Sous zsh, une liste d'options dans une variable se passe en `${=a}`.)
  - Empreintes : europe 3000 `1a9c8acf81b813c9`, ceraiding1 1500 `a5045fbee87280fa` (changées par do_bonus seul,
    vérifié en A/B) ; caribbean 600 `a845769a2431ef42` et cemicrowars 1500 `b94b217309ebc0dd` inchangées. Inchangées
    après validate_disband / validate_spell / say_no_war.
  - Vérifié sans fenêtre : « Ferme : +20 Nourriture » + bulle, « Ferme terminé(e). », plafond commercial, merveille
    commencée, « Fin de la partie dans DIX minutes ! ».
  - Restent : messages réseau (déconnexion 0xf0f0, flood 0xb298, migration d'hôte 0xd0ac, chat observateur), garnison
    d'avions 0x12034, embargo nucléaire, carburant en vol 0x83e0, air_patrol / launch_* , board_ship, paradrop,
    `do_notice`, Console::verify_trade, Options::do_spell / picked_spot, conseils d'`execute_at_cursor`, Cannon Time ;
    `attrition_warn_frame` / `pop_cap_frame` hors instantané (présentation seule).

### 2026-12-06 — Panneau de statistiques (StatWin, onglet 0)

- Décompilé dans `re/decomp/statwin` (34 fonctions StatWin) ; types dans `re/analysis/types_statwin.txt`
  (`re/jobs/types_statwin.txt`, DumpTypesPath : StatWinEntry 0x2c, StatWinEntry2 0xc8 = who, color, name, age, age2,
  territory, score, team_score, econ_score, econ_team_score, wonder, flags).
- `MapRenderer::fillStatLines` (StatWin::setup_normal_entries @7ecc40) : une ligne par chef valide, triée par score
  décroissant (la clé d'origine est équipe + score d'équipe × 8 ; pas de score d'équipe ici). Nom (« Computer » 0x10be4
  pour un ordinateur caché non rencontré), âge par say_age (+ « - » et l'âge suivant pendant sa recherche, seulement si
  la partie couvre plusieurs âges), territoire (victoire 0 / 1 / 7 : territoire d'équipe × 100 / taille des terres du
  monde, « 0% » sans terres), merveilles (victoire 0 / 1 / 6 : get_wonder_net, « N #ICON46 »), score. Drapeaux :
  vaincu (0x40) et colonne des relations quand team_style vaut 0 / 7 / 8 / 11 (« * » soi, « A » allié, « P » paix,
  « W » guerre, couleur texte du chef).
- `Hud::draw_stats` (StatWin::draw_normal_stats @7ebd20, init @7f0730) : fenêtre au bord droit de l'écran, posée sur la
  minicarte ; lignes de bas en haut, écrites de droite à gauche en `data_size` (vaincu : `data_defeat_size` et trait
  rouge) : relations, score, territoire, âge2, âge (colonnes à la largeur du plus long texte, calc_column_widths, 5 px
  d'écart), pointeur (pointer_tex 0 blanc sous pointer_tex 1 couleur d'unité), puis le nom en markup avec l'icône de
  merveille ; dégradé `gradient` (TEX_STATWIN_GRADIENT) en néon seulement sans colonne de relations.
- Non portés : score / économie d'équipe (sémaphore bit 7), valeur économique de la victoire 8 (le score à la place),
  masquage des scores en réseau, clignotement du pointeur, escargot de latence (check_wait_level), clics (Spot),
  onglets 1-8 (`setup_entries`).
- Vérifié : europe, `--key k111@3` (F12), 1600×1000 : sept lignes au-dessus de la minicarte (Khrouchtchev 25333 en
  tête, « (6 » + icône merveille, « Âge industriel 45% », lettres P / A / * colorées). Préférences de l'utilisateur
  sauvegardées puis restaurées autour du test. Aucun fichier de simulation touché (empreintes inchangées par
  construction).
- Onglets 7 et 8 (StatWin::setup_entries @7ed7b0, rendu StatWin::on_redraw @7f0e70) : `MapRenderer::fillStatEntries`
  → `hud::StatEntry` (StatWinEntry : texte, who, flags, extra) ; `Hud::draw_stat_entries` écrit les lignes de bas en
  haut, alignées à droite (bord - 3), lignes vides sautées, lettres de relation (chefs 0..7 depuis la droite,
  write_right_l, sans centrage) puis le texte ; l'onglet 7 met le pointeur à gauche de la ligne d'un chef.
  - 8 MERVEILLES : le spectateur d'abord, puis les autres ; un chef apparaît s'il a une valeur de merveilles
    (get_wonder_value) ou un chantier visible : « $LEADERNAME0: $NUMBER0 », chaque merveille tenue (types 526..542,
    « $WONDERNAME0 ($NUMBER0) », valeur wonder_val) et chaque chantier (« ($NUMBER0%) », job_counter × 100 /
    constr_time ; ceux des autres seulement s'ils ont été vus).
  - 7 ÉTAT DIPLOMATIQUE : chaque autre chef valide : nom, « (nation) » une fois rencontré, « : » Allié / Paix /
    Guerre (de ce chef envers le spectateur), lettres de relation selon team_style.
  - Onglets 1-6 : titre seul (MILITAIRE, ÉCONOMIE, MARCHÉ, VILLES, AMÉLIORATIONS, GROUPES). Ils demandent des
    fonctions absentes (groupes de raccourcis, type_avail / type_eligible / current_upgrade, routes commerciales,
    places de collecte libres) ; l'onglet 6 aurait l'icône first_group_icon décalée de (h + 1) × n.
  - Vérifié (europe, F12 ×8 puis ×9) : « ÉTAT DIPLOMATIQUE » avec six chefs, nations, « Paix » et lettres colorées ;
    « MERVEILLES » : Khrouchtchev 6 (Kremlin (6), Jardins suspendus (0%)), De Gaulle 9 (Versailles, Tour Eiffel),
    Karamanlis 1 (Colosse), Segni 2 (Colisée). Préférences restaurées après chaque test.

### 2026-12-10 — Panneau de statistiques : onglets 1 à 6

- Commit des travaux du 05 et du 06 (`92af5ef`, sans les changements de droits du dépôt copié).
- `MapRenderer::fillStatEconomy` (StatWin::setup_entries @7ed7b0, onglets 1-5, lignes du spectateur) :
  - 1 MILITAIRE : « type : n » par type d'unité vivant (num_units, 50..401) hors ouvriers, caravanes, marchands et
    pêcheurs ; bâtiments militaires (amélioration courante de caserne, écurie, atelier de siège, port, base aérienne,
    silo, tour, forteresse ; num_buildings + chaîne `to`), « Cités : » city_num, postes de guet.
  - 2 ÉCONOMIE : un passage sur les unités (caravanes en route / inactives, marchands emballés = « Marchands
    inactifs » sinon « Ressources rares », vérifié dans le désassemblage @7eeedf, pêcheurs inactifs, ouvriers selon
    leur action ou leur contenant), puis routes (« (Max : » limite), fermiers / bûcherons / savants / mineurs /
    foreurs contre gather_slots (+0x8a4), bâtisseurs, réparateurs, garnison, savants et citoyens inactifs (toujours).
    Fidélités volontaires : « Pêcheurs : » compte les inactifs (l'original écrase « Pêcheurs inactifs : ») ; la
    ligne des foreurs teste `n || places < 0` (sic).
  - 3 MARCHÉ : raison du refus sans can_buy_sell ($TECHNAME0 = preq[0] de BUY_SELL), sinon « Achat / Vente » de chaque
    bien de base disponible hors richesse et savoir, puis « n Marché ».
  - 4 CITÉS : villes, bourgs (+ type 531), métropoles, sénats, « Points Merveilles : » (équipe), universités,
    bibliothèques et marchés (même à 0), temples, greniers, scieries, fonderies, raffineries.
  - 5 AMÉLIORATIONS DISPO. : 16 bâtiments ; techs (âges..techs, where = bâtiment, ouvertes, éligibles, pas en file)
    et améliorations d'unités (type_avail 2) : « amélioration courante (n) ».
- `MapRenderer::fillStatGroups` (onglet 6) : groupes 1..9 puis 0 (les groupes 10..17 « F » de l'original n'existent
  pas ici) : « Vide » / « Caméra » (icônes 0x11 / 0x12), nom du type pour un objet seul (« Unité » / « Bâtiment » s'il
  est mort), « Unités » / « Bâtiments » (icône 0x13), drapeau 4 et rangée d'icône dans `extra`. `Hud::draw_stat_entries`
  dessine first_group_icon (TEX_ALERTS 491,1 20×20, rangée × 21 px) au bord droit. Les rangées 17 et plus sont
  transparentes dans iface_alerts.tga : vides, caméras et bâtiments n'ont pas d'icône dans l'original non plus.
- Non porté : HotKeyGroupOut::update_name @7152f0 (nom de composition et icônes 0..0x10 d'un groupe d'unités : ici
  « Unités » et l'icône 0), clics sur les lignes (add_spot). Ghidra n'est plus installé sur ce Mac (ni `re/map`) :
  lu au désassembleur (`objdump`) seulement ; job prêt `re/jobs/types_groupdata.txt`.
- Vérifié (europe, F12 ×2..×7, `--select 1:0,1,2,3,4,5@40 --key ctrl+k18@50`…) : MILITAIRE (Destroyer 5, Caserne 2,
  Cités 3…), ÉCONOMIE (Routes 0 (Max 6), Bûcherons 6 (Places 4), Savants 0 (Postes 21)…), MARCHÉ (quatre biens, 2
  Marché), CITÉS (Points Merveilles 12…), AMÉLIORATIONS (Bibliothèque (5)…), GROUPES (Unités (1) + icône, Citoyen (2),
  Métropole (3), Vide). Préférences de test supprimées après chaque lancement. Aucun fichier de simulation touché.
- Suite : Ghidra 12.2 réinstallé (`brew install ghidra`, avec openjdk@25 ; `ghidra-run.sh` essaie maintenant openjdk@21
  puis @25). Décompilés dans `re/decomp/hotkeys3` : HotKeyGroupOut::update_name, GroupData::find_leader /
  get_num_const, ObjectData::can_carry ; types `re/analysis/types_groupdata.txt` (GroupData 0x9cc, HotKeyGroupOut
  +0x9e0 name, +0x9f4 statwin_icon).
- `MapRenderer::groupName` (update_name) : bâtiments = nom de la ville commune + « Bâtiments » (types mêlés) ou le nom
  du type (rien de plus pour un village d'une seule ville) ; unités = chaque capitaine vivant (un transport terrestre
  hors porte-avions 0x15f compte comme sa première unité transportée) ajoute à sa catégorie Type.cat (0..8) et à des
  sous-compteurs (sol : masque 0x10, types 0x109 / 0x117 / 0x116 ignorés, masque 0x1000 mêlée / distance, 0x200000
  ignoré, type 100, mêlée / distance ; héros et spéciaux ; mer : transports, non combattants, navires d'âge < 5 /
  >= 5 via get_age @661ac0 ; air rien). Nom = ordinal du groupe (« 1st ».. « 9th », « 10th » pour le groupe 0) +
  catégorie principale (Infanterie, Cavalerie, Blindés, Artillerie, Soutien, Flotte, Aviation), ou « Armée » /
  « Corps expéditionnaire » (une flotte dans le groupe) quand la deuxième catégorie fait au moins la moitié de la
  première ; icônes 0..0x10 selon les sous-compteurs. `fillStatGroups` compte les objets vivants (get_num_const) et
  prend ce nom quand il n'est pas vide (sinon l'ancien repli « Unité » / « Unités »…).
- Écart : les groupes du portage n'ont pas de propriétaire (update_name ne nomme que ceux du spectateur dans
  l'original).
- Vérifié (europe, onglet 6) : « 1er/re Renfort (1) » + marteau (citoyens, catégorie Soutien), « London (3) »
  (métropole seule), « 1er/re Flotte (1) » + navire. Aucun fichier de simulation touché.

### 2026-12-10 — Simulation : bonus de leader

- Nouveau `engine/sim/unit_stats.cpp`, porté des décompilés (`re/decomp/leader`) : `Object::update_hits` @647010 (PV
  de la lignée milice des citoyens) + `Unit::update_hits` @60e930 (marines américains, Cuivre, Bananes, Iroquois,
  Hollandais, espions `spy_upgrade_hp`, héros, Nubiens, chariots) ; `Unit::update_armor` @6054c0 (Bétail) ;
  `ObjectData::attack` @6469f0 (tech CARAVAN_ATTACK_BONUS, Hollandais) et `ObjectData::armor` @647db0 ;
  `WallData::armor` @63fa60 (Sénateur, armure divisée par 2 tant que le bâtiment n'est pas actif) ;
  `UnitData::max_range` @60fe90 (Turcs, Liberté, Eiffel, PDG, Ptolémée, Napoléon, Rhum, Obsidienne) ;
  `BuildTypeData::get_building_range` @639990, `BuildData::max_range` @62e470, `get_temple_range` @6db4a0
  (Colisée, Britanniques, Romains, FORTRANGE2..4, lignée milice pour les tours, temple, Tikal, général dedans).
- `Unit::update_speed` complété (niveau militaire × transports / barges de marines, Baleines, Bantous, Français,
  Versailles, Aluminium, espions, héros, chariots, Aztèques). Toutes les remises à zéro de `myhits` / `myarmor`
  (init, set_type, calc_unit_stats, leurres, barge) passent par les vraies fonctions.
- `get_damage` : situation remplie pour Wellington, Japonais, cosaques russes, cibles du mode assassin
  (team_style 2) ; attrition `assassin_attrition` portée (message 0x12188).
- `Build::activate` (`re/decomp/wonders`) : techs gratuites des Jardins suspendus (avec retrait de la file),
  Colisée, Liberté, Fort rouge, Tikal ; pause de l'horloge de capitale par la Cité interdite (0x834) ; espion du
  Kremlin seulement sans espion marqué. `construct_time` : Jardins suspendus dans la même ville, LE PRÉSIDENT proche.
- Flèches de garnison mayas (`get_base_garrison_arrows` @62e340). `Unit::init` : postures par type de posture
  (options du leader), bits iroquois (0x80, MOVE_IN_FOREST des éclaireurs), MARINES, unité 0x143 (ATTACK_CIVIES,
  RAID pour l'IA), drapeau RECOMPUTE des Lakotas / Américains ; couverture iroquoise sur case d'arbre
  (`set_new_location` @5f8d20). `current_upgrade` et `is_caravan` réels dans les formations / groupes.
- Sorts : substitution tribale / greffe des lanceurs, test de territoire du ravitaillement, « Aux armes » (0x294),
  Immortels, crevaison, parachutage, projet de recherche ; sorts lancés par un bâtiment (`build_spell_cast` :
  Raser = DEPOPULATE d'une petite ville, déplacer la capitale, radar, dissolution). Dans les règles livrées, seuls
  « Aux armes » et Raser ont un lanceur.
- `ron-sim --stats` : PV / armure / attaque / portée / vitesse / LOS par joueur et type en fin de partie ; `--list`
  affiche aussi PV, armure, attaque et portée.
- Vérifié : citoyens à 65 PV (Minuteman), espion 15, « Aux armes » sur europe → 2 Minutemen ; europe, cegeneral3,
  tut1 3000 images avec IA : auto-contrôle OK, arm64 = x86_64 ; instantané à f1000 re-sauvegardé identique.

### 2026-12-10 — Animaux gaïa et menu principal
- Nouveau `engine/sim/animals.cpp` (`re/decomp/herd`, `re/decomp/flock`, `re/decomp/gaia`) : un troupeau par ressource
  troupeau au chargement (poisson 3, baleine 1, chevaux / moutons / bisons / ours / paons 4, joueur 8), créé après
  `compute_all_territory` comme Setup::build_game ; Herds::process toutes les 64 images ; Animal::process remplace
  Unit::process pour les types 402..413 (pas de minuteries ni d'attrition) ; Animal::work marque la ressource vue
  (test du leader de l'animal à chaque passe, comme l'original) ; Animal::do_idle (30 % en fin d'animation : pâture de
  1 à 4 ucoords ou retour au tiers du chemin vers la destination du troupeau) ; think_farm_animal (près du premier
  fermier du parc, toutes les 128 images) ; think_bird appelé par do_air_patrol (le point de patrouille erre dans la
  région, saut aléatoire vers une autre case de la région) ; oiseaux avec leur ordre de patrouille ; `add_flock`
  (limite de 225 images par leader, Leader +0x7b8 = `flock_frame`) branché dans take_damage et do_group_move ;
  AnimalData::is_seen dans `object_is_seen`. Les joueurs 8 et 9 sont VALID | ACTIVE | HUMAN, tribu 0 (l'original le
  fait dans Game::init_rules_and_teams, `OR [leader],7`). Troupeaux dans l'instantané et l'empreinte de ron-sim ;
  `--stats` liste aussi les joueurs 8 et 9 et le nombre de troupeaux.
- Vérifié : skirmish 38 troupeaux (4 bisons, 4 ours, 90 poissons…), europe 76, caribbean 38 ; les animaux pâturent
  (ordres MOVE_TO suivis) ; europe, skirmish, cegeneral3, tut1 3000 images avec IA : arm64 = x86_64 ; instantané
  skirmish à f1000 re-sauvegardé identique, auto-contrôle OK. (Champs +0x44 / +0x48 de think_bird faits
  plus tard le même jour.)
- Menu (`apps/shared/frontend.cpp`) : pages TopMenu telles que topmenu.xml (plus de bouton LAN ajouté, plus de « Mods »,
  plus de grisé), logo EE du jeu par défaut, message pour les fonctions absentes, Navigateur de parties → salon LAN,
  Bataille rapide → configuration directe ; cartes Custom ajoutées à « Charger un scénario ». La barre « Dossier du
  jeu » est conservée (demande de l'utilisateur). Reste : l'écran de configuration lui-même n'est pas encore la mise
  en page de setupwin.xml (SetupWin décompilé dans `re/decomp/setupwin`).
- 2026-12-10 : simplifications soldées.
  - Prélude `ScenarioData::ignore_orders` (`group_drop_ignoring`, `object_ignores_orders`) dans toutes les actions de
    groupe (halt, move_near, attaque, collecte, construction, garde / suivi / attaque au sol, patrouille, sorts,
    garnison, transport, file, aviation dont scramble, armées IA) ; `action_begin` (`disband = 0`) ajouté où il
    manquait ; `Object::close` retire l'objet de la liste ; carte de commandes vide pour ces objets.
  - `Group::finish_insert` réémet aussi BUILD_AT / REPAIR (swarm_around), GATHER, CAST_SPELL, TRADE_ROUTE, GARRISON.
  - Garnisons : `Group::action_garrison` @700490 fidèle (insertion QUEUE_FIRST, may_use / assimilés, aérodrome à
    limite 0, domaine 2 seulement avec 0x20, find_garrison_build, ouvriers en QUEUE_FIRST, emballeurs en cours) ;
    `add_garrison_order` QUEUE_NEW / explicite ; hélicoptère vers un aérodrome (can_carry_plane sinon 0x12034,
    ordre de mitraillage) dans `do_garrison` ; `Unit::action_come_out` (ordres vidés, érudit quittant son
    université : recalcul + rotation cur_time / cur_anim) ; `unit_come_out` : fin d'alarme de ville vide, test de
    ralliement intermédiaire (collecte / garnison), ordre de garnison au point final ; `build_train` : érudits,
    collecte intérieure, mort si sortie impossible au-delà de la limite. Alarme de ville via `group_action_garrison`.
  - `Group::action_trade` @701cc0 fidèle (village actif, caravanes 0x3b / 0x13e, terrestres seulement).
  - `do_damage` : `Armies::emergency` pour un propriétaire IA (avertissements 2686 / 2684) ; éclaireur = 0x45 ou sa
    greffe de civilisation. `Group::action_siege_attack_to` @70d830 fidèle (groupe d'artillerie local en
    formation, offsets recopiés, `replace_form_id`, le reste garde le chef).
  - Interface : infobulle du marché Maj (500 / 100) et Alt, prix selon `message_detail` ; volet infrastructure
    d'après draw_infra_area (caravanes domaine 0, conteneur extérieur, université / plate-forme pétrolière) ;
    bibliothèque désactivée = branche disabled d'`IFaceLibrary::on_redraw` (pièces misc / blank_button à +3, +3,
    message centré : ce n'était pas un problème d'ordre de profondeur) ; mini-bibliothèque et bit 31.
  - Fin d'âge « Information précoce » : `GameInfo.flags` bit 31 (`Scenario::early_info`, SetupWin::setup_game : index
    7 → 6 + bit 31) ; corrigé au passage un décalage d'un : « Information » finissait à l'âge moderne
    (ending_technology = index + 1).
  - think_bird : `oxx` / `whose` (AirOrder +0x44 / +0x48) remis à -1.
  - Vérifié : skirmish, cegeneral3, tut1 identiques à la référence (3000 images) ; europe change dès f500 (escorte
    d'artillerie et réémission BUILD_AT / GATHER de finish_insert, isolées par bissection) : f3000 `e31f8501c732a106`
    rng `50a3c154` ; arm64 = x86_64 (europe, tut1) ; instantané europe f700 re-sauvegardé identique, auto-contrôle OK
    partout. Non vérifié à l'écran : la bibliothèque désactivée.
- 2026-12-10 (suite) : commit `af61428` (animaux gaïa, menu, simplifications), puis les TODO de `do_damage` /
  `take_damage` (combat-spec 5.3-5.5) :
  - `attempt_launch` remis à sa place (@64a6b6, avant les dégâts, donc aussi sur un coup mortel).
  - Lance-flammes (131) : garnison éjectée (tuée) d'un bâtiment sans avions ; s'il y avait des occupants, jusqu'à
    x_size / 2 citoyens (50 ou greffe) sortent et brûlent (close 4) tant qu'il y a moins de cadavres que cela sur
    des pièces au-delà de `kFirstBuild` ; sur une unité retranchée : fin du retranchement (+ Antipater / marines).
  - Sunka Wakan (205) sur un bâtiment de collecte / amélioration nourriture, bois, métal : leftover +=
    trunc256(lakota_cav_dmg_bonus x gather_rate x 16 x hp), unités entières dans le stock.
  - Brûlots (334 / 335) et avions vident un dock (`BuildTypeData::is_dock` = vslot 0x108 = is(432) ; vtable
    obtenue avec `DumpVtables`, qui lit maintenant aussi les symboles « vftable{for X} »).
  - Collatéral : les objets d'un joueur au bonus coréen 16 sont épargnés si `korean_build_under_fire`.
  - `take_damage` : `frame_attacked` seulement en solo et difficulté < 2 (l'IA facile évite alors le joueur attaqué
    depuis moins de 7200 images) ; missile (pas nucléaire) chez une IA non ennemie sur son territoire → déclaration
    de guerre ; alarme de ville IA quand un citoyen y est touché (même en dégâts silencieux) ; chantier IA inactif
    (build_masks 0x2000) à moitié détruit abandonné (`build_disband`, sans aléa) ; figures explosées tournées vers
    le point d'impact de l'obus (find_angle(ammo ex/ey - guy), @652b89).
  - `BuildData::hits` : un bâtiment actif dont la file commence par DISBAND / DEPOPULATE voit ses PV réduits selon
    l'avancement (float) ; `get_kill_value` ajoute `num_queued`.
  - Vérifié : skirmish, cegeneral3, tut1 inchangés ; europe change à partir de f1000 à cause de la seule condition de
    `frame_attacked` (isolée) : f3000 `b1febb37a6b06901` rng `8c82ce62` ; arm64 = x86_64 (europe, skirmish) ;
    instantané europe f700 identique, auto-contrôle OK.
- 2026-12-10 (suite) : commit `e4a0549`, puis routes des caravanes et routes commerciales menacées (economy-spec 6.4,
  movement-spec 12) :
  - `PathFinder::find_road` / `astar_caravan_road` / `calc_road_cost` / `valid_roadcoord` (`engine/sim/pathfinder.cpp`) :
    recherche découpée par tranches de 3200 expansions, arbres conservés dans le `CaravanRec` (sauvegardés) ;
    heuristique des routes de bâtiments ·60/384 dans la boucle (spec corrigée).
  - `Caravan::build_road` (routes posées, eau éclaircie), `verify_road`, `clear_temp_road`, `restart_trade_route`,
    `Caravans::reset_paths` / `new_danger` ; `end_trade_route` complet ; `do_trade` suit la route (bout le plus proche,
    voies décalées, route inversée à chaque passage).
  - Crochets : `Unit::work` @60d293, `do_move` @5f855f (verify_road), `take_damage` @652464 (new_danger : caravane
    terrestre tuée hors territoire allié ou par un bâtiment), `City::close` (repath des caravanes liées).
  - Commerce maritime : la flotte marchande (318/319, WHERE None) est la forme navale de la caravane, elle hérite de
    son `cara` (cast_transport) ; la branche dock de `Group::action_trade` est inatteignable dans l'original
    (is_trade = lignée VILLAGE seulement). Rien d'autre à porter.
  - Bug trouvé : `resolve_unit_collision` prenait la branche « ennemi heurté » pour toute action ciblée ; l'original
    teste la vslot +0x18 = `is_attack` (Attack / Strafe / GroupAttack / attaque au sol), un `return 0` replié pour
    TradeOrder. Une caravane heurtant un ennemi perdait son ordre et relançait sa route toutes les 3 images.
  - Vérifié : skirmish, cegeneral3, tut1 inchangés ; europe change dès f500 (collision + caravanes) : f3000
    `a41d2f0273a90cfa` rng `0e32099d` ; arm64 = x86_64 ; instantané europe f700 identique, auto-contrôle OK.
    9000 images europe : routes reconstruites seulement quand une case est bloquée.
- 2026-12-10 (suite) : derniers petits restes soldés.
  - Barge de marines : le bonus de vitesse était déjà porté (`update_speed`, journal du même jour) ; vérifié contre
    @6055c0 : `military_transport_bonus` (0x3c) et `americans_marine_speed_bonus` (0x86c) × niveau militaire
    (LeaderDataEncrypt +0xe8). Entrée périmée de la carte de commandes corrigée.
  - BOARD_SHIP : mort aussi dans l'original. `BoardOrder` n'est créé que par `Unit::add_board_order`, appelé
    seulement par `Group::action_board_ship`, atteint seulement par `finish_insert` (qui suppose un ordre déjà là) et
    la commande 15 `process_board_ship`, qu'aucun `CommandManager::issue_*` n'émet (Ghidra `Callers` sur
    `get_new_order` / `OrdersMemManager::get_obj`, `re/decomp/boardship/`). Rien à porter ; commentaire de
    `groups.cpp` mis à jour.
  - Agent double (FILTER_SPELL_TARGET, @67e3c4) : vslot 0x1c de l'objet = `return 1` replié (Build / Wall), vslot
    0x3c = `return this` replié, puis sur l'objet lui-même vslot 0x4c `WallData::is_active` (flags & 4) et vslot
    0x178 `WallData::get_garrison_limit` = `BuildTypeData::get_garrison_limit(type, propriétaire)` > 0 (vtables
    `Build` par `DumpVtables`). Porté dans `valid_filter` (ai_setup.cpp). Sans effet sur les empreintes (aucune
    branche IA ne le lance).
  - Bibliothèque désactivée vérifiée à l'écran : `ronmap random:continent:small:7:2:1:0 --spawn-build 0@435@3000,3000
    --select-build 0:2001` (bibliothèque hors cité, code 5) : pièces misc décalées, boutons vierges, « Cité proche
    requise » centré, aucun bouton d'option.
  - Vérifié : europe f3000 `a41d2f0273a90cfa` rng `0e32099d` (inchangé), skirmish, tut1, cegeneral3 inchangés,
    auto-contrôle OK.
- 2026-12-10 (suite) : écran de configuration à la mise en page de setupwin.xml.
  - `iface_layout_resized` (engine/assets/iface_layout) : GraphicWinXML::resize_elements @516270 (stylo inc_x / inc_y,
    `variable_inc` bits 1 / 2 ajoutent la taille de l'enfant, POSITIONING imbriqués, `ref_rect`, pour-mille). La mise
    en page du HUD (`iface_layout_children`) n'est pas touchée.
  - `setup_screen.hpp` réécrit sur SetupWin : combos 0..47 joueurs (joueur / nation / couleur / difficulté / équipe),
    48+N = rulesN remplis par IFaceComboBox::category (titre + « : », `count` premières entrées, alphabetize,
    swap_entries de l'âge final), GameInfo::default_setting, préréglages de process_combo_change (Standard, Sans
    assaut, Mort subite, Deathmatch, Nomade, Partie rapide), update_interface (Standard grise les options, Scénario
    les masque ; lignes merveille / territoire selon la victoire ; empilement par index, 0x36 / 0x3f échangés).
    Seules les valeurs jouées par le port sont proposées (assaut limité à 10 : `war_allowed` de techs.cpp ne gère
    pas les règles en minutes ≥ 9).
  - Front end : setupwin.xml chargé ; draw_basics, séparateurs, barre de boutons, titres de colonnes localisés
    (3389..3394), combos combo_* / *_d, titres blancs alignés à droite 3 px avant le combo, Démarrer / Retour,
    Rétablir, adresse IP en LAN, liste déroulante. Pastille de couleur : `team_color` (TEX_SETUP_BUTTONS 0,284) sort
    de la texture 256×256, la couleur d'équipe est remplie sur le milieu du combo (comme le rectangle de
    on_combo_redraw). Préfixes `#ICONnn` retirés des noms localisés.
  - Cartes scénario : comme l'original, Règles du jeu = Scénario, options masquées (elles ne sont donc plus éditables
    pour une carte Custom). Vitesse de jeu enregistrée dans `opt.game_speed`.
  - Instantanés vérifiés : `RON_SETUP_PEERS=1|2`, `RON_SETUP_MAP=random:` ou scénario, `RON_SETUP_DROP=ligne,cellule`
    (liste ouverte) avec `ronmap --menu setup`.
  - Vérifié : europe f3000 `a41d2f0273a90cfa` rng `0e32099d`, skirmish `a66b79b9aef9c5f9`, tut1 `68a1942849a45d5f`,
    cegeneral3 `7ec7410a2afabfb9` inchangés, auto-contrôle OK.
- 2026-12-10 (suite) : messages non portés, première partie.
  - `do_notice` (IFaceMainBase::do_notice @80d8c0 / @8107d0, AnimNotice @7b0840..7b0c50) : file FIFO, une notice à la
    fois, chronométrée dès qu'elle passe en tête (`ScriptView::notice`, état 1 -> 2) ; icône IFACEMAINBASE absente =
    rien (find_tex échoue : wonder_hanging_notice...). Bits `player_profile.notify_flags` relus d'OptionsWinGraphics
    ::do_load (octet 0 : âge ennemi / allié / soi, tech future, nucléaire, lancement, ville, ville alliée ; octet 1 :
    prise / perte de ville, merveille commencée / finie, minuterie, Armageddon, départ, renforts ; octet 2 : capitale
    attaquée, capitale déplacée, capitale alliée, Cannon Time début / fin) -> options `notice_*`. Appels portés :
    gain_tech (âge `age_noticeN`, gouvernement `reinforcement_notice`, tech finale `final_*_notice`, NUCLEARMISSILE 315
    avec la ligne 0xb360 / 0xb374 qui manquait), queue_up final (0x910), Build::start / activate (merveille
    « wonder_ » + premier mot du NAME, capitale déplacée `capital_moved` / `capital_notice`), defeat (sauf partie
    finie : `GameEvent.o`), capture_city (lignes sans pillage, bit 1:2 pour les deux), do_damage (seuils 400 images
    relus du désassemblage, posés par la simulation dans `GameEvent.o`), do_missile_launch (nuke détecté),
    do_queue (recherche nucléaire). Non faits : CtW (héros 2683, renforts), victory_notice reste celle de game_over.
  - Cannon Time (TurnControl::start / check / end_cannon_time, issue_cannon_time @941260) : verbe 77 CANNON_TIME,
    `Leader.cannon_times` (+0x48, Leader::init : cannon_times[GameInfo.cannon_times].data[0]),
    `Game.cannon_time_who / stamp`, fin au premier tick où frame - stamp > 0x4a (événement 44), début (43) : 0x11a94 /
    0x11aa8 + notice, vitesse 0 puis rétablie (« Vitesse : » 0x11abc). Refus 0x11a6c (un en cours) / 0x11a80 (plus
    aucun). Bouton `cannon` de la barre (LAN, grisé si aucun / en cours), horloge « (CT: n) », solo : 0x166c.
    Combo rules15 dans la configuration LAN (actif même sous Standard), `Setup::Options.cannon_times` (protocole 7,
    après le bloc resume). Test scratch : départ f10, refus f20, fin f90, second f120 -> f195, refus f300.
  - Console::verify_trade : « routes pleines » 0x3598 = Search::valid_filter filtre 0x11 (entrée @67e204 ; la table
    @67e57c est indexée par la valeur du filtre, FILTER_TYPE = 0) -> `sim::city_has_trade_partner` ; le nom de la
    technologie de 0x3570 est preq[0] de FOREIGN_TRADE (+0x30), plus `from`.
  - Options::do_spell : get_spellcaster / get_valid_spellcaster (FROM / FROM2 ou remplacement de la nation, unité ou
    bâtiment actif, is_castable 3) ; To Arms sans MILITIA : rien ; refus 0xe7b8 / 0xe7a4 / 0xe7cc / 0xe7e0.
    picked_spot / target_spell n'ont pas de message pour les sorts.
  - À signaler : `Game.multiplayer` (semaphore byte0 & 4) n'est jamais mis à vrai en LAN ; le port de
    Search::valid_filter numérote ses cas comme si la table était indexée par filtre - 1 (à revérifier).
  - Vérifié : europe f3000 `a41d2f0273a90cfa` rng `0e32099d`, skirmish `a66b79b9aef9c5f9`, tut1 `68a1942849a45d5f`,
    cegeneral3 `7ec7410a2afabfb9` inchangés ; ronmap europe : notices capitale, gouvernement, ville alliée (deuxième
    attaque à 303 images sans notice), capture d'écran de la notice.
- 2026-12-10 (suite) : messages non portés, deuxième partie.
  - Console::execute_at_cursor, citoyens (COUNT_CAN_GATHER) sur un sol exploré sans objet : arbre -> WOODCUTTER (418)
    ami fini le plus proche à 0x600 (find_building), montagne -> MINE (419), pétrole (WData OIL, OIL disponible) ->
    OIL_WELL / OIL_PLATFORM sous la case (find_building_at). Plein : « $BUILDINGNAME0 is FULL » 0x3610 (RED,
    S_INVALID_ORDER, ping rouge), pas d'ordre ; trouvé : 0x364c / 0x3660 puis GATHER et ping vert ; aucun : 0x3674 /
    0x3688 / 0x369c et le clic continue (déplacement). Sur une ressource rare vue (find_good, hors pétrole) : 0x3700
    (poisson 6 / baleines 31) ou 0x3714, ping rouge, pas d'ordre. `MapRenderer::commandResourceHintAt` /
    `resourceHintAtGround`, crochet sans fenêtre `RON_RCLICK_TEST=frame,x,y` (tous les citoyens du joueur local).
  - Université sans érudit sélectionné (COUNT_CAN_BE_SCHOLARS == 0) : 0x3624, pas d'ordre. Réparation d'un bâtiment
    dont la case est en territoire (WData.who) d'une nation ni nous ni alliée : 0x3638, ping vert, pas d'ordre.
  - Transport maritime (`transportHint`, avant le déplacement) : première unité terrestre (domain 0) envoyée sur l'eau
    ou dans une autre région explorée ; LeaderData::can_transport == 0 -> 0x3750 avec la tech preq[0] du type 686, ou
    0x3764 ; l'unité ne peut pas embarquer -> 0x3728 (unit_masks2 NO_TRANSPORT) ou 0x373c ; l'ordre part quand même.
    `sim::leader_can_transport` sort de l'espace anonyme de groups.cpp (déclaré dans groups.hpp). Non testé sans
    fenêtre (pas de crochet).
  - Player::drop @6ede80 : verbe Drop (78) mis par l'hôte dans le premier TURN après la perte d'un client (lecture,
    écriture ou BYE en partie), au siège de ce client ; ses paquets non distribués sont jetés, les TURN suivants
    n'attendent plus que les pairs restants (`Lan::lost`, `host_complete`, réentrance gardée). process : 0xf0f0 RED et
    leader_defeat(7). Front : drop_notice (bit 1:0x40, hors partie finie), S_ALLY_RESIGNED (équipe / allié mutuel) ou
    S_ENEMY_RESIGNED, S_YOU_QUIT pour soi. Protocole 8. Avant le début de la partie et côté client, une perte reste
    une erreur ; pas de migration d'hôte.
  - Console::chat_flood_protection @7cb920 (décompilé dans re/decomp/flood) : seulement en LAN ; le chat (hors
    publics 5 / 6, avant le test du texte vide) affiche 0xb298 RED + S_INVALID_ORDER, le ping et le tracé (deux
    appels) sont ignorés sans message. Crochet `RON_FLOOD_TEST=1` avec `RON_CHAT_TEST` : cinq lignes, la 4e bloquée.
  - Vérifié : ronmap europe `--play 0` : camp (0x364c), mine (0x3660), puits plein et mine pleine (0x3610), forêt
    sans camp (0x3674, le clic continue) ; ron-lan-sim europe 3 pairs, un client arrêté à 300 : « leader 3 dropped »
    à l'image 304 chez l'hôte et l'autre client, f600 `d942543c` en sync ; flood ; empreintes europe
    `a41d2f0273a90cfa` rng `0e32099d`, skirmish `a66b79b9aef9c5f9`, tut1 `68a1942849a45d5f`, cegeneral3
    `7ec7410a2afabfb9` inchangées.
- 2026-12-10 (suite) : interface, messages et panneau de statistiques.
  - Commit `Add setup screen layout, game notices, Cannon Time and peer drop handling` (travail du 10 non commité).
  - 0x35d4 « portée » : `sim::group_in_air_range` (GroupData::is_in_air_range @70b6b0, décompilé dans
    `re/decomp/airrange`) : un avion (domaine AIR, pas hélicoptère) garé dans une base dont carburant × vitesse
    (unit_mana × get_speed) atteint la cible depuis la base ; un groupe de bâtiments : un avion transporté par une de
    ses bases air. Les avions en vol ne comptent pas. Refus : ping rouge, 0x35d4, S_INVALID_ORDER, pas d'ordre
    (`commandAirstrikeAt`).
  - Les libellés 0x35e8 / 0x35fc du suivi étaient faux (pas « point de ralliement ») : 0x35e8 = « savants à
    l'université », 0x35fc = « garnison dans le même bâtiment ». `MapRenderer::rallyOnObjectAt` (bâtiments
    sélectionnés, clic droit sur un objet, execute_at_cursor) : université active du joueur alors que la sélection
    contient une cité (COUNT_TYPE 414 ; `is(0x1a4)` relu au désassembleur @7c726e) -> 0x35e8 ; objet de la sélection
    sans Menu avancé ni « garnison en un clic » (prefs 2 / 0x200) -> 0x35fc ; sinon point de ralliement sur l'objet
    (action 2 ennemi, 1 sinon ; Maj / Ctrl ajoutent) et ping vert. Avant, le clic posait le point au sol.
  - Marchands (61) / pêcheurs (317) sur une ressource vue hors pétrole (`merchantHintAt`) : unité amie du même genre
    (océan : pêcheurs) autre que la première sélectionnée à 0x300 -> S_INVALID_MERCHANT, 0x36c4 / 0x36d8, pas
    d'ordre ; sur terre, 121 décalages `move_x/move_y` autour de la case cliquée (good_merchant_spot, invalid_loc) :
    aucun -> 0x36ec rouge, sinon ping vert et S_MERCHANT_ACK ; le déplacement part ensuite (le déballage était déjà
    simulé). `good_merchant_spot` écrit `rare`, `good_obj` et BAD_FISH : sauvegardés puis restaurés (code local au
    poste). `orderFeedback` prend le son en paramètre.
  - Panneau de statistiques, clics (StatWin::on_spot_*_click @7f0cb0 / @7f0db0) : `Hud` garde les Spots du dernier
    dessin (onglets 0 / 7 lignes de chefs, 5 lignes d'amélioration avec current_upgrade, 6 groupes) ; check_mouse_accept
    : le panneau ne prend la souris que là. Chef rencontré (treaties[who] & 1) -> diplomatie directe (négociation) ;
    groupe : touche du groupe (gauche n ou Maj+n, droit Ctrl+n ou Maj+n) ; amélioration -> OPTION_CYCLE_BUILDING.
    Survol (on_spot_move @7f0b60) : OPTION_DIPLO avec le chef, OPTION_TRIBE pour soi (pas de nom de type dans
    describe).
  - Outils de test : `--spawn-unit WHO@TYPE@X,Y`, `RON_MCLICK_TEST=frame,x,y` (marchands / pêcheurs),
    `RON_STATSPOT_TEST=frame,kind,id,right`.
  - Vérifié : europe, marchand sur le marbre (74784, 23328) : libre -> le déplacement continue ; second marchand dessus
    -> « Un de vos marchands amasse déjà cette ressource. ». Survols : « Diplomatie » / « Nation actuelle ». Spots :
    chef 1 -> négociation ouverte, soi -> rien, 2:435 -> un bâtiment sélectionné. europe f3000 `a41d2f0273a90cfa`
    rng `0e32099d` inchangé. Préférences de test (StatMode / StatShown) retirées après chaque lancement.
- 2026-12-10 (suite) : interface, infobulles restantes.
  - `Hud` garde des TipSpot du dernier dessin (plafonds pop / commerce / cité, lignes de ressources, lignes
    d'infrastructure, boutons de file, cases de statistiques de l'unité) ; `draw_tooltip` les teste d'abord, QUEUE par
    `res_op`, les autres par `State.panel_tip` -> `MapRenderer::panelTip`.
  - OPTION_STATX (176) : « #ICONn nom » (icônes 20/21/22/9/7/8/11/10/12, 0xe36c..0xe420), commerce + 0xe394 (plafond
    minimal / 16, secondes de collecte), aide CAPS/POPCAP.. ($NUMBER0/1 = pop / plafond). OPTION_GOOD (165) :
    « #ICON(g+1) nom: » + 0xe150 (revenu (inc + 8) / 16, secondes = gather_rate / 15 × 100 / (100 + handicap), × 2/3
    en turbo, connaissance × 4/3 ou × 2 selon tech_cost). QUEUE (166) : nom du type seul. UNIT_INFO (192) : titre
    0xe448 + 0x14 n (table @72bbdc), aide STATS/… (les dernières clés de la table sont supposées).
  - Terrain (MouseOver::set_land) : montagne 5, WData 0x40 -> 8, sinon gather_land (rivière -> 9, 0xe614) ; 7 sans
    pétrole -> 6, 1 -> 2, 0 rien ; aide LANDn (+A). Frontières (describe_border_info) : voisins en demi-wcoords, eau
    libre ignorée, « Frontière nationale : X et Y » (0xcd8c / 0xcda0 / 0xcdb4) selon can_see_borders (bonus 0x13,
    alliés, map_style 16/17, traité + SEE_ENEMY_BORDERS) ; le bit de révélation du sémaphore n'est pas modélisé.
  - Vérifié : europe, survols plafond pop / cité, « Nourriture: » + « Collecte en cours : +280 toutes les 32
    secondes. », forêt (« Forêt » + aide), Force / Blindage sur une caravane armée. europe f3000 `a41d2f0273a90cfa`
    rng `0e32099d` inchangé.
- 2026-12-10 (suite) : fenêtre de fin de partie (EndGameWin, `apps/shared/endgame.cpp`, re/decomp/endgame).
  - exec @83bcc0 : mode 0 victoire (victory_type, instant = flags2 0x100, défaite des perdants : 6 / 7 seulement à
    défaut d'autre), 1 défaite (defeat_type, flags2 0x200, type des vainqueurs), 2 Armageddon (armageddon >=
    get_armageddon) ; partie en équipe = num_team_members > 1 (le bit 0x80 du sémaphore n'est pas modélisé).
  - on_redraw @83b160 : parchemin, bannière / trophée / titre (« VICTOIRE ! » 0x5cbc, « DÉFAITE ! » 0x5cd0,
    « ARMAGEDDON ! » 0x5ce4, police 18), message get_type_string @83a420 (tables solo / équipe 0x5730..0x5ca8,
    messages de scénario si scripté), cadres « Durée du jeu : » / « Votre score : » (small_border). Boutons : Étudier
    la carte (Échap) ferme, Statistiques de jeu (provisoirement le panneau de statistiques), Voir la rediffusion
    désactivé, Quitter (Entrée) écrit 0xd0ac « EndGameWin ended via quit button. » puis quitte. ENDGAMEWINRANKED
    (ELO) non utilisé (pas de parties classées).
  - Vérifié : RON_GAME_MENU=2 sur europe -> « Vous avez gagné ! », 0:00:04, score 25333, quatre boutons. europe f3000
    `a41d2f0273a90cfa` rng `0e32099d` inchangé.

### 2026-12-10 — Écran de statistiques (AchieveWin) et nubs

- `apps/shared/achieve.cpp` (nouveau) : AchieveWin en `_gameMenu` 5 (re/decomp/achieve). Cadre (back, bordure main,
  data_rect tiny + fond sombre, misc_tile, STRETCHSPRITE, blue_bar, ruban du titre 0x578 + 0x14 × onglet en police 20,
  button_border, blue_background_bar), 13 onglets sur deux rangées (la rangée de l'onglet courant devant, _base 22 px
  plus haut), Fermer (small_button). Onglet Partie (draw_game_info : gagnants, MVP, type de victoire, meilleur score,
  carte, durée) ; onglets 1-6 (set_chart_data : score, militaire, économie, recherche, gloire, vitesse) avec
  sort_players, meilleur de colonne en best_in_show néon, récompenses #ICON48 / #ICON47.
- Graphiques (AchieveGraphPane::on_redraw @7f86f0) : historique côté UI (`recordAchieve` après chaque do_frame :
  Achieve::record_data, un échantillon toutes les 15 images, condensé à 1000), lignes verticales / étiquettes de
  temps au pas du tableau d'origine, grille et valeurs (pourcentage pour le territoire ; aucune pour technologie et
  chronologie), lignes en couleur d'équipe (line_thickness), icônes d'âge (age<n>_tex), événements de la chronologie
  depuis `g.events` (1 cité capturée / perdue, 2 défaite → resigned / disconnected / eliminated, 3 victoire, 22 cité
  fondée / merveille), légende check / uncheck cliquable (display_who).
- Stats de vitesse (`_playerSpeed`) : clics (minicarte / carte principale), raccourcis, groupes formés / activés,
  images zoomées (niveau ≥ 5, confirmé le 2026-12-11 dans Game::do_frame : niveaux 5 et 6).
- Menu : Statistiques de jeu (menu et fin de partie) ouvre AchieveWin ; Fermer / Entrée / Échap reviennent à la
  fenêtre d'origine. Crochet de test `RON_GAME_MENU=5 [RON_ACHIEVE_TAB=n]`.
- Nubs : `drawMiscPoints` (GraphicWinXML::draw_points @519550, re/jobs/points.txt) — n-ième IFACETEX misc_point (ref
  résolu) à la n-ième IFACEPOINT misc_point ; les coordonnées *_inverse ignorent le décalage des POSITIONING.
  Utilisé par AchieveWin et la diplomatie (fenêtre principale et négociation).
- Vérifié : instantanés europe (onglets Partie, Militaire, Tableau de score, Chronologie ; diplomatie avec nubs).
  europe f3000 `a41d2f0273a90cfa` rng `0e32099d` inchangé.

### 2026-12-11 — Course aux techs et terraformation au placement

- Victoire par la course aux techs (`Leader::gain_tech` @6dcb60, étapes 32-33, `engine/sim/techs.cpp`) : partie en
  VICTORY_TECH_RACE (info.victory 9), hors CTW, l'âge qui atteint ending_technology donne `victory(3, 0)` ; en CTW, la
  28e tech de bibliothèque. La suite de gain_tech continue (le goto de l'original ne saute que la branche d'âge).
- Terraformation au placement (`TerrainOut::terraform_for_building` @875210, appelée par `Wall::init` @63e9b0 quand
  le bâtiment n'est pas pré-placé et n'est pas une ferme ; re/decomp/terraform, re/jobs/terraform*.txt) dans
  `engine/sim/build.cpp` : moyenne (somme flottante dans l'ordre de l'original : colonne x1, ligne y1, rectangle)
  des sommets de [x0-1, x0+w+2) × [y0-1, y0+h+2), annulée si un sommet est ≤ 0 ; chaque sommet prend la moyenne
  (bord : moyenne avec l'ancienne valeur) sauf wcoord océan, falaise / montagne dans le 3 × 3, terrain non plaine,
  ou RESOURCE avec une ressource sur le wcoord. Puis `Unit::update_z` (drapeau 1, vérifié en asm @6065d9) et les z
  des guys pour les unités terrestres des 81 (cité) ou 25 wcoords autour. refresh_good_z / Farms::recalc_heights :
  présentation. Le chargement d'un scénario passe preplaced 0 (production-spec 3.3) : les bâtiments du scénario
  aplanissent aussi (648 appels à f0 sur europe). Trace : `RON_TERRAFORM_TRACE=1`.
- Affichage : `Game::heights_changes` (compteur hors état) ; `refreshTerrainHeights` recopie les hauteurs dans le
  terrain de l'appli et met à jour les sommets (hauteur, normale) du sol et des transitions, aussi après un
  chargement. Couleurs du sol gardées de l'ombrage initial.
- Nouvelle référence europe f3000 : digest `4cf6f800a9f7828a` rng `844d1361` (avant : `a41d2f0273a90cfa` /
  `0e32099d`), auto-contrôle OK, instantané f1500 re-sauvegardé identique. Rendu de la base vérifié (snapshot).

### 2026-12-11 — Conquête du monde (CtW), étape 1 : données de campagne

- « Règles CBP » retiré du reste à faire : rien de ce nom dans l'exe ni les données (balancerules.txt /
  Data/balance.xml sont l'outil interne UnitBalance).
- CtW découpé en 5 étapes (`docs/ctw-spec.md`) : données, état et tours, batailles, interface, sauvegardes.
  Décompilation des classes de règles (`re/decomp/ctw`, 279 fonctions, `re/jobs/ctw.txt`) et dispositions du PDB
  (`re/types/ctw.txt`, `re/jobs/ctw_types.txt`).
- Étape 1 faite : `engine/sim/ctw_campaign.*` charge conquest/CTW_*_Map_01.xml (ROOT, pays et liens à sens unique
  comme écrits, colonies, continents, tribus, styles de bataille, pioche de cartes bonus, nations valides).
  `ron-ctw-check` : les 5 campagnes se chargent, tous les liens se résolvent, tous les fichiers de tribus existent.

### 2026-12-11 — Conquête du monde (CtW), étape 2a : état de campagne et mise en place

- `engine/sim/ctw_game.*` : état (CtwGame, nœuds, chefs, liens, pièces, colonies, cartes) et `ctw_setup_game`,
  portage de set_setupwin_data, ConquestLeaders::init / ConquestLeader::init / generate_name, load_country_data
  (CountryInfo), setup_conquest_game, make_card_list (vérifié en asm, table de saut), get_name des cartes,
  ConquestColonies::init, transfer_to, add_army, get_city_name, assign_bonuses. Règles CtW : `Data/conquestrules.xml`
  (`load_ctw_rules`, catégories via le nouveau `load_category_list` public de rules_tribes.cpp).
- Constats : les propriétaires désignent les tribus globales (KEY de rules.xml) ; la carte World a les KEY 11 / 12
  inversées, fichiers dans l'ordre global. Le nom du chef du joueur survit à ConquestLeader::init. Deux cartes
  nommées par les données n'existent pas (« Oil Economic Boom », « Eureka »), comme dans le jeu.
- Décompilation complémentaire `re/decomp/ctw2` (`re/jobs/ctw2.txt` : pièces, styles, leaders, nœuds, ConquestWin,
  Tribes::init). `ron-ctw-check --setup [graine]` : les 5 campagnes se mettent en place (détail dans
  docs/ctw-spec.md section 2). Pas encore : script d'initialisation, tours, IA, diplomatie (étape 2b).

### 2026-12-11 — Conquête du monde (CtW), étape 2b : scripts, tours, IA, diplomatie, cartes

- Nouveaux fichiers moteur : `ctw_world.cpp` (nœuds, pièces, chefs, actualités, coûts, achats, guerre / paix /
  alliance / vassal, défaite, retraite), `ctw_ai.cpp` (plan_strategy fidèle au décompilé, bizarreries comprises,
  do_diplomacy, cartes stratégiques et tactiques), `ctw_turn.cpp` (return_from_scen, advance_round, débordements,
  attaque IA, revenus, élimination, continents, victoire alliée, échange nucléaire), `ctw_script.cpp` (runtime BHS
  stratégique, 97 builtins ScenarioFuncSet, offres diplomatiques) ; `ctw_internal.hpp` liste les fonctions et
  leurs adresses. ctw_game.cpp branche retreat / defeat / move_army et lance les scripts à la mise en place.
- Les popups passent par `CtwUi` (synchrone, défaut oui) et sont journalisés ; l'état de ConquestWin lu par la
  logique est `CtwWinState`. API : `ctw_end_turn`, `ctw_run_ai_phase`, `ctw_player_place_army` /
  `remove_army` (comme on_left_click), `ctw_player_nuke_target`, `ctw_finish_nuke_effect`.
- Corrigés en testant : `get_num_times_played` doit rendre 0 avant toute bataille (avec -1 les quêtes de Napoléon
  retiraient les armées françaises sans en redonner) ; ctw_ai_launch_nukes porté avec shall_we_play_a_game,
  can_target_nuke et the_only_move_is_not_to_play (le bouchon bloquait la phase IA de la Guerre froide).
- `ron-ctw-check --play N` (joueur qui passe toujours) : graines 1, 2, 3, 7, 42, 1234 sur les 5 campagnes sans
  échec ni blocage ; Alexandre, Napoléon, Nouveau Monde et Guerre froide vont jusqu'à leur fin, le monde 60 tours.
  Détail : `docs/ctw-spec.md` section 3. Reste : batailles (étape 3), fenêtres (4), sauvegardes (5).

### 2026-12-11 — Conquête du monde (CtW), étape 3a : styles et description de bataille

- `engine/sim/ctw_battle.cpp` (nouveau) : styles CONQUESTSTYLES (CtwBattleStyle, listes de rules.xml),
  `ctw_pick_style` (pick_style fidèle : tirage local, renforts, alliés, liste ordonnée, battle_override du script),
  `ctw_setup_battle` (setup_scenario_rules, set_game_rules, joueurs, barbares, tileset) dans `CtwGame::battle`.
- `get_num_times_played` lit désormais le compteur du style (0 avant la première bataille, -1 sans style).
- `CTW_BATTLES=1 ron-ctw-check --play N` affiche une bataille par tour : scénarios propres (Granique, Montenotte,
  Amazonie), barbares, Conquête sur la carte du monde. Régression `--play 60` sur 6 graines inchangée.
  Reste : process_results (3b), application au jeu tactique (3c). Détail : `docs/ctw-spec.md` section 4.

### 2026-12-11 — Conquête du monde (CtW), étape 3b : issue des batailles

- `process_results` porté (`ctw_battle.cpp`) :
  - compteurs ;
  - cartes jouées et dépensées ;
  - merveilles détruites ;
  - capitales renommées par les villes de la bataille ;
  - victoire en défense ou en attaque (conquête, vassalisation, continent, carte bonus du style) ;
  - défaite (armageddon, défense perdue avec fin 2, attaque ratée) ;
  - vérification des revenus.
- API du tour :
  - `ctw_player_attack` (bouton d'attaque : débordement, tribut, style, bataille) ;
  - `ctw_player_fight_invasion` et `ctw_player_bribe_invasion` (ConquestInvadeWin) ;
  - `ctw_battle_finished` (process_results puis la reprise de ConquestWin::exec : clear, ret_from_scen 0).
- `CtwBattleResult` porte ce que le jeu tactique rendra en 3c : victoire, durée, armageddon, defeat_type, bonus
  du script du style, merveilles, villes.
- `ron-ctw-check --attack --play N` : le joueur attaque à chaque tour et défend les invasions, avec des issues
  tirées hors du Random de campagne. Bilan sur 6 graines × 5 campagnes :
  - aucun échec ni blocage ;
  - de 5 à 58 batailles par campagne ;
  - fins de partie obtenues : capitale perdue, victoire alliée, dernier tour.
- Détail : `docs/ctw-spec.md` section 4.4.

### 2026-12-11 — Conquête du monde (CtW), étape 3c (début) : le jeu tactique d'une bataille

- `engine/net/ctw_setup.*` : `ctw_battle_setup` transforme la bataille en `net::Setup`, que chaque front end
  charge comme une partie ordinaire. La carte est :
  - la carte du style (.scx) ;
  - sinon une carte générée par notre générateur (CONQUESTMAP ou CONQUESTMAPSEA) avec le tileset du territoire.
    Approximation documentée : Map::new_map n'est pas porté.
  - Joueurs et équipes : la diplomatie d'origine est gardée sur une carte propre au style.
  - Règles : via les options et `ctw_apply_battle_header`.
- `mapgen::Params::tileset` : un tileset imposé, en 7e champ du chemin `random:`.
- `CtwGame::tileset_names` conserve la liste de tilesets.xml.
- `ron-ctw-check --tactical N` : 30 batailles construites et jouées 300 images sans échec (scénarios Thrace,
  Halicarnasse, Latium, Montenotte, Lodi, Mantoue, Malte, Andes ; cartes générées jungle, arctique, steppe…).
- Reste de 3c : bonus, raretés, techs ADM, bâtiments révélés, renforts, barbares, scripts du style, natives ctw du
  ScriptHost, lecture du résultat. Détail : `docs/ctw-spec.md` section 4.5.

### 2026-12-11 — Conquête du monde (CtW), étape 3c (suite) : couche CtW du jeu tactique

- `engine/sim/ctw_tactical.*` :
  - `ctw_begin_battle` : drapeau ctw et `Game::ctw_campaign` ;
  - `ctw_build_battle` :
    - limite de temps ;
    - techs ADM perdues avec la carte 0x1b ;
    - bâtiments révélés ;
    - natives ctw de la campagne dans l'hôte de script de la bataille ;
    - script runtime du style comme script de scénario, script setup exécuté puis compute_all_territory ;
  - `ctw_read_battle` : victoire, durée, armageddon, defeat_type, bonus du script du style.
- `ctw_script.cpp` : `install_natives_into` sert aussi l'hôte de bataille (`ctw_install_battle_natives`). Les
  builtins propres à l'hôte restent, sauf les bouchons de campagne.
- Fonctions exposées : `lose_tech` et `explored_show_buildings` (production.hpp).
- Réglage de mapgen : les cartes générées n'ont plus le drapeau LOAD_SCRIPT.
- Constat : les octets +0x68fa, +0x690f et +0x6911 du Leader sim sont des compteurs de cartes bonus
  (num_bonus_cards).
- Tests :
  - 120 batailles tactiques (3 graines) sans erreur de script, plus de 30 scripts runtime différents ;
  - régression stratégique inchangée.
- Écart connu : Hideaway gagne à l'image 1, car son setup dépend de la carte de Map::new_map. Détail :
  `docs/ctw-spec.md` section 4.6.
- Suite :
  - cartes tactiques choisies par l'IA (tirages du Random de campagne) et comptées dans num_bonus_cards ;
  - raretés de campagne (rare_conquest) ;
  - liste des renforts : 10 heures d'arrivée tirées, une armée par voisin. Avec `--tactical`, 0 à 3 renforts par
    bataille.
  - Reste : effets des 38 cartes, placement et arrivée des renforts, barbares, lecture des merveilles et villes,
    interface (4).

### 2026-12-11 — Conquête du monde (CtW), étape 3c : effets des cartes tactiques

- `scenario_bonuses` (`engine/sim/ctw_tactical.cpp`) applique le switch de setup_scenario_bonuses @78be90. Il n'a
  que 9 cas, les autres types de carte n'agissant que par num_bonus_cards :
  - pouvoir racial (0, 0xd) ;
  - Eureka (3) : techs de bibliothèque suivantes, une ligne ou les quatre ;
  - bonus de taux (4) ;
  - armée de départ en plus (5 : `CtwBattle::start_add_armies`) ;
  - drapeau 0x40 du premier non-allié (0xb) ;
  - ressources (0xe) ;
  - carte explorée (0x11) ;
  - deux techs militaires et, sur carte personnalisée, caserne, écurie et atelier de siège (0x1f).
- La carte 0x18 ouvre les types 0x105..0x108 à la tribu (tribe_mask, via `mut_rules`).
- En fin de fonction : techs gratuites des pouvoirs de tribu, que Leader::init saute en campagne.
- Les créations d'unités et de bâtiments passent par les natives du jeu (`call_native` : create_unit_upgrade,
  create_building_near).
- Chaînes int_str_array : 0x4bdc Scout, 0x4bf0 Barracks, 0x4c04 Stable, 0x4c18 Siege Factory. Pour les trouver, il
  faut compter aussi les `<STRING/>` vides.
- Détail : `docs/ctw-spec.md` section 4.6.
- Carte 0x19 : les informateurs du détenteur sont infiltrés (`infiltrated`) dans les bâtiments ennemis que le sort
  Informateur (0x27f) peut viser. Seuls comptent les bâtiments hors rayon de ville, non collecteurs et autres
  qu'une ville.
- Barbares : `ctw_battle_rules` applique Tribe::set_barbarian à la copie des règles passée à Game::load, avant
  `start_game`. Le fichier de nation est celui du continent (attribut barbarian_file de la carte, mémorisé dans
  `CtwGame::barbarian_files`), sinon BARBARIANS.xml. L'original ne remet jamais à zéro la liste globale des tribus ;
  le port repart de règles propres à chaque bataille.
- `ron-ctw-check` affiche les cartes de chaque chef et la tribu barbare.
- Tests : graines 1, 2 et 7, `--attack --tactical 8 --play 60` :
  - 114 batailles tactiques, 0 erreur de script ;
  - 16 batailles avec barbares, dont Chimu (barbarians_sa), Comanche (barbarians_na) et Grecs
    (alex_barbarians_europe) ;
  - les chefs IA tiennent de 1 à 14 cartes.
- Reste 3c : placement et arrivée des renforts (find_reinforcement_loc, merveille 0x211), armées de départ en plus
  (build_units), lecture des merveilles et villes. Puis 4 (interface) et 5 (sauvegardes).

### 2026-12-11 — Conquête du monde (CtW), étapes 4 et 5 : interface et sauvegardes

- Interface (`apps/shared/ctw_win.*`, `docs/ctw-spec.md` section 5). Le bouton « Conquer the World Campaigns »
  ouvre la fenêtre CtW, qui propose :
  - le choix de la campagne, de la nation et de la difficulté, et les campagnes sauvegardées ;
  - la carte en 2D : la texture de sélection des pays (`<carte>.png`) recolorée par propriétaire, avec armées,
    capitales, noms et liens d'attaque ;
  - un panneau : tour, âge, tribut, attaque, cartes tactiques, fin de tour, sauvegarde ;
  - les nouvelles.
- Déroulement : `FrontEnd::tick`, appelé par App::frame hors du dessin, suit l'ordre de ConquestWin::exec. Les
  popups synchrones de la campagne sont des dialogues modaux joués dans une boucle d'événements imbriquée.
- Bataille : `App::startCtwBattle` construit le jeu tactique depuis `net::ctw_battle_setup`. Les crochets CtW de
  MapRenderer::init passent par `g_ctw`. Au retour, `App::finishCtwBattle` lit `ctw_read_battle` et rouvre la
  campagne.
- Offres de l'IA au joueur : l'offre est gardée dans `CtwGame::offer`, et `ctw_player_answer_offer` l'accepte ou la
  refuse. Avant, elle était perdue.
- Sauvegardes (`engine/sim/ctw_journal.*`, section 6). La campagne ne tire que de son propre Random, donc une
  sauvegarde est un journal : options de départ, décisions du joueur et réponses aux popups. Au chargement,
  `ctw_replay` rejoue le tout, avec l'IA pas à pas entre deux décisions.
  - Fichier texte `RONCTW 1` dans le dossier des sauvegardes, en `.ronctw`.
  - Écrit par le bouton, puis après chaque bataille.
  - 2026-12-13 : le chargement refuse les lignes incomplètes du journal, tout en acceptant les anciens
    enregistrements sans les champs facultatifs (aide, compteurs de noms de ville, chaînes des ordres).
  - Le format de ConquestSaveGame de l'original n'est pas lu.
- `ron-ctw-check --play` enregistre son journal, l'écrit, le relit, le rejoue et compare les deux campagnes. Son
  IA avance maintenant pas à pas, s'arrêtant aux mêmes points de décision que l'interface.
- Captures : `ronmap <jeu> --menu ctw --snapshot x.png` montre l'écran de choix ; avec `RON_CTW_CAMPAIGN=<n>`, la
  campagne n démarre et sa carte s'affiche. En mode capture, les fenêtres modales prennent leur premier bouton et
  écrivent leur texte sur stderr (aucune entrée ne viendrait les fermer).
- Reste (fait depuis, voir l'entrée suivante) : renforts, cartes stratégiques jouées depuis la carte, achats de
  cartes, diplomatie ouverte par le joueur. La carte 3D n'est pas portée, par choix.

### 2026-12-11 — Conquête du monde (CtW) : actions du joueur, négociation, armées de bataille

- Carte du joueur (`engine/sim/ctw_player.cpp`, `docs/ctw-spec.md` section 5) :
  - modes de sélection de ConquestWin::on_left_click : carte stratégique, infrastructure, achat de territoire ou de
    vassal, paix / alliance, déclaration de guerre, négociation, bombe ;
  - déplacements d'armées par glisser-déposer (can_drop_army : déplacement, attaque, guerre à déclarer, accord de
    tribut à rompre) ;
  - boutons : achat de carte, espionnage (Guerre froide), clé et lancement nucléaires, construction de bombe ;
  - choix de la merveille d'une carte merveille (`CtwUi::pick_wonder`).
- Négociation (ConquestNegotiateWin) :
  - types d'offre selon la posture ;
  - tribut, territoires (3 au plus, hors capitale), colonies (3 au plus) et cartes de chaque côté ;
  - réponse par le script `diplo_response` de la campagne, contre-offre acceptée ou refusée.
- Journal : nouvelles décisions (PickWonder, Mode, Click, Drop, BuyCard, Espionage, NukeKey, NukeLaunch, Propose,
  CloseNegotiation) ; les chaînes d'une décision suivent ses entiers, et les anciens fichiers se lisent toujours.
- Interface (`apps/shared/ctw_win.*`) :
  - panneau Actions / Diplomatie / Guerre froide ;
  - fenêtre de négociation en deux colonnes ;
  - cibles encadrées sur la carte, ordres d'armées en points verts (déplacement) ou rouges (attaque) ;
  - erreurs en bandeau rouge ;
  - niveaux d'infrastructure affichés seulement pendant le choix « Build up ».
  `RON_CTW_TEST=negotiate|army|card` ouvre ces états pour les captures.
- Armées de bataille (`engine/sim/ctw_armies.cpp`, section 4.6 de la spec) :
  - ScenarioEditor::add_unit (`ctw_editor_add_unit`) ;
  - armées de départ de ConquestGame::build_units : liste ARMIES de conquestrules.xml, cartes bonus 0x12..0x25
    selon la table de sauts 0x797bf0, héros du joueur ;
  - renforts. Leur point d'entrée est calculé sur la géométrie de la carte de campagne :
    - coordonnées des pays × map_width / tex_width ;
    - get_scenario_map_rect, map_to_wcoord et find_reinforcement_loc, lus dans le désassemblage ;
    - angle_to_degrees, en entiers seuls.
    Ils arrivent par place_reinforcements dans Game::do_frame, après les scripts. place_army choisit le bord de
    carte avec check_edge et donne leurs unités propres aux cartes Nouveau Monde et Napoléon. Les armées de la
    merveille 0x211 arrivent à l'époque civique voulue.
  - Le point de départ d'un camp est sa capitale ; les cartes du portage n'ont pas les positions de départ
    du Setup.
- Retour de bataille : `ctw_read_battle` lit maintenant :
  - les merveilles détruites : commencées pendant la bataille (Leader +0x6d84, posé par produce_building de l'IA)
    et tenues par personne à la fin ;
  - les villes liées aux territoires, sauf celles des barbares.
- Correction : `CtwGame::map_id` était le nom du fichier. C'est le `name` de la racine (« Napoleon », « The New
  World »), que les scripts comparent via get_ctw_campaign().
- Vérifications :
  - `ron-ctw-check --attack --actions` sur les graines 2, 3, 7, 11, 42, 77, 99 et 123 : toutes les campagnes
    rejouées à l'identique ;
  - `--tactical 3 --fast-reinforce` (graine 7) : renforts placés sur cartes générées et scénarios (montenotte,
    lodi, mantua, yucatan, mexico), les cinq campagnes identiques au rejeu.
- Restent :
  - barges de transport pour une armée qui entre sur l'eau : faites le 2026-12-11 (voir l'entrée suivante) ;
  - avions ;
  - bit conquest_wonders (+0x6d74) jamais posé ;
  - popup Talleyrand à trois boutons ;
  - carte 3D : non portée, par choix ; la carte 2D n'enlève aucune règle.

### 2026-12-11 — Conquête du monde (CtW) : barges des armées sur l'eau

- `ctw_editor_add_unit` (ScenarioEditor::add_unit @99c750, lu dans le désassemblage) : une unité terrestre posée sur
  l'eau, pour un chef qui peut transporter (LeaderData::can_transport ; le bit 2 du sémaphore de l'éditeur n'est
  jamais posé ici), arrive dans sa propre barge :
  - type : current_upgrade de TRANSPORTBARGE (0x140), ou de MERCHANTFLEET (0x13e) pour une caravane ;
  - place : find_nearby_spot du type de la barge, rayon fixe 0xc00 ;
  - l'unité est créée au même point et entre dans la barge (go_inside) ; une caravane passe son enregistrement à
    la barge ;
  - seules les barges entrent dans le groupe ; pas de push_group ni de déplacement (place_army leur donne l'ordre
    attaquer-vers).
- Vérifications :
  - `ron-ctw-check --setup 7 --play 400 --tactical 3 --fast-reinforce --attack --actions` : dans mexico.scx,
    l'armée qui entre sur l'eau (0@59,15) arrive maintenant (placed 1 of 1, arrived 1) ; les cinq campagnes
    identiques au rejeu ;
  - `--attack --actions` sur les graines 2, 3, 11, 42, 77, 99 et 123 : toutes les campagnes identiques au rejeu.
- Restent pour CtW : avions des armées (aérodrome / porte-avions de add_unit), bit conquest_wonders (+0x6d74),
  popup Talleyrand, héros CtW.

### 2026-12-11 — Conquête du monde (CtW) : avions, merveilles de conquête, Talleyrand, héros

- Avions des armées (`ctw_editor_add_unit`, ScenarioEditor::add_unit) :
  - un seul appareil par ajout, rangé dans sa base : silo pour un missile, porte-avions pour un chasseur-bombardier,
    sinon aérodrome ;
  - conditions : base active du joueur et place libre (num_aircraft_here < limite) ;
  - un hélicoptère reçoit un ordre de mitraillage et une altitude (sol + 1000).
- Bit conquest_wonders (+0x6d74) :
  - posé par `ctw_setup_scenario_leader` (setup_scenario_leader @795f50 + setup_scenario_wonders @796040), appelé
    depuis leader_init_techs ;
  - flags2 posé au même endroit : 0x80 nomade (supporters, map_style), 0x1000 pas de héros de gouvernement,
    0x40 barbare ;
  - has_wonder rend 2 une fois l'âge civique ctw_wonder_min_civics atteint ;
  - effets : notice 45 (« Advances in civics have activated your Wonder powers. ») ; Liberté (technologies
    d'unités) ; Fort Rouge (améliorations gratuites) ; Cité interdite dans game_retake_capital ;
  - poser la merveille efface le bit ;
  - correction : le soin de garnison du Fort Rouge teste maintenant has_wonder == 2, comme l'original.
- Popup Talleyrand (carte 0x23) :
  - textes et boutons (Ally / Pick a fight! / Cancel) selon la posture ;
  - CtwPopup::buttons ; CtwWin affiche les libellés ;
  - résultats identiques à la table de l'original.
- Héros CtW :
  - soin à unit_heal_rate[0] ;
  - alerte 2683 « en danger » (PV < 70 %, au plus toutes les 0x78 images, horodatage +0x200) ;
  - événement 46 quand il quitte la bataille (texte 0x11e68, popup modale).
- Divers :
  - noms de villes tirés de la campagne (get_city_name) ;
  - city_name_mark sauvé dans le journal CtW, lecture compatible avec les anciens journaux ;
  - cartes grand penseur : remise ctw_great_thinker_discount sur le coût des âges, ctw_great_thinker_time sur la
    durée de formation.
- ron-ctw-check :
  - options `--hero-test`, `--talleyrand-test` et RON_CTW_FRAMES ;
  - flags2 et merveilles affichés pour chaque chef.
- Vérifications :
  - `--setup N --play 400 --tactical 3 --fast-reinforce --attack --actions` sur les graines 2, 3, 7, 11, 42, 77, 99
    et 123 : les cinq campagnes identiques au rejeu partout ;
  - la graine 3 sortait avec « stuck (step_ai 1 next_tribe 0) » dans The New World : corrigé le 2026-12-11 (voir
    l'entrée « Blocage du choix 7 » du journal) ;
  - Alexandre et Napoléon avec `--tactical 2 --attack --actions --hero-test --talleyrand-test` : campagnes
    identiques au rejeu ; le héros guérit (202 → 182) ; alerte et sortie relevées ; Talleyrand conforme.
- Non exercés par les tests : la notice 45 et le chemin des avions (les listes ARMIES n'ont pas d'avions).
- Restent :
  - (pointeurs d'aide et ConquestStartWin faits le 2026-12-12 : voir l'entrée « Bulles d'aide » du journal) ;
  - (blocage de la graine 3 et TODO(handicap) soldés le 2026-12-11.)

### 2026-12-11 — Handicap, stats de vitesse synchronisées, chronologie des batailles

- Handicap (`engine/sim/econ_income.cpp`) : `get_handicap` complet (LeaderData::get_handicap @6da740) :
  - en multijoueur, data[0] de l'entrée `handicaps` du lobby ;
  - en solo, l'index est décalé selon la difficulté : +10 (très facile) et +5 (facile) pour les humains, +10
    (difficile) et +16 (très difficile) pour l'ordinateur ;
  - `get_gather_handicap` et le territoire l'utilisent (l'ancien `get_handicap_mp` de territory.cpp est retiré).
- `train_time` (ObjectData::train_time @6508c0) : les deux TODO(handicap) sont soldés :
  - en multijoueur, ×(200 - handicap) / 200 sur la formation des unités et sur la recherche ;
  - Président (0x163) près du producteur : / (thepresident_unit_build_speed + 100).
- Stats de vitesse synchronisées, comme l'original :
  - nouvelle commande PLAYER_SPEED (opcode 79 = 'O', CommandManager::issue_player_speed @943100) ;
  - huit compteurs u8 (`_playerSpeed`, Player::accum_*), envoyés quand frame & 7 == siège local, puis remis à zéro ;
  - CommandPackage::process_player_speed @943730 les ajoute à `Game::player_speed` (par chef, sauvé dans
    l'instantané) ;
  - AchieveWin onglet 6 affiche les totaux synchronisés de chaque joueur, et non plus seulement ceux du joueur local.
- Seuil du zoom confirmé (Game::do_frame : niveaux 5 et 6 = zoomé ; ScenarioFuncSet::is_zoomed_in teste > 5).
- Chronologie (`leader_process_event_frame`, Leader::process_event_frame @6ec180, étape 18 de do_frame) :
  - toutes les 50 images : totaux et moyennes lissées ×100 (u16) des morts, victimes, coups portés et reçus ;
  - bataille gagnée ou perdue quand (âge + 1) × 125 ≤ morts + victimes, avec un écart d'au moins âge × 10 + 20 et
    au plus une bataille toutes les 1800 images ;
  - nouvel événement 47 (Achieve::add_event) : batailles (0 / 1), explosion nucléaire (7, Ammo::do_damage),
    minuteries de victoire des merveilles et du territoire (8 / 9, GameDaemon::process_victory) ;
  - la chronologie d'AchieveWin affiche ces icônes.
- Musique : l'humeur du JukeBox suit les combats du joueur local (`leader_music_mood`, la partie JukeBox de
  process_event_frame : économique sous 300, victoire / défaite au-delà de 600 selon coups portés - reçus et le
  score ±200).
- Correction : Object::do_damage ajoutait aussi les coups au compteur +0xa5c de la cible ; l'original met ceux-ci
  dans +0xa5e (coups reçus, `hits_taken_current_frame`). Ces compteurs n'étaient jamais remis à zéro : c'est fait par
  process_event_frame.
- `ron-sim` affiche en fin de partie les événements 47 et les totaux de bataille de chaque chef.
- Vérifications :
  - europe f3000 `4cf6f800a9f7828a` identique à HEAD 8a61630 avant les compteurs de bataille (handicap et stats de
    vitesse sans effet en solo) ; cegeneral3 `7ec7410a2afabfb9` inchangé ;
  - tut1 avec 30 hoplites contre 30 (`--spawn`) : défaite de Boadicée et victoire de Rome à f200 ; instantané à
    f150 en pleine bataille identique ; déterminisme OK ;
  - cemicrowars, 40 fusiliers contre 40 : pic de 442 sous le seuil de 750 de l'âge 5, donc pas d'événement,
    conforme à la formule ;
  - ronmap : l'onglet Vitesse affiche 44 % zoomé (400 images sur 900) ; sauvegarde à f880 rechargée par
    instantané et par rejeu : 45 % dans les deux cas ;
  - les empreintes changent à partir de ce lot (nouveaux champs du Leader parcourus, +0xa5e séparé) : europe f9000
    `17fd6c199710545d`.

### 2026-12-11 — CtW : blocage du choix 7 (armées restées chez un ancien vassal)

- Cause du blocage de la graine 3 (campagne des Hollandais, The New World, round 11) : l'Espagne, vassale du joueur,
  se libère au round 9 (ConquestLeader::set_not_vassal @79fed0). Pour le joueur, l'original ne fait reculer aucune
  armée (retreat est sauté) et laisse le choix 7 (dissoudre une armée) régler le surplus. Mais les trois armées du
  joueur étaient toutes sur des nœuds espagnols, et la case 7 de ConquestWin::on_left_click n'accepte qu'un nœud du
  joueur (ou de ses vassaux) : aucun clic n'est valable (erreur 0x323c), la phase IA reste en pause (step_ai 1,
  next_tribe 0). Le port était fidèle : le blocage est un bug de l'original. Les appelants de retreat (Callers,
  `re/calltrees/ctw_retreat_callers.txt`) confirment que rien d'autre ne rapatrie ces armées.
- Correctif (`ctw_player_remove_army`, `engine/sim/ctw_turn.cpp`) : la règle de l'original est gardée ; seulement
  quand aucune armée du joueur n'est sur ses propres nœuds, un nœud portant une de ses armées est aussi accepté.
- ron-ctw-check : le message « stuck » donne aussi picking, nuke_effect, round, armées et nœuds ; sous CTW_LOG, un
  choix 1 / 7 qu'aucun nœud n'accepte est signalé avec l'emplacement des armées du joueur.
- Vérifications : `--setup N --play 400 --tactical 3 --fast-reinforce --attack --actions` sur les graines 2, 3, 7,
  11, 42, 77, 99 et 123 : 5 campagnes sur 5 identiques au rejeu partout, aucun blocage (The New World de la graine 3
  va au bout : 18 rounds, 7 batailles) ; Alexandre et Napoléon avec `--tactical 2 --attack --actions --hero-test
  --talleyrand-test` : identiques au rejeu, héros 202 → 182.

### 2026-12-12 — CtW : bulles d'aide, fenêtre « Objectifs de la bataille », tribut des alliés

- Bulles d'aide de la carte (ConquestWin::check_help_pointers / show_help_pointer, `apps/shared/ctw_win.cpp`) :
  - les 22 entrées CONQUESTHELPPOINTER de conquest.xml (rang = bit de `help_pointers_shown`, ConquestGame
    +0x5dc), textes par l'aide du jeu ; une seule bulle à la fois, croix pour fermer, case « Afficher les
    conseils » (préférence `opt.show_hints`, 1 par défaut) ; le bit est posé même conseils coupés ;
  - au début du tour du joueur, dans l'ordre de l'original : vassal 19 / 20 (Pacte de Varsovie), allié 17, armée
    0, espionnage 21, dépôt 2, ressource rare 14, capitale ennemie 3, négociation 4, carte 5, infrastructure 6 / 7 ;
  - sur événement : début 1 et barbares 10 sur « Attaque ! », mouvement 13 et soutien 12 au milieu des flèches,
    survol d'une carte : merveille 15 ($NUM0 = ctw_wonder_min_civics), stratégique 9, tactique 8. La bulle 11
    (TRIBUTE) n'a aucun déclencheur dans l'exe ;
  - `help_pointers_shown` est gardé dans le journal (second nombre de la ligne « prefs », facultatif à la
    lecture) et rétabli par le rejeu.
- Tribut des alliés (`ctw_battle_start_tribute`, `engine/sim/ctw_battle.cpp`) : au début d'une bataille avec un ou
  deux alliés punks, chacun verse ctw_ally_failure_comp au joueur (CtwBattle::ally_tribute) ; appelé après
  ctw_setup_battle dans l'attaque, la défense contre une invasion et l'espionnage.
- Fenêtre « Objectifs de la bataille » (ConquestStartWin, `apps/shared/ctw_battle_win.*`) : ouverte avant la
  première image de la bataille (la partie attend), puis de nouveau par OPTION_OBJECTIVES (93 ; hors CtW, la
  fenêtre des objectifs du scénario) :
  - les deux camps (renforts, alliés, cartes bonus jouées), le titre et la description du style (Introduction)
    ou le conseil du script (Plus d'informations), « Commencer » ou « Fermer » ;
  - avant elle, la notice du tribut des alliés (0x3048 / 0x305c) ;
  - en la fermant, la bulle sur le héros (bit 18, 0x689c) ou, une fois celle-là vue, sur un général spécial
    d'une carte (bit 16, 0x68b0) ; la bulle suit l'unité.
- Écarts : dessin à plat (pas l'art CtW) ; distances des bulles en coordonnées de carte ; lock_scroll ignoré ;
  l'original repaie le tribut des alliés à chaque réouverture de la fenêtre (bug non repris).
- Tests d'instantané : `RON_CTW_TEST=attack` (bulle 1 sur « Attaque ! »), `battle` (la fenêtre au début de la
  bataille), `battle-pointer` (fenêtre fermée, bulle du héros).
- Vérifications : instantanés des campagnes 0 à 3 (bulles armée, vassal, début), fenêtre de la campagne 0
  (Samnite War, en français), bulles d'Alexandre et de Napoléon ; régression ron-ctw-check `--setup N --play 400 --tactical 3
  --fast-reinforce --attack --actions` sur les graines 2, 3, 7, 11, 42, 77, 99 et 123 : 5 campagnes sur 5
  identiques au rejeu, aucun blocage ; Alexandre et Napoléon (`--hero-test --talleyrand-test`) identiques au
  rejeu, héros 202 → 182.

### 2026-12-12 — Rendu : faces des unités (coques, boucliers, roues troués)

- Symptôme : bateaux et canons « troués » en jeu (coque de la trirème invisible, frégate creuse, affût du canon
  absent), alors que le visualiseur les montrait entiers.
- Cause : les unités et les projectiles étaient dessinés avec le culling inversé (`flip_cull`), pour compenser la
  base miroir scale(s, -s, s) de GuyOut::draw. Or D3D fait le culling en espace écran, quelle que soit la matrice
  monde : l'original applique CULL CCW tel quel, comme le port le faisait déjà pour les drapeaux (même base) et les
  bâtiments. Inversé, on voyait la face intérieure : invisible sur un modèle fermé (fantassin), mais les maillages
  ouverts (coques, bouclier et roues du canon) perdaient leurs faces extérieures.
- Correctif (`apps/shared/game.cpp`) : plus d'inversion pour les unités (drawUnitGraphic…) ni pour les projectiles.
- Vérifications : instantanés de tut1 avec frégate, galion, ironclad, trirème, cuirassé et canon sur l'eau et sur la
  plage (coques, rames et affût présents) ; bataille de Napoléon (soldats, chevaux, canons, bâtiments corrects).
- Reste vu au passage : un liseré de couleur d'équipe au bord des zones transparentes, visible seulement de très
  près (filtrage bilinéaire de l'alpha, que le test alpha × 4 de Unit Blend laisse passer).

### 2026-12-12 — Mise à jour depuis les releases GitHub, version 1.0.0

- `apps/shared/updater.*` : au premier passage dans le menu, un fil en arrière-plan lit la dernière release de
  VHSMODDING/OpenRiseOfNations (`api.github.com/.../releases/latest`) avec curl (fourni par macOS et Windows 10+ ;
  sous Windows lancé sans fenêtre console). Le tag est lu à partir de son premier chiffre (`v1.2.0` → 1.2.0) et
  comparé, nombre par nombre, à la version de l'app.
- Si la release est plus récente, le menu principal propose : **Download** (ouvre dans le navigateur le `.dmg` de
  la release sur Mac, le zip contenant « windows » sous Windows, sinon la page de la release), **Later**, **Skip
  this version** (pref `SkippedUpdate`). Pref `CheckUpdates=0` ou `RON_NO_UPDATE_CHECK` coupent la vérification ;
  `RON_UPDATE_API` pointe vers un autre dépôt pour les tests.
- La version de l'app vient du fichier `VERSION` (passé en `-DRON_VERSION` par `build-mac.sh` et `build-sdl.sh`),
  affichée en bas à droite du menu principal. `VERSION` passe à 1.0.0.
- `open_url` ajouté à la couche plateforme (NSWorkspace sur Mac, SDL_OpenURL pour SDL).
- Pour qu'une release soit proposée, ses fichiers doivent s'appeler `OpenRiseOfNations-<version>.dmg` et
  `OpenRiseOfNations-windows.zip` (noms que produisent `package-mac.sh` et la CI Windows).
- Vérifications : comparaison de versions (0.1.1 < 1.0.0, 1.10.0 > 1.9.2, v1.0 < 1.0.1) ; dépôt sans release :
  rien de proposé ; release réelle d'un autre dépôt (RON_UPDATE_API) : version, page et `.dmg` bien trouvés, et
  rien de proposé quand l'app est plus récente.

### 2026-12-12 — Écran de configuration : les listes ne s'ouvraient pas au clic

- Symptôme : impossible de changer de nation (ni de couleur, difficulté, équipe, règle) à la souris ; seul le clic
  droit (valeur suivante) marchait.
- Cause (`FrontEnd::mouseDown_clicks`) : les identifiants de l'écran de configuration (cases kSetupCell 1000+,
  entrées de liste 6000+) dépassent kRow (100) : l'appui était pris pour un clic de ligne de liste de cartes
  (`_pressed` remis à kNone), et le relâchement ne faisait plus rien. L'écran de configuration s'arrête maintenant
  après avoir noté l'appui.
- Test : `RON_MENU_CLICKS="x,y;x,y"` (clics gauches aux points du canevas 1024 × 768 avant l'instantané du menu) ;
  `--menu setup` avec `RON_MENU_CLICKS="300,69;300,173"` ouvre la liste des nations puis choisit les Grecs.

### 2026-12-12 — Barre de mise à jour, installation automatique, ligne de crédits

- Menu principal : une barre bleue (style des boutons du jeu) au-dessus du dossier du jeu affiche l'état de la
  vérification : « Recherche de mises à jour v1.0.0 », « Jeu à jour v1.0.0 », « Mise à jour disponible vX »,
  « Mises à jour indisponibles v1.0.0 » (en anglais hors installation française), sans tiret long ni consigne : avec
  une mise à jour, la barre s'illumine en boucle (bouton allumé et voile chaud pulsé, sin(4 t)). Un dépôt
  sans release compte comme à jour. La version n'est plus écrite à part.
- Clic sur la barre (ou « Installer » dans la fenêtre du démarrage) : `updater::start_install` télécharge le
  fichier de la release (curl), puis un script attend que l'app se ferme, met la nouvelle version à sa place et la
  relance :
  - macOS : monte le `.dmg`, copie l'app (ditto) sur le bundle en cours, retire la quarantaine, démonte, `open` ;
    en cas d'échec, ouvre la page de la release ;
  - Windows : script PowerShell (sans fenêtre) : Wait-Process, Expand-Archive du zip sur le dossier de l'exe,
    relance de l'exe ;
  - hors app empaquetée (build de développement), le téléchargement s'ouvre dans le navigateur.
- Ligne « Open Rise Of Nations by VHSModding & ben-wright-1 » en bas du menu principal.
- Test : `RON_UPDATE_WAIT=1` (la vérification répond avant l'instantané) : barre « Jeu à jour v1.0.0 » sur le
  dépôt, « Mise à jour disponible v3.4.22 » avec `RON_UPDATE_API` sur une release de SDL ; installation macOS
  testée de bout en bout avec une fausse app dans un .dmg (bundle remplacé, nouvelle version lancée, image
  démontée). Le chemin Windows n'est pas testé (pas de PC Windows).

### 2026-12-12 — Population jusqu'à 600 (ajout du port)

- Le combo Population propose, après les six valeurs de rules.xml (50 à 200), 250, 300, 400, 500 et 600
  (`kExtraPopLimits`, `engine/sim/production.hpp`), en GameInfo.pop_limit 6 à 10. Les tables de règles gardent les
  six entrées du fichier (comparées à l'image mémoire de l'original) : `pop_limit_value` lit la catégorie puis la
  liste du port ; `game_pop_limit`, `calc_pop_cap` et l'IA (ai_create) passent tous par elle.
- Comme dans l'original, le combo n'est réglable qu'en Règles du jeu personnalisées (grisé sous Standard). Les
  parties existantes (indices 0 à 5) ne changent pas.

### 2026-12-12 — Fenêtre LoadWin (Charger un scénario / Charger une partie)

- Vérifié dans le binaire : l'écran « liste de cartes » du port n'existe pas dans l'original. « Load a Scenario »
  (ScenarioRead::load_scenario_screen) et « Load Saved Game » (LoadGame::load_game_screen) ouvrent LoadWin, une
  fenêtre de fichiers. Décompilation : `re/jobs/loadwin*.txt` (exec, fill_listbox, on_redraw,
  on_listbox_entry_redraw, on_button_redraw, on_button_clicked, update_visibility).
- Port (`FrontEnd::fillLoadWin` / `drawLoadWin` / `loadWinOpen` / `loadWinDelete`) d'après interface.xml LOADWIN
  (533 x 608, centrée) :
  - ruban `ribbon_*` (TEX_WRAPPER_4) et titre en police 18 : loc 0xf578 « Charger le scénario », loc 62000
    « Charger partie enregistrée » ;
  - voile sombre sur `main`, IFACEBORDER `border`, barre `button_border_*` ;
  - liste `files` : dossiers d'abord (#ICON83 + nom, en gras, blanc), puis fichiers sans extension
    (WASH_GREEN 0x93CF84, lu dans .data de l'exe), « .. » affiché #ICON82 + nom du dossier courant ;
    sélection en aplat (vert pour un fichier, blanc pour un dossier) et texte noir ; rien de sélectionné à
    l'ouverture ;
  - champ `edit` avec le nom sélectionné ; boutons `large_button_*` en ALPHAHIGHLIGHT gris 0x80 / 0xa0 au survol,
    troisième ligne de la texture et texte décalé de 2 px quand enfoncé ou désactivé, police 16 ; Charger et
    Suppr. désactivés sans sélection (update_visibility).
- Dossier de départ : `scenario/Custom` de l'installation (pref de l'original), extension .scx ; les parties :
  le dossier des sauvegardes du port (.ronsave, les plus récentes d'abord). « .. » ne remonte pas au-dessus de
  l'installation (ou du dossier des sauvegardes). Double clic ou Charger : un dossier s'ouvre dans la liste, un
  scénario ouvre l'écran de configuration, une partie se charge. Suppr. (ou la touche Suppr.) efface le fichier
  après confirmation.
- Test (instantanés, `RON_MENU_CLICKS`) : liste de Custom, entrée dans « europe », sélection de europe.scx,
  Charger → configuration avec Scénario : Europe ; fenêtre « Charger partie enregistrée » vide. Compilation
  MinGW de frontend.cpp sans erreur.

### 2026-12-12 : Réglages, scripts, combat, victoires et sauvegardes

L’examen du code et les reproductions ciblées ont confirmé des réglages de salon partiellement transmis,
des ordres de scénario sans effet, des contributions de garnison absentes, des tirs de défense incomplets,
des fins de partie non déclenchées et un état temporaire omis des sauvegardes. Ces défauts sont corrigés.

Les difficultés individuelles prennent désormais le pas sur le réglage global, y compris pour les bonus
économiques. La valeur zéro est conservée à l’ouverture de la configuration. Les équipes sont stockées
avec les indices attendus par le moteur, le nombre de participants et de camps est calculé au chargement,
et le mode multijoueur est positionné avant celui-ci. Le choix de la cible suit l’ordre réel des départs
sur les cartes générées. Les relations d’équipe après le début de la partie suivent la diplomatie.

Les fonctions de scénario pour les patrouilles, attaques au sol et aériennes, transferts d’avions, missiles,
pouvoirs des généraux, garnisons et sorties appellent les actions du moteur. Les unités réservées au
scénario acceptent ces ordres pendant l’appel et retrouvent ensuite leur protection contre les commandes
ordinaires. Les fonctions concernées ne se contentent plus de retourner une réussite sans action.

Le ciblage aérien utilise le modèle de vol pour distinguer l’approche basse. Les bâtiments de défense
émettent leurs projectiles aux événements de leurs animations, après déploiement et avec vérification
de la cible et de la portée. Les occupants éligibles augmentent les tirs des garnisons ; ils contribuent
à la résistance à la capture, et les villes occupées sont reconnues lors de l’évaluation des cibles.

L’alliance générale déclenche la vérification de fin de partie. Les modes au score utilisent le score
collectif. La victoire économique utilise le revenu moyen des cinq ressources hors connaissance,
avec les arrondis et la moyenne collective du jeu d’origine. Les chaises musicales éliminent les
scores les plus faibles à l’intervalle prévu en préservant les égalités, selon les équipes présentes.

Les régions explorées sont mémorisées. Un explorateur autorisé à traverser peut choisir une côte sûre
d’une autre région accessible par la même mer. Une barge sans ordre retrouve une destination liée à
son armée ou à une ville amie. Cette reprise ne remplace pas les ordres et chemins déjà présents.
La cadence stratégique est bornée pour éviter une division par zéro avec un réglage invalide.

Le checksum LAN utilise une empreinte portable commune avec `ron-sim` : ressources, technologies,
dégâts, production, diplomatie, variables des scripts, objectifs des armées et réglages participent
au contrôle. Aucun pointeur ni octet de remplissage des structures n’entre dans cette empreinte.
Le protocole passe à 9 ; tous les participants doivent utiliser la même version.

Les instantanés conservent le Cannon Time actif et les horodatages d’alertes. Leur empreinte inclut une
révision explicite du schéma, en plus des tailles de structures. Le rejeu de secours s’arrête avec une
erreur si la partie se termine avant la frame demandée ; l’application transmet cet échec au lieu de
rester bloquée ou d’annoncer un chargement réussi. Les emplacements forcés hors limites sont rejetés.

Les récompenses fixes « Eureka » et « Oil Economic Boom » sont résolues dans les campagnes. Les espaces
restants après substitution sont retirés ; le pétrole est reconnu comme récompense fixe sans ajouter
une carte ni un tirage au paquet aléatoire.

Validation : reconstruction du moteur et de l’application Metal ; 31 vérifications d’intégration dans
`apps/regression/main.cpp`, compilées en `build/ron-regression` par `build-mac.sh` ; 156 scénarios sur
300 frames avec deux exécutions identiques ; tutoriel 5 Trial sur 20000 frames, difficulté 4, sans échec
de script et avec empreintes identiques ; 169312 lignes de dégâts identiques à la référence JavaScript ;
exemples de production et d’économie identiques aux références. Les cinq campagnes parcourues jusqu’à
30 tours conservent un journal rejouable et n’affichent plus les deux avertissements de récompenses.
Les résultats tactiques de cet outil de campagne restent simulés.

Deux processus LAN sur la boucle locale restent synchronisés sur 600 frames. La même sauvegarde est
ensuite reprise par instantané et par rejeu jusqu’à la frame 900 : même checksum `b8fcf8c5`, même état
aléatoire et 120 commandes des deux côtés. Vérification syntaxique MinGW des modules ciblés sans erreur.
Le test sur un véritable PC Windows et la comparaison avec des parties enregistrées du jeu d’origine
restent nécessaires. Aucun paquet de distribution n’est produit pendant cette correction.

### 2026-12-12 — Menus : écrans d'origine à la place des panneaux du port

Objectif : n'afficher que les fenêtres du jeu. Seules exceptions conservées, obligatoires pour le port : la
barre de mise à jour et la barre du dossier du jeu du menu principal.

- « Apprendre à jouer » : port de TutorialWin (interface.xml TUTORIALWIN, scenario/tutorial.xml localisé). Ruban
  du titre, ruban « #n titre (année) », boutons avec médailles d'âge et coches, encadré des points abordés,
  crochets et libellés de difficulté, frise des années (curseur, plaque), Retour. Le survol choisit le scénario,
  le clic le lance. Une victoire est retenue (préférence `ScenarioWon.<campagne>.<id>`) et coche le bouton.
  `apps/shared/tutorialwin.*`, crochet de victoire dans `game.cpp`.
- Popups : mise en page de BasePop::calculate_dimensions / exec (largeur 350, marge 15, espacement 6, texte
  aligné à gauche, boutons de hauteur 7/4 de la police, fond draw_scroll teinté noir, pas de voile plein écran).
  La confirmation de sortie utilise les chaînes du jeu (loc 0x1183c, 0x11828, 0x11850).
- À propos : port d'AboutBox (aboutbox.xml localisé) : fond parchemin, cadre misc, titre (loc 0x1336c),
  « Version : » + version, texte légal, logo Skybox, Crédits / Fermer.
- Steam Workshop : port de WorkshopWin + PaneModManager (workshopwin.xml) à la place de l'ancienne liste de mods :
  cadre, onglet « Mod Manager » (loc 0x139c0), fond noir alpha 0xd2, titres (loc 0x13ab0 / 0x13ac4 / 0x13ad8),
  listes ListBox2 (lignes de 20 px, barre de défilement de 24 px), séparateurs, boutons du volet (rangée 3 si
  appuyé ou grisé), grand bouton « Retour au Menu Principal » / « Recharger les actifs » (loc 0x13b00 / 0x13aec).
  Couleurs des mods comme on_listbox_entry_redraw (blanc / gris, jaune pour un mod à info.xml, rouge si
  inutilisable), suffixe « <LOCAL> » (loc 0x14078) pour le dossier local. Fichiers et tags Steam calculés comme
  ModPackage::buildCategory / calculateSteamTags, d'après les tables de l'exe (s_ModCategoryInfo @00c07ad0,
  s_SteamWorkshopTagNames @00c0667c, s_SteamWorkshopTagLinks @00c068d0). Préférences `ModsOrder` (priorité 1 en
  tête) et `ModsEnabled`. Désinscrire et Publier passent par Steam : grisés. Le choix du dossier de mods et la
  boîte « Mods actifs » inventés sont retirés.
- Outils : `re/tools/annotate-asm-intstr.mjs` (chaînes internes et loc dans un désassemblage), jobs
  `re/jobs/frontwins*.txt`, `re/jobs/listbox2.txt` ; crochets de capture `--menu about` et `RON_MENU_MOVE=x,y`.

Vérifié par captures 1024x768 (tutoriel, survol d'un scénario, popup de sortie, À propos, Workshop avant et
après un clic sur Activer). Supposition : la priorité 1 l'emporte sur les autres mods ; à confirmer dans
ModManager::calcFilePath.

### 2026-12-12 — Audit de l'état réel du portage

Vérifié en lançant les outils, pas seulement en relisant ce fichier.

- **Builds et tests : tout passe.** `build-mac.sh` OK (3 min 34, 103 avertissements, surtout des fonctions inutilisées
  de stb) ; `build-sdl.sh windows` OK (le .exe livré datait du 2026-12-04, reconstruit) ; `ron-regression` 31/31 ;
  `ron-check` 0 échec (seule l'erreur connue de sealbrown dans les données) ; `ron-script --parse-all` 365/365 ;
  `ron-ui-check` 0 échec ; europe 3000 images deux fois : empreintes identiques (5099b3a6c7181014).
- **Fonctions de script : 244 des 813 n'ont aucune implémentation** (569 faites, contre « 472 » annoncé dans
  `sim-implementation.md`, qui est périmé). 63 d'entre elles sont appelées par 150 des 365 scripts livrés,
  presque tous des batailles de la Conquête du monde (Alexandre 31, Guerre froide 45, Napoléon 30, Nouveau Monde 22).
  Les plus appelées : group_guard_order (143), special_forces_infiltrate (57), get_starting_loc_x / _y (41),
  get_attack_terr_str (39), general_ambush (31), ctw_change_objective_text (24), set_unit_craft (23),
  ctw_remove_objective (20), special_forces_sniper (15), num_decoys (10). Hors CtW : 4 appels (resource_selected dans
  tut5, num_civilian_units et get_starting_loc_* dans les bibliothèques). Le VM journalise l'appel et renvoie la valeur
  d'erreur : la bataille continue, mais l'ordre ou l'objectif scripté n'a pas lieu.
- **Écarts de simulation confirmés dans le code** (marqués TODO) : collisions des « pousseurs » non portées
  (`detect_boat_collision` ne pousse rien ; `resolve_block` ne cherche pas le bâtiment qui bloque) ; brouillage radar
  (`is_jammed`) jamais actif ; roquettes, torpilles et missiles sans trajectoire spline (durée de vol approchée) ;
  régénération des membres morts d'une escouade non portée ; attrition de territoire sous les rush rules (période 16)
  jamais appliquée (`construct.cpp`, `peace = ... && false`) et test des quais `check_enemy_adjacent` absent ;
  déclarations de guerre automatiques des styles d'équipes après les rush rules et provocations (taunts) absentes ;
  IA : think_scout et think_civilian_transport absents.
- **Menus encore absents** (réponse « pas encore disponible ») : QuickMatch, classements, GameSpy. Éditeurs
  (2026-12-12) : éditeur de scripts sans le débogueur ; éditeur de scénarios sans les modes Carte (nouvelle carte),
  Ressources, Diplomatie et Déclencheurs (sélection, scénario, nations, relief, unités et bâtiments faits). Écran de configuration :
  manquent la description du scénario, la version, Options / Inviter, le chat MP, les mods, les styles d'équipes autres
  que Diplomatie / Équipes perso et les préréglages 6/7/8/10/11. La ligne « l'interface est terminée » de « Reste à
  faire » ne vaut que pour l'interface en jeu.
- **Jamais vérifié** : aucune comparaison avec des parties ou replays du jeu d'origine (la fidélité bit à bit n'est
  mesurée que contre nos propres références JS) ; aucun test sur un vrai PC Windows ni en LAN Mac ↔ Windows réel.
- **Documentation** : environ 260 TODO dans le code, dont une partie périmée (ex. `groups.cpp` « units are never carried
  yet », `spells.hpp` « targeted spells are TODO », `combat_death.cpp` « aircraft are not simulated »,
  `econ_market.cpp` « no nukes are simulated ») ; `sim-implementation.md` n'a pas été mis à jour depuis le 2026-10-13.

### 2026-12-12 — Fonctions de script restantes

Les 244 fonctions sans implémentation relevées par l'audit sont portées (commit 46281c8 pour celles des scripts
livrés, puis ce lot pour le reste). Une comparaison statique de `bhs_builtin_table.inc` avec les `set_native` donne
813/813.

- Nouveau `engine/sim/script_funcs_more.cpp` :
  - familles at_least_* / less_than_* ; requêtes de leader (âge, difficulté, merveilles, caravanes, ressources rares,
    exploration, attaques / raids / capitale attaquée, joueurs humains et IA) ;
  - marché et diplomatie (achat / vente, tributs, offres et refus, guerre, visibilité) ;
  - objets : infiltrés, impliqués, file de production, ordres répétés, base, cibles, transport, changement de type,
    find_counter_unit (LeaderData::counter_unit reconstruit depuis l'assembleur), find_idle_* / find_inside_* ;
  - villes, groupes (group_id, num_in_group, select_group, unit_group_near*), emplacements de départ
    supplémentaires (MapConquest::check_starting_loc) ;
  - CtW (âge et tour d'attaque, paix / guerres, revenus et tours de tenue d'un territoire, liaisons maritimes,
    objectifs et leurs sons) ;
  - flèches courbes (start_screen_arrow, start_ping_arrow, add_arrow_point, draw_arrow_curve, couleur, épaisseur) ;
  - messages et avertissements, état de l'interface (souris, survol, pause, zoom, verrous, score) ;
  - fichiers XML du profil (file_*).
  - Couleurs nommées : valeurs RGBA des constantes de `basecolors.obj`.
- Ordres : group_waypoint / group_explore / group_patrol_order_queue, group_garrison_order (4 surcharges),
  unit_explore_order, air_unit_return_order, air_base_recall_order. Ajoutés aussi : militia_to_citizen, unit_craft,
  unit_max_craft, spy_bribe / spy_pilfer, create_missile_and_target_loc.
- get_mapstyle renvoie la clé de `map_styles[GameInfo::map_style]` (World+0x30). play_sound_to renvoie -1 comme
  l'original.
- Application :
  - select_object / select_group remplacent la sélection ;
  - ui_show_score / ui_hide_score affichent ou masquent le panneau de score ;
  - les flèches courbes sont dessinées en polylignes avec leur couleur et leur épaisseur ;
  - nouveaux rappels `select_objects` / `show_score` dans `script_view.hpp`.
- Instantané : schéma 4 (emplacements de départ supplémentaires, points des flèches).
- Vérifié :
  - `build-mac.sh` OK ; `ron-regression` 36/36 (nouveaux contrôles sur les seuils, les flèches, les verrous et les
    attaques) ; `ron-script --parse-all` 365/365 ;
  - europe 3000 images : auto-contrôle OK ;
  - `ron-ctw-check` sur les 4 campagnes (10 tours, attaques, 10 batailles tactiques) : 0 fonction non portée,
    0 erreur.

### 2026-12-12 — Rush rules, provocations, guerres des styles d'équipes, brouillage radar, pousseurs

- **Rush rules** :
  - une seule version de `Game::war_allowed` (celle de `ai_setup.cpp`) ; l'assembleur confirme que l'opérande DL est
    la valeur des rush rules (current_age ne touche pas EDX) ;
  - attrition de territoire toutes les 16 images tant que la guerre est interdite ; les quais testent l'anneau
    autour de leur emprise (`BuildTypeData::check_enemy_adjacent`, porté) ;
  - pas d'attaque au sol avant l'âge des rush rules (`can_attack_ground`) ;
  - pathfinder : +500 sur les cases des non-alliés avant la guerre, +5000 selon le style d'équipes (styles 0/8/11 :
    joueurs en paix ; style 2 : tout le monde sauf la cible et soi).
- **Guerres automatiques** : quand les rush rules finissent (r > 8), sous un style d'équipes verrouillé, chaque leader
  valide non neutre déclare la guerre à ceux avec qui il n'est ni allié ni en guerre. Le joueur reçoit
  « : Declare WAR! » (loc 0x5f64).
- **Provocations (taunts)** : nouveau `engine/sim/taunts.{hpp,cpp}` (Leader::receive_taunt / process_taunts /
  process_taunt, Taunts::check_for_order).
  - Un numéro tapé dans le chat devient « (Taunt N) texte » et le son est joué chez les destinataires.
  - La commande Chat transporte la requête (`type`) et le numéro (`x`).
  - Un allié IA répond 60 images plus tard (aide : tout de suite) : il envoie un tiers de la ressource demandée, ou
    « Please ask again later. » / « We do not have any … » ; « Do you need resources? » obtient la ressource la plus
    rare.
  - Les demandes de troupes, marine, aviation et économie, ainsi que rush, boom, attaque et défense, changent les
    poids wonder/ground/air/sea/infra/defense_mod et pers.raid.
  - Les accusés de réception (« Gotcha covered. »…) sont tirés au hasard par l'interface, comme l'original avec
    internal_random. Événement 48 côté application.
- **Brouillage radar** : liste Specials portée (init_special / close_special / find_special, 40 emplacements par
  leader, `Unit::special`).
  - Le drapeau leader 0x40000 (en guerre avec un leader qui a des forces spéciales) est recalculé chaque image dans
    Leaders::process_all.
  - `ObjectData::is_jammed` : les bâtiments anti-aériens brouillés ne tirent pas (build_masks 0x8000, le brouilleur
    est marqué NEW_JAM) et les unités anti-aériennes brouillées peuvent jouer DEFAULT au lieu de l'attaque
    (rnd(100) < jam_unit_radar_prob). Le son S_MISSFIRE_FROM_JAMMING n'est pas émis (aucun son localisé ne sort de
    la simulation).
- **Pousseurs** (navires, engins de siège, héros, chariots de ravitaillement) : `Unit::detect_boat_collision` porté
  avec Objects::find_units (mode cellules ou mode dense selon le nombre d'unités, même tregion). Chaque unité est une
  rangée de push_circles cercles le long de son cap. Un chevauchement bloque devant :
  - une unité armée, pour les pousseurs drapeau 0x10 ;
  - un non-allié ;
  - un emballable déballé ou en cours de déballage ;
  - une unité retranchée ;
  - un char.

  Sinon l'autre unité est poussée de min(chevauchement, 48) : à au moins 45° du cap si elle est au repos, et un
  pousseur bloque devant une unité en mouvement dans ±45°. `Unit::work` teste aussi les engins de siège (vslot
  0x10c). `resolve_block` traite le bâtiment qui bloque un point de passage :
  - le sien est marqué ;
  - un bâtiment ami ajoute agendas |= 2 ;
  - un bâtiment ennemi est attaqué en premier.
- Instantané : schéma 5 (provocations, liste Specials).
- `ron-regression` : 42/42, avec de nouveaux contrôles sur les provocations (ressources, priorités), le brouillage
  et les pousseurs.
  europe 3000 images : auto-contrôle OK.

### 2026-12-12 — Régénération des membres d'escouade

- `Unit::repair_damage` (@60de10) porté en entier dans `unit_repair_damage` (combat), partagé par les soins et les
  scripts. Le surplus de soin descend la chaîne uber ; arrivé à un membre mort, gardé en queue de chaîne, il le
  recrée :
  - find_free sur son emplacement, Unit::init (tirages de Guy::init_real), liens o_up / o_down restaurés ;
  - dégâts = points de vie / uber_size ; posture et unit_masks copiés ;
  - ordre de déplacement vers un emplacement proche, ou retour dans la même garnison ;
  - rafraîchissement du groupe (kill + add).

  Seulement hors combat ou en garnison. Les groupes de sélection et de raccourcis restent à l'interface.
- `insert_inside` et `find_any_building_at` exposés (production.hpp).
- `ron-regression` 43/43 (nouveau contrôle : un membre tué revient après un soin) ; europe 3000 images :
  auto-contrôle OK.

### 2026-12-12 — IA : transport des citoyens et exploration

- `Unit::think_civilian_transport` (@5f40d0) porté fidèlement ; il remplace l'approximation d'ai_unit.cpp :
  - garde de transport : niveau du leader 0x100/0x200/0x400 → 3/2/1, transport_type, can_transport, is_cargo ;
  - mode 1 (think_peasant) : citoyens IA sur leur territoire, au plus `city_num` citoyens transportés ;
  - choix de région par `Region::go_here` (@6810f0) : bit 1 région de ressources libre, bit 2/4 cités ennemies ;
  - mer commune 0x41..0x7e, pas de taille/50 (min 16), `Region::coast_here` (@681020),
    `WorldData::num_waterhalf` (@6b4db0) ;
  - score distance × danger ; ordre MOVE_TO ou EXPLORE_TO ; xport_peasants et reg_xport_peasants incrémentés.
- `think_peasant` raccordé : transport des citoyens IA (mode 1) en tête, puis, sans cité dans la région et hors
  des sites retenus par l'IA (ou après 6 images d'inactivité), `think_scout`. think_scout était déjà porté.
- Champs vérifiés dans le PDB (types_leaderdata) : +0x9c0 xport_peasants, +0x10de reg_xport_peasants,
  +0xfde reg_peasants, +0xa68 strategy.
- `ron-regression` 43/43 ; europe 3000 images : auto-contrôle OK ; ctw-check Alexander / Cold_War / Napoleon /
  New_World : code 0.

### 2026-12-12 — IA : repli vers les cités et caravanes (go_to_city)

- `Unit::go_to` (@5f7a50) et `Unit::go_to_city` (@5f79c0) portés (`unit_go_to`, `unit_go_to_city`, ai.hpp) :
  find_nearby_spot puis groupe d'une unité en action_move_to ; une cité à moins de 0x480 ne déclenche rien.
- think_attack étape 7 (combat-spec 2.3) : une unité IA hors de sa cité et hors armée se replie vers la cité de sa
  région au plus petit distance / danger (moitié si attaquée), en ATTACK_TO.
- do_trade : une caravane IA sans partenaire repart vers la cité suivante du leader de départ (MOVE_TO).
- `ron-regression` 43/43 ; europe 3000 images : auto-contrôle OK ; ctw-check des quatre cartes : code 0.

### 2026-12-12 — Splines des roquettes, torpilles et missiles

- `Spline::calc_from_dir` (@913960) et la chaîne derrière portés dans `engine/sim/spline.{hpp,cpp}` :
  - set_min_seg_length : carrés en float, sqrt en double ;
  - calc_spline : facteur 4.0, segments plafonnés à 4 × points ;
  - clamp_knots, generate_bspline, calc_bspline_basis (Cox–de Boor en float, ordre des opérations SSE du binaire) ;
  - tables fast_half_degree_to_cosine / sine et Point<float>::rotate (quaternion).
- Ammo::init : point de contrôle à 45° et attack_dist / 2 pour les tireurs au sol, ou au tangage et au cap de la
  première silhouette (guy 0) sinon ; vitesse UnitData::speed, proj_speed × ums ou ums × 150. Durée de vol = nombre de
  points ; traj 2 ; plus d'anticipation (lead) pour ces munitions.
- Ammo::inc_time : impact anticipé quand un point passe à moins de target_size (192 pour un bâtiment) et à moins de
  192 en z ; nouvelle trajectoire vers la cible toutes les 4 images (vitesse ums × 200).
- `Ammo::path` sérialisé (instantané : révision de schéma 6).
- combat-spec 4.8 / 4.9 / 4.18 mis à jour. `ron-regression` 46/46 (segments plafonnés et point final, impact anticipé
  d'un missile autoguidé) ; europe 3000 images : auto-contrôle OK ; ctw-check des quatre cartes : code 0.

### 2026-12-12 — Splines des missiles nucléaires et de croisière

- `Spline::calc_nuke_spline` (@913ad0) porté (`spline_calc_nuke`). Le générateur accepte des intervalles de nœuds
  pondérés (clamp_knots avec Spline +0x84 / +0x90) :
  - missile nucléaire : 12 points de contrôle (arc à +20000), 120 segments, intervalles 100 / 30 / 15 puis 10 ;
  - missile de croisière : un point par wcoord à sol + 250 (+750 en forêt, +1250 en montagne), segments = longueur
    / 96, intervalles 30.
- Ammo::init : durée de vol = points − 1, traj 2, plus d'anticipation (lead).
- `ron-regression` 48/48 ; europe 3000 images : auto-contrôle OK ; ctw-check des quatre cartes : code 0.

### 2026-12-12 — Nettoyage des TODO périmés, transport

- Vrais écarts corrigés :
  - `num_inside` (@646d50) sorti de l'espace anonyme des scripts et déclaré dans garrison.hpp. Il remplace le
    talon de groups.cpp (toujours 0 : un navire chargé ne prenait jamais le type de sa cargaison pour son point
    d'arrivée) et `has_passengers` (débarquement : les leurres comptent 0, les héros gouverneurs 1) ;
  - add_gather_order : un citoyen ne devient transportable qu'au niveau de transport civil
    (transport_type ≤ niveau, can_ever_transport) ; le port acceptait tout niveau ≥ 1 ;
  - Leader::check_transport (techs.cpp) : can_ever_transport au lieu de « toute unité terrestre ».
- Commentaires périmés mis à jour : rush_rules, Unit::think (combat → économie → IA), think_economy.
- docs/sim-implementation.md : note d'état en tête (les listes « Stubbed » sont historiques) ; nombre de
  fonctions de script, IA, splines et transports corrigés.
- `ron-regression` 48/48 ; europe 3000 images : auto-contrôle OK ; ctw-check des quatre cartes : code 0.

### 2026-12-12 — Builds finaux et reliquat

- `build-mac.sh` : code 0 (avertissements existants seulement) ; build Windows (`build-sdl.sh windows`) : code 0,
  `build/windows/OpenRiseOfNations.exe`. Rien n'est poussé.
- Reste à faire, hors LAN (à tester sur un vrai PC Windows) :
  - tourelles : restrictions de pivot (GraphicPieces.pivot_restrictions), Guy::set_all_pivots / reset_pivots et
    décalages de bouche (GraphicPieces::get_position, poses aux images d'événement). Le décalage change le point de
    départ, donc la durée de vol des projectiles. Chantier à part (données d'art, pose.cpp) ;
  - menus absents (QuickMatch, classements, GameSpy, éléments de l'écran de configuration) ; parties des éditeurs
    absentes (débogueur de scripts ; modes Carte, Ressources, Diplomatie, Déclencheurs de l'éditeur de scénarios) ;
  - marqueurs TODO restants dans le code (aviation, sorts ciblés, routes de caravanes, falaises…), chacun avec sa
    référence de spec.

### 2026-12-12 — Logo du projet remis, vieux paquets supprimés

- Le `.app` lancé pour vérifier le jeu était un vieux paquet (v0.1.1 du 3 décembre), d'où l'absence de la barre de
  mise à jour et de la ligne de crédit. Le `.app` est régénéré depuis `build/ronmap` (`SKIP_BUILD=1 package-mac.sh`)
  et les vieux fichiers sont supprimés de `build/` (dmg 0.1.1, zip Windows du 30 novembre, `ron-ctw-check-dbg`).
- Le logo du projet (`menu-logo.png`) redevient le logo par défaut du menu principal ; `RON_EE_LOGO=1` affiche le logo
  EE du jeu (`frontend.cpp` loadMenuLogo, docs/ui-port.md). Capture vérifiée : logo « Open », barre « v1.0.0 »,
  crédit « Open Rise Of Nations by VHSModding & ben-wright-1 ».

### 2026-12-12 — Tourelles (pivots et bouches de tir)

- Données : `AnimSource::pivot_count / pivot_limits` (RESTRICTION de unit_graphics.xml par nom GRAPH, dernière entrée
  du nœud) et `attach_pos` (table AttachPos de `GraphicPieces::init_position` : nœud d'attache posé à `image·67` ms,
  angle 0, relatif à son pivot pour les nœuds de munition). Pose par `pose_model`, arrondie au 1/1024 d'unité modèle
  pour que Mac et Windows construisent la même table (la pose passe par libm).
- Simulation (guys.cpp) : `gpiece_type`, `piece_position` (get_position @90b750, rotation par les tables de
  demi-degrés et `Matrix<float>::fill`), `guy_reset_pivots` (@5d8a80) et `guy_set_all_pivots` (@5d8bc0). Branché dans
  `Guy::init_real` (reset_pivots(1), guy_flags 0x100), `Guy::move` (cas hold_attack), `Unit::set_attack` (renvoie le
  résultat du dernier guy : `fight` ne tourne plus la coque quand les tourelles atteignent la cible),
  `Unit::move_step` (tir en mouvement, abandon de la cible sans pivot), `find_melee_target` (reset_pivots(0)).
- Tirs : `guy_execute_events` attend que le pivot soit aligné (bit `node_flags`) et part de la bouche
  (`get_position` du nœud de l'événement, décalage tronqué ajouté à x/y/z).
- combat-spec 4.17 (points 4 et 5) et 4.18 mis à jour ; `ron-regression` : 5 tests tourelles (restrictions du
  destroyer, angles initiaux, visée, positions de bouche, rotation autour du pivot), 53/53.
- Contrôles : europe 3000 images déterministe ; ctw-check sur les quatre cartes : code 0 ; `build-mac.sh` et build
  Windows : code 0.

### 2026-12-12 — Tests d'aptitude (skilltest) et fichiers de profil des scripts

- Nouvelle fenêtre `apps/shared/skilltestwin.cpp` (SkillTestWin) : lit `skilltest.xml` (variante localisée), liste
  défilante de 5 tests (boutons numérotés, flèches), description, classement (5 meilleurs scores de
  `skilltestresults.xml`, initialisés par les SCORE_DATA par défaut, triés selon `score_type`), Retour. Entrée
  « skilltest » du menu solo active, `--menu skilltest` pour les snapshots ; le retour d'une partie lancée depuis
  cette fenêtre y ramène (`frontEndReturnTo`).
- Scripts : `open_file` / `close_file` / `file_exists` / `file_remove` lisent et écrivent le fichier XML dans le
  dossier de profil (hors multijoueur), ce qui permet aux scénarios de test d'enregistrer les scores ;
  `get_player_profile_name` renvoie le nom du joueur des préférences. `utf8_to_u16` (bhs_common) pour les accents.
- `ron-regression` : test d'écriture / relecture du fichier de profil, 54/54 ; europe 3000 images déterministe ;
  ctw-check sur les quatre cartes : code 0 ; `build-mac.sh` et build Windows : code 0. Snapshot vérifié (accents OK).

### 2026-12-12 — Parties enregistrées (enregistrement et rediffusion)

- RecordGame décompilé (`init_record` @9537a0, `init_playback` @9531e0, `select_file` @952920,
  `PlayerProfile::get_record_game_directory`, `EndGameWin::on_button_clicked / update_visibility`).
- Enregistrement : avec l'option « record_games », la partie quittée (retour au menu ou fermeture) est écrite dans
  `Recorded Games/` (sous-dossier `Multi` pour le LAN) sous le nom « Playback - AAAA.MM.JJ HH'MM'SS.rcx » (loc 0xf12c),
  au format de nos sauvegardes sans instantané (départ + toutes les commandes de tous les sièges + réponses aux popups
  + entrées des scripts). Pas d'enregistrement pour les batailles de campagne, les rediffusions et les parties de
  moins de 5 s. Les .rcx du jeu d'origine ne sont pas lisibles (il faudrait la simulation bit à bit d'origine).
- Rediffusion (`MapRenderer::startPlayback`) : les commandes enregistrées s'exécutent à leur image, les ordres du
  joueur sont jetés (sink vide), popups et entrées des scripts rejoués ; pause et message « Fin de la partie
  enregistrée » à la dernière image. Menus « solo_recorded » / « mp_recorded » : LoadWin « Rediffusion d'une partie
  enregistrée » (loc 0xf154, extension rcx, plus récentes d'abord) ; la fin d'une rediffusion revient à cette liste.
  Fenêtre de fin de partie : « Voir la rediffusion » activé (issue_quit(play, 1) : enregistre puis rejoue).
  `--playback FICHIER` pour les tests ; `--load` / `--playback` ne demandent plus de scénario.
- Test : europe avec 3 déplacements, enregistrée à f600 (`f086a426`) ; rediffusion de 650 images : arrêt à f600,
  même somme `f086a426` (sans les ordres : `c3d1f51e`). Capture de la liste vérifiée.
- Contrôles : `ron-regression` 54/54, europe 3000 images déterministe, ctw-check sur les quatre cartes : code 0,
  `build-mac.sh` et build Windows : code 0 ; capture de la fenêtre de fin de partie (bouton actif) vérifiée.

### 2026-12-12 — Éditeur de scripts et éditeur de scénarios

- Éditeur de scripts (`apps/shared/scripteditor.cpp`, ScriptEditor / ScriptEditBox, `Data/scripteditor.xml`) :
  Outils & extras > Éditeur de scripts. Barres d'outils de l'original (menus Fichier / Édition / Affichage, aller au
  déclencheur ou au script, points d'arrêt, compiler ; les commandes du débogueur sont grisées), zone d'édition en
  Courier 14 avec numéros de ligne, coloration (mots-clés, fonctions de `scriptfunctions.xml`, chaînes, commentaires),
  plusieurs fichiers ouverts, annuler / rétablir, couper / copier / coller (presse-papiers du système, nouveau
  `clipboard_text` dans platform), rechercher / remplacer, aller à la ligne, modèles « nouveau déclencheur / scénario »,
  navigateur de fonctions. Compilation (F7) avec notre compilateur BHS, erreurs dans la fenêtre de sortie (un clic va à
  la ligne). Les fichiers du jeu sont en lecture seule : « Enregistrer » écrit dans le dossier utilisateur `Scripts/`.
  `tut5.bhs` compile : 0 erreur, 1 avertissement, 24 scripts, 105 déclencheurs. Les boutons utilisent les seuls
  IFACETEXLOAD du SCRIPTEDITOR (le SCRIPTLOG du même fichier redéfinit TEX_WRAPPER_1).
- Éditeur de scénarios (`apps/shared/editor.cpp`, ScenarioEditor / IFaceEditor*) : Outils & extras > Éditeur de
  scénarios ouvre la LoadWin « Éditeur de scénario » (dossier Custom, plus « Mes scénarios ») ; le scénario s'ouvre
  figé, sans brouillard, avec la barre IFACEEDITORMODES de l'original et un panneau par mode : Sélection (supprimer),
  Scénario (caméra de départ, enregistrer sous), Nation (civilisation, couleur, humain / ordinateur, nom), Relief
  (monter, baisser, aplanir, adoucir, taille du pinceau), Unités et Bâtiments (joueur ou Gaïa, liste des types, pose
  sur la carte). Carte, Ressources, Diplomatie et Déclencheurs affichent un message (non faits).
- Écriture des .scx (`engine/assets/scenario_write.cpp`) : reconstruit les blocs joueurs, objets, villes et relief
  à partir du fichier d'origine (les autres blocs recopiés tels quels), gzip. Les objets gardent leur index de la
  simulation (bâtiments à partir de 2000), les unités embarquées leur conteneur ; les animaux des fermes et des
  troupeaux ne sont pas écrits (le chargement les recrée). Enregistrement dans `Scenarios/` du dossier utilisateur,
  avec le .bhs du scénario s'il en a un. Test : europe enregistrée puis relue, mêmes bâtiments et unités
  (scxdump identique), 0 objet sans graphique ; l'ordre de création n'est pas conservé, la simulation diverge donc
  dès l'image 1 (déterministe).
- Options de test : `--editor FICHIER`, `--menu scripteditor|editor`, `RON_EDITOR_MODE`, `RON_EDITOR_TYPE`,
  `RON_EDITOR_SAVE`, `RON_SCRIPT_OPEN`, `RON_SCRIPT_COMPILE`. Captures vérifiées (modes, relief peint, Colisée posé
  par clic, liste des scénarios).
- Contrôles : `ron-regression` 55/55 (nouveau test d'aller-retour .scx), europe 3000 images déterministe, ctw-check
  sur les quatre cartes : code 0, `build-mac.sh` et build Windows : code 0.
- App reconditionnée (`SKIP_BUILD=1 package-mac.sh`) : `build/OpenRiseOfNations.app` (arm64 seulement, le binaire
  venant du build local ; `UNIVERSAL=1 bash build-mac.sh` avant une release pour Intel) et `OpenRiseOfNations-1.0.0.dmg`.

### 2026-12-12 — Multijoueur : navigateur de parties et salon SetupWin

- Demande : plus d'écran « Bataille rapide » inventé partout, et en multijoueur les options de partie de l'original.
  Causes : l'hôte LAN ouvrait la liste de cartes inventée, « Retour » de la configuration y renvoyait, et le démarrage
  rouvrait le dernier écran enregistré. Le menu s'ouvre maintenant sur le menu principal et « Retour » revient à la
  page d'où l'on vient.
- NetSearchWin (`apps/shared/netsearchwin.*`, interface.xml NETSEARCHWIN) : liste LISTBOX2 « nom (joueurs) » + carte,
  barre de boutons de l'original (Rejoindre actif avec une sélection, double clic, Rejoindre IP avec saisie de
  l'adresse retenue dans les préférences, Créer, Observer / Observer IP grisés, Retour), sons S_JOINWIN_*.
- Découverte LAN (`engine/net/lan.*`) : l'hôte annonce sa partie en UDP 47625 (broadcast + loopback, une fois par
  seconde), `LanBrowser` écoute et oublie une partie muette depuis 4 s. Protocole 10 : messages Name et Lobby, chaque
  pair a un id.
- Salon (`apps/shared/lobby.*`) : l'hôte tient les lignes de SetupWin et le propriétaire de chaque place (fermée,
  ordinateur, hôte, client). Un client qui arrive prend la première place ordinateur (sinon fermée), un client qui
  part la rend à l'ordinateur ; chaque client ne change que la nation, la couleur et l'équipe de sa place, l'hôte tout
  le reste (un changement de règle remet les Prêt à zéro). L'hôte envoie l'état complet à chaque changement. Chat
  (chat_receive / chat_send / send de PLAYERSWINMP, Entrée envoie), cases ready<i>, « Démarrer » actif pour l'hôte
  quand tous sont prêts.
- Règles du jeu « Scénario » en LAN : rules27 liste les scénarios Custom ; les places s'ajustent aux nations du
  scénario (nation et couleur du fichier, places en trop fermées, humains replacés) ; au départ la place k joue la
  k-ième nation du scénario.
- Tests : `--menu netsearch` (`RON_NET_TEST_SESSIONS`), `--menu lobby` + `--menu join` lancés ensemble
  (`RON_LOBBY_WAIT`, `RON_LOBBY_CHAT`, `RON_LOBBY_READY`, `RON_LOBBY_SCENARIO`) : le client prend la place 2, chat et
  Prêt vus des deux côtés, place rendue à l'ordinateur au départ du client, Europe → 7 places. `ron-regression` 55/55,
  europe 3000 images déterministe, ctw-check des quatre cartes OK.
- Manque : observateurs, GameSpy / QuickMatch, bouton Options et cases à cocher de SetupWin, test sur un vrai PC.

### 2026-12-12 — Release v1.0.0

- Première release sur VHSMODDING/OpenRiseOfNations : tag `v1.0.0`, `OpenRiseOfNations-1.0.0.dmg` (universel
  arm64 + x86_64, `package-mac.sh`) et `OpenRiseOfNations-windows.zip` (exe MinGW, SDL2.dll, README, logo). Le
  programme de mise à jour du menu lit cette release.

### 2026-12-12 — Audit de l'IA en parties IA contre IA, deux bugs du portage corrigés

- `docs/UPGRADE.md` : idées d'améliorations au-delà de l'original (zoom étendu et progressif, MSAA, rendu Retina,
  ombres portées, SSAO, eau), toutes en options désactivées par défaut, pour plus tard.
- Banc d'essai : `ron-sim` accepte les cartes aléatoires (`random:...`) et `--all-ai`. 8 parties sur 6 styles de carte
  (2 à 8 IA, 20 000 à 40 000 images, soit 22 à 44 min de jeu).
- Bug 1 (portage, pas le jeu d'origine) : une IA pouvait rester bloquée toute la partie (0 technologie, 8 habitants).
  Son constructeur se tenait sur l'emprise d'un chantier non commencé (une bibliothèque) : `do_build` le renvoyait
  autour du chantier et `find_nearby_spot` lui rendait sa propre case, dans l'emprise, à chaque image. L'original
  refuse les cases dans l'emprise du bâtiment cible (UnitType::find_nearby_spot @61de70, décompilée pour l'occasion :
  `re/jobs/nearby.txt`), sauf pour un citoyen dans une ferme (is(0x1a1)). Fait dans `sim/search.cpp`. Sans chantier
  fini, la ville manquait d'emplacements de récolte, donc ni citoyens ni recherche.
- Bug 2 (portage) : les unités qui attaquaient une ville capturable hors du rayon de capture ne s'en approchaient pas
  (TODO de `fight`). Fait d'après Unit::fight @5fd8d7 : marche vers un point à mi-chemin (QUEUE_FIRST), et l'armée
  d'une IA charge la ville (Army::charge) pour l'artillerie. Des villes sont maintenant prises dans les parties à 4 et 8.
- Deux trous de l'IA comblés d'après Wall::process @640450 : une merveille ou un fort en chantier recrute un citoyen
  libre de plus (find_unit FILTER_TYPE / FILTER_NOT_BUSY), une plate-forme pétrolière en chantier n'est abandonnée que
  si aucune unité ne la vise (FILTER_TARGET).
- Constaté, conforme à l'original : capturer une grande ville demande beaucoup d'unités (chaque bâtiment du défenseur
  dans le rayon compte 6, un fort 12, plus ses occupants).
- Équilibrage : l'image des règles (806 types, 848 constantes, table 493×493) est identique à l'octet près à celle de
  2 parties enregistrées par le jeu d'origine ; les 13 autres ont été enregistrées avec d'autres données (mods),
  comparaison impossible. Les statistiques viennent donc des fichiers du jeu, sans écart.
- Après correction, sur 6 cartes à 20 000 images, toutes les IA progressent (âge 2 à 3, 55 à 100 habitants,
  3 à 6 villes, armées de 8 à 57 unités) ; sur 40 000 images, âge 3 à 5, 90 à 146 habitants.
- Nouveau test `ron-regression` (56/56) : la carte qui bloquait (4 IA, graine 7) doit voir chaque IA rechercher en
  3000 images ; il échoue sans la correction. europe 3000 images déterministe, ctw-check des quatre cartes OK.
- Reste (non bloquant) : 189 TODO dans `engine/sim`, dont une partie périmée ; les plus visibles touchent les sorts,
  les transports et l'aviation (bases aériennes).

### 2026-12-12 — Passe sur les TODO (1) : file d'attente, aviation, recherche, réparation

- `queues.cpp` : course aux technologies (victoire 9, Build::queue_up @620f40 : un âge mis en file par un joueur à un
  âge de la fin, guerre encore interdite, est acquis tout de suite ; sinon message 0x910 aux autres), érudits de
  l'université comptés (num_gatherers), plafond d'avions des bases aériennes (Build::finished @628490), points de
  ralliement des bases aériennes (Build::add_gather_point @622e70 / clear_gather @623180), silo (has_nuke @643d40,
  can_carry @645e00), barge de transport qui fait sortir les unités terrestres d'une plate-forme pétrolière
  (Unit::come_out @617c10), altitude des avions et position du PDG à la sortie.
- `guys.cpp` : Unit::update_ceo_position @5f96b0 (le PDG qui change de ville fait recalculer les ressources).
- `ai_setup.cpp` : Search::valid_filter complet (table de sauts @67e57c désassemblée, `re/jobs/asm_vf.txt`) :
  NOT_MY_UBER, CAN_COLLIDE, CONSTRUCT, DAMAGED, BUILDREPAIR, REGION / NOT_REGION, SEEN, CAN_TRADE, CAN_CARRY, UNPACKED.
- `construct.cpp` : UnitData::is_busy @60a370 / is_entering_or_exiting @60a6f0 (emballage, entrée / sortie),
  GroupData::count COUNT_PEASANTS @711720 (citoyen transporté), Objects::find_builds @65a120 (cercles ou liste),
  Unit::find_repair_spot @604320 (les citoyens réparent seuls les bâtiments endommagés : avant, jamais).
- `ron-regression` 56/56, europe 3000 images déterministe, ctw-check des quatre cartes OK.

### 2026-12-12 — Passe sur les TODO (2) : ordres, attrition, morts, garnisons

- `orders.cpp` (Unit::work @60d180 et kill_current_order @5e2cb0) : retour à la base d'un avion dont la cible meurt,
  deuxième extrémité d'une route commerciale vérifiée, lancement des avions du porte-avions avant do_job, séparation
  des hélicoptères, `reversing` @92cf20 pour l'orientation, remboursement d'un sort payé abandonné
  (SpellType::unpay_cast_costs ; un sort lancé n'est plus remboursé), petit déplacement d'une unité déballée épinglé
  sur place, arrêt sur la même case ; Unit::do_idle @60dcd0 (pose ATTACK2 des héros), Unit::check_idle @6032c0
  (retranchement des marines américains, fin de couverture levée).
- `construct.cpp` : sort « civil » (miliciens qui bâtissent / réparent comme des citoyens), barge pour les citoyens
  vers un chantier en mer (LeaderData::can_transport, niveaux corrigés : civil 3, militaire 2, éclaireur 1),
  UNIT_CAN_TRANSPORT des ordres BUILD_AT / REPAIR, ScenarioData::buildings_free.
- `attrition.cpp` : l'exemption des ouvriers lit `non_flat_gather` (+0x25, vérifié dans le PDB), carte de conquête 9,
  carte d'attrition à l'index 10 (+0x6900) et non 0.
- `build.cpp` : bonus des missionnaires (CtW), un bâtiment dont les PV tombent sous les dégâts éjecte ses occupants.
- `combat_death.cpp` (Unit::close @60ee50) : file du porte-avions, liste de lancement, recalcul Lakota / Américains,
  défaite d'un chef sans unité ni ville, test d'emballage du marchand.
- `capture.cpp` : Leader::blow_up_units fait sortir les unités en garnison ; scripts `num_garrisoned_in` /
  `building_full` pour les bases aériennes.
- 56/56, europe déterministe.

### 2026-12-12 — Passe sur les TODO (3) : options du chef, ordres de groupe, technologies

- **Bug corrigé** : `Unit::think_peasant` lisait l'option `peasants` (+4, la posture des citoyens) comme délai de
  mise au travail ; l'original lit `peasants_wait` (+8), comme `think_caravan` (vérifié dans les deux décompilations).
- `CommandPackage::process_leader_options` @9441d0 porté en entier : postures des citoyens / unités de combat /
  lanceurs / unités à déballer et des bâtiments qui les produisent, bit UNIT_CAN_TRANSPORT. La disposition
  LeaderOption (PDB : +4 peasants, +8 peasants_wait, +0xc buildings, +0x10 flags) remplace les champs
  `combat_stance` / `worker_stance` jamais écrits (Unit::init / Build::init lisent +0xc et +4).
  `unit_set_stance` (Unit::set_stance @605310) partagé.
- `Unit::kill_group_order` @5e3310 porté (distinct de kill_group_move : tous les ordres de groupe de l'id) ;
  `find_new_target` l'utilise comme l'original.
- Gouvernement mondial : défaite des chefs dont la capitale est tenue par nous ou un allié (LeaderData::has_capital
  @6d54c0) ; fin de la paix du rush via `leader_set_diplo` (neutres exclus) ; changement d'âge : les unités en
  garnison sont replacées aussi ; milice issue d'érudits comptée (Leader::track_unit_type @6e0dd0, +0x9f0).
- Patrouille : un groupe contenant un avion passe par action_air_patrol (COUNT_DOMAIN 4) ; IA : une barge de
  transport portant un capitaine d'attaque compte (COUNT_ATTACK) ; unités spéciales humaines : think_spellcaster au
  premier tour d'inactivité puis toutes les 32 trames ; transport arrivé : action_eject_all sur un groupe local ;
  check_target_path teste SpellTypeData::is_valid_target ; script `get_spell_name` rend le nom du sort.
- 56/56, europe déterministe, CtW 4/4.
- Suite : bonus américain des bombardiers gratuits (LeaderData::get_support_count @6da110 : americans_free_bomber par
  base aérienne et sa chaîne `to`), coût des déclarations de guerre diminué de 10 par envahisseur (TypeData::get_cost,
  Leader +0x290 `invaders`, offset vérifié), raid IA sur une ferme : bit `ever_seen` (+0x62). Les TODO qui décrivaient
  des lectures hors tableau de l'original (repaths[8+], circle_radius, liste de villes) ou des falaises (aucune carte
  d'origine n'en a) deviennent des notes.

### 2026-12-12 — File de construction et de réparation

- `commandRepairAt` transmet désormais Maj à `issue_swarm_around` depuis le clic droit et le bouton Réparer.
  Sans Maj, le nouvel ordre remplace toujours le précédent.
- Test local sans fenêtre sur Mac arm64 (tutoriels 3 et 6, Italie multijoueur, Perse 2 et Corée) : donner un ordre
  de déplacement, puis viser un chantier ou un bâtiment endommagé. Vérifier la destination initiale et la cible
  dans la file. Avec Maj, 0/13 avant et 13/13 après. Sans Maj, 13/13 dans les deux cas. Rendu Metal non vérifié.

### 2026-12-12 — Démarrage de l'IA sur les cartes générées

- Sans bibliothèque initiale, l'IA pouvait attendre indéfiniment sa première recherche. Pour les cartes générées
  hors CtW, `apply_game_options` indique à la simulation les bâtiments réellement présents au départ.
- Régression sur Great Sahara (graine 42, ressources normales, Small Town et Large Town) : après 2 000 images,
  l'IA dispose d'une bibliothèque active et de citoyens à la collecte. Sur Mac arm64, 59 contrôles réussis.
  Les départs Nomad et City Center Only gardent les mêmes empreintes sur 5 000 images pour cette graine.

### 2026-12-13 — Suivi des dégâts sur la cible

- L'affichage des barres de vie inclut les cibles des ordres d'attaque de la sélection locale, sans modifier
  la sélection. Vérification de la visibilité avec camouflage pris en compte. Les bâtiments restent hors de ce rendu.
- Relecture locale sans affichage : cible visible à 61 puis 40 PV, 66 contrôles sur des cibles cachées.
  Vérification manuelle : sélectionner un groupe en combat, observer la barre adverse puis désélectionner.
- Compilation Mac arm64 et 64 tests de régression réussis.

### 2026-12-13 — Contributions intégrées (PR #3, #5, #6 de mickeyc17)

- Reprises par cherry-pick sur `main` (leurs branches partaient de l'historique d'avant la réécriture des auteurs) :
  #3 (la file de recherche d'une bibliothèque détruite passe à la suivante ou est remboursée), #5 (Maj + clic pour
  mettre construction et réparation en file), #6 (ouverture « ville seule » de l'IA sur les cartes générées Small /
  Large Town, faute de bibliothèque placée par le générateur ; à revoir quand `mapgen` placera les bâtiments de départ).
- #2 (capacité de l'université) et #4 (bâtisseurs hors du chantier) étaient déjà corrigés sur `main` : fermées.
- `ron-regression` 60/60, `ron-prod-check` identique à `main`.

### 2026-12-13 — Âges de début et de fin en partie personnalisée

- `setup_screen::changed` empêche de lancer une partie dont l'âge initial dépasse l'âge final. Les deux
  limites « Information » et « Information précoce » correspondent au même âge et restent distinctes.
- Trois tests dans `ron-regression`. Vérification locale des 64 couples dans les deux ordres de sélection,
  en solo et avec les messages du salon LAN entre hôte et client dans le même processus.

### 2026-12-18 — Aide des ressources du panneau

- Lire la rubrique `GOODS` du fichier d'aide localisé. Conserver la ligne du rythme de collecte.
  Au niveau détaillé, remplacer les deux paramètres par le stock et le taux affichés, sans double signe.
- Test local du survol des six biens sur trois états d'une partie, pour quatre niveaux et huit langues
  (576 cas). Vérification manuelle : passer le pointeur sur le bois puis changer le niveau d'aide.
  Compilation Mac arm64 et 83 tests de régression réussis.

### 2026-12-13 — Visibilité des bancs de poissons

- Dans `buildFigures`, les troupeaux peuvent utiliser la pièce de chaque animal même sans modèle par défaut.
  Les variantes absentes restent ignorées. Le brouillard reste appliqué et le clic vise la ressource.
- Relecture locale sans affichage : pour 41 bancs, 0 puis 123 poissons dans la liste de rendu sans brouillard.
  Avec brouillard, 0, 9 puis 15 aux trois points de contrôle, tous conformes aux bits de visibilité.
  Vérification manuelle : explorer un banc, puis y envoyer un bateau de pêche.
- Compilation Mac arm64 et 64 tests de régression réussis.

### 2026-12-13 — Tri des TODO de la simulation (lot 0)

- Release v1.0.1 publiée (dmg universel et zip Windows). Auteur des commits réécrit en VHSMODDING (main et v1.0.0
  poussés en force, le commit d'origine de Ben Wright inchangé).
- `engine/sim` : 117 TODO, puis 86 après le tri. Liste par lot dans `docs/sim-todo.md` (sorts ciblés, aviation,
  transports, armées IA, combat, économie, monde / CtW).
- Bug corrigé : la posture d'un groupe de bâtiments ne changeait jamais, car `object_stance_type` rendait NONE pour un
  bâtiment. `groups.cpp` utilise maintenant `build_stance_type` (BuildTypeData::get_stance_type @6396c0).
- `search.cpp` : le `valid_filter` partiel de la recherche de mouvement délègue au port complet (`ai_setup.cpp`).
  Comportement identique, car les appelants passent ALL / NOT_ME.
- Une quinzaine de TODO périmés sont réécrits (soins, territoire, plafond des caravanes, scripts de diplomatie,
  `reg_cities`, état des scripts sauvegardé, compteurs de garnison, sorts d'un héros qui meurt, inc_time). Une
  douzaine deviennent des notes (mode d'équilibrage `semaphore`, `ai_speed`, tables non relevées, présentation).
- Vrais défauts trouvés en passant, à traiter dans leurs lots : les entiers stockés de CtW ne passent pas entre la
  campagne et ses batailles (lot 7), l'embargo nucléaire est toujours désactivé (lot 6).

### 2026-12-18 — Repères des ressources et des ruines

- Ajouter les deux premières couches de repères de la minicarte (ui-spec 6.6) avant les bâtiments et les
  unités, avec les contrôles de visibilité et de disponibilité du joueur. Sur le terrain, au survol seulement,
  afficher le nom et le revenu d'un collecteur avant concurrence, via `calc_rare`. Conserver l'aide du terrain
  pour le pétrole et la priorité des unités et bâtiments. Aucun changement de commande ou de simulation.
- Deux rediffusions locales sans affichage, 248 et 488 instants vérifiés. Test séparé de neuf gisements
  de pétrole avant et après déblocage. Compilation Mac arm64. Vérification manuelle : explorer du terrain,
  survoler la ressource, puis y envoyer un marchand ou un bateau de pêche.

### 2026-12-13 — Routes commerciales automatiques

- Si seul l'allié avait accès au commerce extérieur, une caravane pouvait choisir sa ville en boucle.
  `think_caravan` vérifie le droit du propriétaire de la caravane et réutilise `city_has_trade_partner`.
  Le choix automatique des deux villes tient compte de leur visibilité.
- Test sur Europe avec une caravane près d'une ville alliée : une route intérieure démarre au lieu de répéter
  l'ordre refusé. Régressions 70/70, production et Europe sur 3 000 images identiques à la référence.

### 2026-12-18 — Bulles de gains sur la carte

- Les événements 13, 16 et 18 utilisent les textes courts de la table traduite et la position de l'événement
  pour le joueur concerné. Conserver le journal et les sons. Aucune modification des montants.
- Vérification locale sans affichage : 29 découvertes et 3 arrivées de caravanes donnent 32 bulles contre
  aucune auparavant. Aucun affichage pour les 74 événements des autres joueurs. Tester en explorant des
  ruines et en ouvrant une nouvelle route commerciale. Compilation Mac arm64.

### 2026-12-13 — Ressource du marchand dans l'interface

- Le nom de l'unité indique le bien dans la langue du jeu si elle est déballée, sans ordre et si la dernière
  collecte du joueur inclut ce bien. Le repérage d'une ressource pendant le trajet ne suffit pas.
- Test local de la sélection et de l'infobulle sans affichage sur huit instants d'une partie enregistrée :
  la ressource apparaît après installation, disparaît au remballage et revient après la seconde installation.
  Vérification manuelle : envoyer un marchand sur une ressource, le sélectionner et le survoler, puis le déplacer.
- Compilation Mac arm64 et 64 tests de régression réussis. Aucun changement de simulation.

### 2026-12-18 — Index des noms de villes

- Dans `City::generate_name`, calculer le reste en non signé, vérifier la plage avant le modulo et les
  bornes avant de lire le nom. Conserver les compteurs partagés et le chemin normal de la première ville.
- Test intégré : activer une deuxième ville avec une graine dont le bit de poids fort vaut 1 et vérifier
  son nom et le compteur. 84 tests réussis. Sur une rediffusion locale, les neuf villes fondées après
  le départ portent un nom de leur liste nationale. Sept indices étaient hors limites auparavant.

### 2026-12-14 — Apparence des bâtiments après amélioration

- Dans `syncSimBuildings`, conserver le graphisme du scénario au départ, puis changer la ressource graphique
  en place selon le type, le style et l'âge. Une amélioration adverse hors de vue attend la prochaine observation.
- Relecture locale sans affichage, toutes les 300 images : 25 transitions parmi les bâtiments du joueur, dont
  village → ville et tour → donjon. Aucun écart avec le catalogue après correction. Sélection, brouillard,
  modèle de remplacement indisponible et destruction vérifiés. Compilation Mac et 83 tests de simulation réussis.
- Contrôle visuel : améliorer une tour puis passer à un âge qui possède une variante graphique différente.

### 2026-12-13 — Lot 1 des TODO : sorts

- Porte-avions : le bouton « construire un avion » (Group::action_spell avec un type d'unité aérien) met en file un
  chasseur-bombardier payé tout de suite, si le porte-avions a moins de 10 avions en file et de la place à bord.
  Unit::process @610bc0 l'entraîne (accel_train, limite de population) et le met à bord. Unit::action_unqueue
  @5e1f20 (process_unqueue sur une unité) rembourse. Nouveau champ `Unit::carrier_time` (+0x64). 4 nouveaux tests.
- Group::action_spell, branche TRANSPORT : unités terrestres non occupées, place pour une barge (type 0x140) à
  unit_board_distance ; sinon message 0x85c0.
- target_opportunity @5fffc0 : un SABOTAGE en cours perd la moitié de sa progression quand l'attaquant n'est pas sa
  cible ; un espion inactif corrompt son attaquant terrestre, un commando le sabote.
- `has_spell` (LeaderData::has_spell @6e0bc0) : type_avail en plus du bit de technologie, qui ne compte que pour un
  sort à rechercher. Avant, un sort sans recherche pouvait coûter son prix de recherche.
- Mana des chariots d'approvisionnement multiplié par (amélioration + 1) (UnitData::mana @609a50) ; retranchement
  limité à la région du général ; collisions : membre qui s'emballe « souple », attente d'une unité qui se transforme
  en barge.
- Sort civil (659) : une milice compte comme récolteur (COUNT_CAN_GATHER) et lance le sort avant (QUEUE_LAST) ou
  après (QUEUE_FIRST) l'ordre de récolte (Group::action_gather @700b90).
- Chargement d'un scénario : toute unité non emballée reçoit cast_unpack (load_unit_chunk @9aadc0), donc un marchand
  placé installe son étal.
- Déjà faits ou redondants : chemin ciblé d'action_spell, test 666 de DISBAND, leurres, sorts en cours des spéciaux.
- TODO de la simulation : 86, puis 70.

### 2026-12-13 — Entrées des scripts pendant une rediffusion

- Dans `apps/shared/game.cpp`, une sauvegarde en cours de rediffusion reprend les entrées déjà lues.
  Test sans affichage sur tut1 à l'image 450 sur 600 (une entrée par image) : 450 entrées conservées au lieu
  de zéro. Sans instantané, le rejeu retrouve les mêmes empreintes de simulation et de script.
- `is_on_screen` lit la réponse en place au lieu de copier toute la liste à chaque appel. Test synthétique
  sur 40 000 réponses : mêmes valeurs, dans le même ordre et aux mêmes images.

### 2026-12-18 — Ordre des chaînes traduites

- Les positions des messages dans les fichiers chinois, japonais et coréen diffèrent de celles du fichier
  de base. Rétablir cet ordre par l'attribut `hash` des entrées, avec repli sur le texte de base si absent.
  Conserver les espaces et la lecture par position sans identifiants.
- `ron-ui-check <jeu> check --lang ja` vérifie aussi deux messages à paramètres. Aucune erreur pour les
  huit langues disponibles. Compilation Mac arm64 et 83 tests de régression réussis.

### 2026-12-14 — Infobulles de recherche et d'actions

- Les technologies de la bibliothèque n'ont pas de clé graphique. Utiliser la rubrique LIBRARY de l'aide selon
  l'âge visé ou la catégorie de recherche. Utiliser SPELLS pour les pouvoirs et éviter les homonymes du menu.
- Vérification locale sans affichage dans huit langues : les 35 recherches ordinaires de la bibliothèque aux
  quatre niveaux de détail, 45 pouvoirs décrits au niveau normal. Effectifs vérifiés séparément.
  Compilation Mac et 83 tests du moteur réussis. À vérifier à l'écran : recherche de sciences, marché et raffinerie.

### 2026-12-28 — Aide des fermes, temples et généraux

- Afficher la limite de fermes du joueur si elle est commune à toutes ses villes. Résoudre les trois bonus
  de temple en suivant les recherches et les arrondis de Tikal. Afficher l’armure des généraux et le bonus
  de garnison quand portée et attaque ont la même valeur.
- Test local sur Mac arm64 dans les huit langues, quatre niveaux d’aide : limite 5 puis 6 avec les olives,
  quatre niveaux des temples et des généraux, effet de Tikal sur les trois bonus.

### 2026-12-28 — Aide des merveilles

- Résoudre les paramètres NUMBER et STRING par leur nom dans les entrées BUILDINGS. Les valeurs des merveilles
  viennent du type et des constantes. Pour l’armée de terre cuite, le délai de 7 correspond à une demi-seconde.
- Test local sans affichage : 64 lignes sur 65 contre 14 auparavant, dans huit langues. Vérification des quatre
  niveaux de détail et de constantes modifiées. Une ligne de la Tour de porcelaine reste masquée quand son unique
  pourcentage ne peut exprimer les deux taux différents des marchés et des ressources rares.

### 2026-12-13 — Descriptions des bâtiments et des unités, places de collecte

- Les infobulles de construction, de formation et d'amélioration utilisent les rubriques BUILDINGS et UNITS de
  `help.xml` pour éviter les homonymes des menus. Les lignes dont les paramètres restent inconnus sont omises.
- En partie rapide, survoler Mine puis Université dans le menu de construction. Sélectionner ensuite sa propre
  université et y affecter un érudit. Le compteur doit passer de 0/7 à 1/7, sans révéler les effectifs adverses.
- Vérification locale sans affichage sur macOS : huit langues, niveaux de détail, compteurs de mines, camps,
  fermes et universités, sélection et survol. Compilation de ronmap et 64 tests de régression réussis.

### 2026-12-18 — Boutons de la minicarte

- Partager les rectangles de l'interface entre le dessin et la souris. Traiter les boutons avant la carte,
  déclencher au relâchement sur le même bouton et réutiliser les options globales 95, 97, 98 et 93.
  Le bouton des citoyens est grisé et inactif sans le drapeau `kIdlePeasant` (ui-spec 6.6).
- Contrôle manuel : laisser deux citoyens sans ordre, cliquer deux fois pour passer de l'un à l'autre,
  les affecter puis vérifier le bouton grisé. Vérifier aussi le déplacement de la caméra sur la carte.
- Test local sans affichage sur 247 instants d'une partie, trois tailles et les deux modes de l'interface.
  648 sélections de citoyen inactif et 93 clics désactivés vérifiés. Compilation Mac arm64.

### 2026-12-14 — Repère de dégâts des unités locales

- Le rendu compare deux vues consécutives de la simulation et signale une baisse des PV pendant 15 images de
  simulation, même à vitesse rapide. La position en territoire ennemi ne suffit pas à déclencher le repère.
- Relecture sans affichage : 542 baisses de PV relevées, dont 540 avec attrition active. Contrôle du délai,
  du changement de capacité et de la réutilisation d'un emplacement. Compilation Mac et 83 tests réussis.
- À vérifier à l'écran : déplacer un groupe sans ravitaillement dans une zone d'attrition puis le désélectionner.

### 2026-12-14 — Contributions intégrées (PR #7 à #15 de mickeyc17)

- Fusionnées sur `main` (commits de fusion, les PR apparaissent « Merged ») : #7 (journaux de campagne incomplets
  refusés), #8 (sauvegarde atomique, l'ancienne est gardée si l'écriture échoue), #9 (entrées des scripts conservées
  dans une sauvegarde faite pendant une rediffusion), #10 (caravanes : plus de nouvel essai sans fin d'une route
  étrangère impossible, villes non vues ignorées), #11 (âges de départ et de fin cohérents en partie rapide),
  #12 (description des bâtiments et unités, ouvriers / capacité dans le HUD), #13 (poissons dessinés), #14 (ressource
  collectée par un marchand), #15 (barre de vie des cibles ennemies visibles de la sélection).
- Vérifié ensemble : build complet, `ron-regression` 83/83, `ron-prod-check` identique à `main`, `ron-ctw-check --play 3`
  identique. Rendu à l'écran non vérifié (infobulles, poissons, barres de vie).
- Écran d'accueil : mickeyc17 ajouté à la ligne de crédits.

### 2026-12-14 — Contributions intégrées (PR #16 à #18 de mickeyc17), #19 refusée

- Fusionnées sur `main` : #16 (marque rouge et barre de vie temporaires sur une unité locale qui perd des points de vie,
  même non sélectionnée), #17 (le dessin d'un bâtiment suit ses améliorations et l'âge de son propriétaire, sans rien
  révéler sous le brouillard), #18 (aide de la bibliothèque, des capacités spéciales, de la ville, du marché et de la
  raffinerie dans les infobulles). Interface seulement, simulation inchangée. Build complet, `ron-regression` 83/83.
  Rendu à l'écran non vérifié.
- #19 (routes des caravanes dessinées) refusée : approximation (routes effacées à l'abandon, seulement celles du joueur
  local, sans croisements). À faire plutôt d'après l'original : routes persistantes, visibles par tous sous le
  brouillard, croisements et rues (ordre de rendu dans `farms-spec.md`, tracé dans `economy-spec.md`).

### 2026-12-21 — Statistiques de combat de la sélection

- Le panneau détaillé consulte les valeurs de combat de l'unité ou du bâtiment défensif en activité.
  Les bonus d'attaque et d'armure apparaissent à côté de la base et la portée tient compte de la distance
  minimale. Une cible ennemie hors de vue ne donne pas accès à ces statistiques.
- Vérifié sans écran sur une partie enregistrée en comparant le panneau aux valeurs de la simulation.
  À contrôler à l'écran avec une catapulte, une unité près d'un général et une tour.

### 2026-12-15 — README

- Section « Contributors » ajoutée (VHSMODDING, ben-wright-1, mickeyc17).

### 2026-12-18 — Sélection des fermes

- Les fermes, rendues à part, manquaient dans la liste des bâtiments utilisée par la souris. Les inscrire
  sans sprite dans `syncSimBuildings` et les ignorer dans la passe des sprites. Mêmes contrôles de visibilité.
- Test local sans affichage sur une partie enregistrée : 10 fermes sur 10 sélectionnables avec effectif et
  ordre de collecte à la bonne cible, contre 0 avant. Les 25 fermes non découvertes restent inaccessibles.
- Vérification manuelle : survoler le champ à côté du citoyen, le sélectionner, puis y affecter un citoyen
  d'un clic droit. Compilation Mac arm64 et 83 tests de régression réussis.

### 2026-12-21 — Contributions intégrées (PR #20 à #25 de mickeyc17)

- Fusionnées sur `main` : #20 (fermes sélectionnables et cibles des ordres des citoyens), #21 (nom de ville : plus de
  lecture hors du tableau avec une graine de carte à bit haut ; mêmes noms pour une graine ordinaire), #22 (les quatre
  boutons de la minicarte déclenchent leur action au lieu de déplacer la caméra), #23 (tables traduites zh / ja / ko
  réordonnées : lignes associées par leur attribut hash), #24 (textes courts sur la carte : exploration, caravanes,
  assimilation), #25 (aide de récolte des ressources de base dans l'infobulle).
- Vérifié : build complet, `ron-regression` 84/84, `ron-prod-check` identique, `ron-ui-check` 0 échec en en / fr / de /
  zh / ja / ko, `ron-ctw-check --play 3` identique. Rendu à l'écran non vérifié.
- #26 (ruines et ressources sur la minicarte) encore en brouillon : laissée ouverte.

### 2026-12-21 — Cibles des troupes et des défenses

- La barre de vie suit aussi les bâtiments visés et la cible des défenses sélectionnées en train de tirer.
  Une cible commune ne reçoit qu'une barre. La mémoire du brouillard ne suffit pas pour afficher ses PV.
- Vérifié sans écran sur une partie enregistrée, en sélectionnant les attaquants de chaque camp. Les bâtiments
  endommagés ont une barre partielle, les bâtiments alliés ou hors de vue n'en ont pas. Reste à vérifier en jeu
  la position au-dessus des sprites à plusieurs niveaux de zoom.

### 2026-12-24 — Contributions intégrées (PR #26 à #28 de mickeyc17), release 1.0.5

- Fusionnées sur `main` : #26 (ruines et ressources découvertes sur la minicarte, revenu d'une ressource au survol),
  #27 (barre de vie des bâtiments ennemis visés et des cibles d'une défense sélectionnée, seulement à vue),
  #28 (panneau de sélection : bonus d'attaque et d'armure, portée minimale, stats des bâtiments défensifs).
  Interface seulement. Build complet, `ron-regression` 84/84, `ron-prod-check` identique, `ron-ui-check` 0 échec
  (en / fr / ja), `ron-ctw-check --play 3` identique. Rendu à l'écran non vérifié.
- Version 1.0.5 (PR #20 à #28).
