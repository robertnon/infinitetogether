# BioShock Infinite en coop

Mod coop pour BioShock Infinite (Steam, build 10404041). Notes d'enquête détaillées : `games/bioshock-infinite/NOTES.md` du dépôt coop-anything.

## Paquets v35 (2026-12-02) : arme de la marionnette, micro-saccades, essai Python

- **Arme de la marionnette : le modèle ne correspondait pas à l'arme tenue (mitrailleuse vue en pistolet).** L'arme
  envoyée était identifiée par l'empreinte du chemin complet de son archétype (`Arc_XRepeater.Models_ThirdPerson.
  Repeater_TPModel`), qui dépend de la chaîne d'outers et peut différer d'une copie à l'autre : la recherche chez le
  partenaire ratait et la marionnette gardait l'arme précédente. Elle est maintenant identifiée par le nom court de
  l'archétype (`Repeater_TPModel`, `Pistol_TPModel`...), stable des deux côtés ; le balayage indexe aussi les modèles
  sans drapeau d'archétype et préfère l'archétype à une instance de même nom. Un modèle introuvable est noté dans
  `coop.log` (`partner weapon model 0x........ not found here`). `VersionPaquet` 34 → 35.
- **Micro-saccades : écritures disque du journal.** `Noter()` faisait un `fflush` à chaque ligne, depuis le fil du jeu :
  un appel disque par message. Le vidage est maintenant borné à deux fois par seconde (journal toujours exploitable en
  cas de plantage, à 0,5 s près). `NomDuMonde()` reconstruisait sa chaîne à chaque appel (empreinte du monde à 30 Hz,
  `EnLigneActif`...) : elle est mise en cache par monde.
- **Essai Python du flux d'histoire** : `outils\essai_histoire.py` simule les deux pairs (numéros, acquittements,
  epochs, journal borné, saut de trou, barrière) sans lancer le jeu, et vérifie que les correctifs sont présents dans
  les sources. 39 vérifications. `python -I outils\essai_histoire.py`.

## État au 2026-12-02 (paquets v35, version joueurs 0.16)

Ce fichier s'est arrêté aux paquets v27 (2026-11-13) ; le code a continué sans lui. Ce qu'on y lit aujourd'hui :

- **Menu F9 / Inser** (`sonde\overlay.cpp`, Dear ImGui) : hôte (UDP, IP Radmin affichée), client, Steam P2P, nom du joueur,
  nom et barre de vie du partenaire, barres de vie des ennemis, chiffres de dégâts, réglages en jeu, « Unstick Cutscene ».
- **Phase A** : pas de pause en ligne (Échap, marchands), pause partagée, HUD.
- **Phase B** : barrière de groupe aux portes de transition (#5), partage du butin hors soins (#7).
- **Phase C** : Elizabeth partagée pilotée par l'hôte (#1), vote des choix de dialogue (#4).
- **Phase D** : monde et histoire sous l'autorité de l'hôte (#3) : portes, serrures, conteneurs, failles, streaming des
  sous-niveaux, RemoteEvents, intentions du client relayées à l'hôte, epochs.
- **Sous-titres thaï** (`sonde\subtitles.cpp`, `joueurs\thai_subtitles.tsv`) : capture des sous-titres du jeu et rendu
  par-dessus (GDI → texture DX11), thaï seul ou thaï + anglais.
- **Santé indépendante** : plus de dégâts fantômes de l'hôte vers le client (`SanteIndependante`).

Les essais automatiques d'`outils\` sont restés à l'état v27 : aucun ne couvre v28 à v34.

## Relecture du 2026-12-02 : défauts trouvés dans v34, corrigés (non compilé, non essayé en jeu)

Relecture de `sonde\histoire.cpp`, `sonde\subtitles.cpp` et `sonde\overlay.cpp`. **Rien n'a été compilé ni essayé dans le
jeu** (pas de MSVC ni de copie du jeu sur la machine de la relecture). Les corrections n'ont été vérifiées que par une
simulation hors jeu des deux flux d'événements et de la barrière (deux copies de `histoire.cpp` reliées entre elles) :
31 vérifications, 15 échouent sur le code d'avant, 0 après.

- **Barrière de groupe : l'état d'une ancienne barrière déborde sur la suivante.** Le « partenaire prêt » n'était pas
  remis à faux quand le joueur local retenait une nouvelle porte : elle était relâchée tout de suite. Et quand le
  partenaire proposait une barrière, l'état local (`MoiPret`, `MoiInit`, objet) restait celui de l'ancienne : la barrière
  était relâchée sans que le joueur local soit là, et l'action de l'ancienne porte (par ex. l'aérotram précédent) était
  rejouée. Remis à zéro dans les deux cas — sauf si le partenaire attendait déjà à cette même porte : là, son
  « prêt » reste acquis, sinon la barrière ne se relâcherait plus.
- **Flux d'événements fiables bloqué pour de bon.** Les événements sont appliqués dans l'ordre des numéros ; un numéro
  qui ne vient jamais (journal de l'envoyeur plein quand le partenaire n'acquitte plus, numérotation repartie d'un seul
  côté) bloquait tout ce qui suit, sans fin. Le receveur saute maintenant le trou au bout de 2 s, et l'envoyeur note
  une fois le débordement de son journal.
- **Intentions du client ignorées.** Le client recommençait sa numérotation à chaque changement de monde ; l'hôte, qui
  ne la remet pas à zéro, ignorait ensuite tout (numéros trop petits). Et après un « Déconnecter / Connecter » du menu,
  ni l'un ni l'autre ne voyait le redémarrage. Les numéros du flux client → hôte restent maintenant monotones pendant
  toute la session, chaque côté envoie un epoch de flux que l'autre surveille, et un acquittement plus grand que ce
  qu'on a envoyé est refusé.
- **Changement de monde d'un seul côté : plus d'attente.** Le client ne remet plus à zéro les numéros reçus de l'hôte
  quand c'est lui qui change de monde (seul un epoch vraiment nouveau de l'hôte le fait).
- **Sous-titres : dictionnaire rempli par le fil du jeu, lu par le fil de rendu** sans verrou. Les deux le prennent
  maintenant (`VerrouSub`).
- Titre du menu : v0.15 → v0.16 ; `joueurs\README.txt` : paquets v29 → v34.

## Où on en est (2026-11-13, paquets v27)

- Le jeu garde le transport réseau d'UE3, mais la réplication des acteurs a été retirée de l'exe (pas de `UActorChannel`, aucun drapeau `CPF_Net`).
  Choix : notre propre synchro (piste 1). Chaque joueur fait tourner sa partie ; une DLL envoie l'état et pilote une marionnette du partenaire.
- Deux copies de test du jeu tournent en même temps sur un PC et se pilotent chacune par son tube.
- Le partenaire : Booker qui marche, trotte, court, saute, s'accroupit, vise et tire (arme dans la main, pose de visée à
  l'arrêt), avec ses toniques, impacts et trous de balle. Aérotram : pose suspendue, pas encore réglée sur une vraie course.
- Les ennemis : **l'hôte décide** (v16 à v26). L'IA des deux côtés vise les deux joueurs ; chez le client, les ennemis
  n'ont plus de cerveau et recopient l'hôte (position, allure, accroupi, gestes, arrêts, demi-tours), et leurs balles
  partent de leur vraie arme. Tourelles détruites et possédées partagées. Un partenaire qui relance son jeu est repris (v15).
- Essais : `python -I outils/essai_tout.py [--complet]`, 20 essais avec `--complet` (toniques, menu MULTIJOUEUR,
  tourelle et possession dans les deux sens, modes IP et Steam compris). 2026-11-12 : 20 sur 20 (le filet du démarrage
  a relancé deux fois la copie 1), puis, cause réglée, 19 sur 20 sans filet : seul le mode Steam à un compte a échoué
  sur la synchro, critère changé (voir plus bas) et essai repassé seul OK. 2026-11-13 : 21 essais (`essai_reseau`,
  mauvaise connexion simulée), 18 sur 21 avant deux correctifs, voir plus bas ; « suit le point visé »
  d'`essai_pilote` instable ce jour-là avec l'ancienne DLL aussi.
- **Pas encore** : essai entre deux PC ou deux comptes Steam (la mauvaise connexion n'est qu'imitée), aérotram en
  vraie course, possession d'un humain, Charge partagé, portes et histoire partagées, Elizabeth.
- Paquet joueurs **0.14** (paquets v27) refait le 2026-11-13. Avant : **0.13** (paquets v26) refait le 2026-11-09 : `powershell -ExecutionPolicy Bypass -File outils\paquet.ps1`
  → `local\paquet\BioShockInfiniteCoop.zip`, mode d'emploi `joueurs\LISEZMOI.txt` réécrit. Modes joueurs revérifiés le
  même jour sur les copies de test : `essai_coop.py --mode-joueur` OK (0 paquet rejeté), `--mode-steam` OK (un seul
  compte : chaque copie lit aussi ses propres paquets, d'où des rejets). Un premier `--mode-joueur` a signalé
  `XEngine.ini` du joueur changé alors que sa date (30/10) et son contenu (empreinte du 2/11) n'avaient pas bougé :
  fausse alerte non expliquée, l'essai relancé est OK.
- Page publique : `games/bioshock-infinite/` du dépôt coop-anything (PR cranebeaker/coop-anything#282).

## Mauvaise connexion, bot, entrées abîmées de GObjects (2026-11-13, paquets v27)

- **Réseau dégradé simulé** (copies de test seulement, absent de la version joueurs) : `reseau.essai` à côté de la
  DLL, « perte=0.1 retard=0.15 gigue=0.06 rafale=3 », relu toutes les 0,5 s. Chaque paquet reçu (IP ou Steam) passe
  par `Livrer` : perdu (pertes en rafales, proportion totale réglée), ou retenu jusqu'à son heure d'arrivée (l'ordre
  peut changer) ; bilan au journal toutes les 5 s (« réseau simulé, 5 s : perdus, retardés »).
- **`essai_reseau.py`** (dans `essai_tout.py --complet`) : TWN2, cercle de la copie 1 vu par la copie 0 sans
  dégradation puis profils moyen (3 %, rafales de 2, 60 ms, 30 ms de gigue) et mauvais (10 %, rafales de 3, 150 ms,
  60 ms) ; coupure de 3 s en plein cercle ; puis TWN3 en profil mauvais : `essai_pilote` et `essai_ennemis`.
  Mesuré : écart moyen 5 / 11 / 20 unités (seuils 15 / 30 / 60), pertes mesurées 3,0-3,5 % et 9,1 %, coupure
  rattrapée en 0,3 à 0,6 s sans « nouvelle session ». Dégâts, boucliers et morts : envoyés en cumul, tiennent.
- **Défaut trouvé : paquets de positions des ennemis dans le désordre.** Rien ne les ordonnait : avec la gigue, un
  paquet arrivé après le suivant remettait des positions, un compteur de tirs et un point visé plus anciens (profil
  mauvais : balles rejouées 0,56 fois celles de l'hôte, sous le seuil de 0,6). Paquets v27 : un numéro par envoi
  (`PaquetPositions.Numero`), un paquet un peu plus ancien que le dernier reçu est écarté (noté au journal ; un numéro
  très inférieur = hôte relancé, repris). Après : 0,65 à 0,78. Le paquet de positions dépassait alors le tampon de
  réception (qui valait la taille du paquet des ennemis) : `TailleMaxPaquet` = 1200 octets.
- **« Suit le point visé » d'`essai_pilote` instable depuis le 13/11, pas à cause du code.** Point visé décalé de
  300 unités : médiane de 12 à 59 du 4 au 12/11 (29 réussites de suite), puis le 13/11 de 30 à 192, sur réseau normal
  comme mauvais. Comparaison avec la DLL du 12/11 recompilée à part, en alternance : 23, 61, 164 (ancienne) contre 95,
  52, 74 (nouvelle) : même instabilité, donc pas une régression du code. Par ennemi : certains suivent de près
  (médiane 12), d'autres restent à 150-230 unités tout le temps du décalage ; qui tire pendant ces 6 s change d'une
  fois à l'autre. Piste d'environnement : le second écran (BenQ) est détaché depuis 1 h 45 le 13/11, les deux copies
  partagent un seul écran (taille des fenêtres, images par seconde). À revérifier avec les deux écrans. Critère
  inchangé (médiane sous 80) ; le détail donne maintenant les médianes par ennemi. `essai_reseau` le relève sans le
  juger.
- **Copie 1 relancée qui parlait à l'ancienne** (trouvé avec le verrou ci-dessous) : `relancer_une.arreter` attendait
  que le processus tué disparaisse de la liste, pas qu'il soit fini ; le jeu tué gardait son tube un moment, et
  `essai_relance` parlait encore à l'ancienne copie 1 (son journal : nouvelle copie au menu, l'essai la croyait en
  jeu). `arreter` attend maintenant la fin du processus (poignée, 30 s au plus) et le verrou réessaie 60 s.
- **Bot** (`outils/bot.py`) : marche toujours (paquets v27) ; il te suit et ne tire qu'à moins de 25 m, donc rien ne
  se passe au départ de la gare tant que le joueur 0 ne bouge pas. Nouvelle option `--pres-des-ennemis` : les deux
  joueurs posés à 4-5 m du premier ennemi. Essai : 9 ennemis visés, 3 tués en 1 min 30, vie identique des deux côtés
  à chaque contrôle (26 sur 26).
- **Entrées de GObjects abîmées : cause très probable.** bi_sonde crée son tube avec un nombre d'instances illimité :
  deux jeux lancés dans la même copie (un resté ouvert : copie relancée hors de gamepool, voir 2026-11-12) servaient
  le même nom, et chaque connexion d'un essai tombait sur l'un ou l'autre. Une adresse lue dans un jeu était écrite
  dans l'autre (positions : des flottants), ce qui colle aux entrées relevées le 11/11 (mémoire « qui n'est plus un
  objet, flottants à la place des champs ») et aux plantages de ce jour-là, où les copies restées ouvertes étaient
  fréquentes. Plus revues depuis que les copies restantes sont arrêtées avant chaque lancement (4 séries complètes,
  3 essais des toniques le 13/11 : 0 entrée). Verrou ajouté (`sonde/tube_par_copie.h`, sources de bi_sonde non
  modifiées) : la première instance du tube est créée avec `FILE_FLAG_FIRST_PIPE_INSTANCE` (réessayé toutes les
  0,5 s pendant 60 s, sur le fil du serveur de bi_sonde), un second jeu dans la même copie n'a pas de sonde.
  Vérifié : 3 jeux lancés dont 2 dans la copie 0, 8 connexions arrivent toutes au jeu d'origine. Non prouvé : on n'a pas reproduit la corruption avec deux jeux (ça abîmerait la copie exprès).
  Garde `ClasseSaine` gardée ; elle note maintenant si l'entrée vient des objets mis en racine par le préchargement
  de Booker (`ObjetsGardes`), l'autre piste envisagée.
- Paquet joueurs **0.14** (paquets v27) : `local\paquet\BioShockInfiniteCoop.zip`, mode d'emploi mis à jour (version,
  mauvaise connexion essayée).
- Série complète du 13/11 (avant les deux derniers correctifs) : 18 sur 21. `essai_relance` (copie qui parlait à
  l'ancienne, corrigé : 2 sur 2 ensuite), `essai_options` (collisions OUI, conséquence du précédent : OK ensuite),
  `essai_pilote` (« suit le point visé », voir plus haut). `essai_reseau` OK dans la série. Pas de nouvelle série
  complète après les correctifs.

## Tous les aspects sous essai automatique (2026-11-11)

- **Nouveaux essais** (dans `essai_tout.py`) :
  - `essai_toniques.py` (BW2) : le joueur 0 lance les 8 toniques, bref puis maintenu ; chez le partenaire, chaque
    projectile lancé doit être reçu avec le même gabarit, chaque effet envoyé rejoué et allumé, et selon le tonique :
    explosion (Devil's Kiss), pièges posés avec leur effet d'état, volée de corbeaux (acteur), éclair et arcs de Shock
    Jockey. Charge (pas encore partagé) et Undertow maintenu (rien sans ennemi à attraper) : relevés sans critère.
    Relevé `toniques.essai` ajouté au module (chaque projectile, piège, arc et effet écrit au journal, sinon seulement
    les premiers de chaque sorte). Pièges de l'essai : un premier tonique mis en main ouvre une vidéo puis une fenêtre
    d'explication qui mettent le jeu en pause (validées, `sans_pause`) ; Charge bloque les lancers suivants (lancé en
    dernier) ; l'éclair de Shock Jockey ne touche les planches qu'entre 170 et 180° de lacet (lacets fixés par tonique).
  - `essai_options.py` (BW2) : le vrai menu pause au clavier (touches postées à la fenêtre de la copie 1, sans
    premier plan : Échap, 2 flèches + Entrée = MULTIJOUEUR, k flèches + Entrée = k-ième entrée, le curseur revient en
    haut après chaque choix). PAUSE AU ALT-TAB : OUI = pause et heure arrêtée à la perte du focus (messages postés),
    NON = rien ; COLLISIONS : OUI = arrêté à 119 unités du Booker, NON = traversé ; TIR ALLIÉ : OUI = points perdus,
    bouclier d'abord, NON = rien.
  - `essai_tourelle.py` et `essai_possession.py` aussi dans l'autre sens (`--depuis 1`).
  - Avec `--complet` : `essai_coop.py` aussi en `--mode-joueur` (IP) et `--mode-steam` ; il arrête d'abord les copies
    restées ouvertes (sinon « nouvelle partie » attendait 240 s pour rien) et une nouvelle partie ratée le fait échouer.
  - `ecart_ennemis.py` écrit son `resultat.json` (`_ecart`).
- **Défauts trouvés par ces essais, corrigés** :
  - **Bouclier qui se remplissait aussitôt** : écrire `XShield` ne suffit pas, le jeu le remplit en moins d'une
    demi-seconde (vitesse de recharge pleine) faute de « coup reçu ». La fonction du jeu qui note un coup
    (`FUN_0094a5e0`, `__fastcall`, pion dans ECX : `TimeLastHarmed` +0x2614 et heure de reprise de la recharge +0x2618,
    4 s plus tard) est maintenant appelée (`NoterCoupRecu`, premiers octets vérifiés) avant de retirer des points, pour
    le tir allié et pour les dégâts décidés chez l'hôte.
  - **Tir allié démesuré** : un tir de fusil à pompe comptait 4 500 points (moyenne des `DamageStimuli`, faits pour
    les ennemis) et laissait le partenaire à 1. Ramené par le même rapport que le jeu applique aux tirs des ennemis sur
    le joueur (`EchelleTirAllie` = 0,35, mesuré par essai_pilote) : 1 575 points, bouclier d'abord.
  - **Projectile déjà fini à son premier paquet** (Possession guidée qui touche tout de suite) : rien n'était montré
    chez le partenaire ; son explosion est maintenant jouée.
  - **Objets à classe fausse dans GObjects** (0xCCCCCCCC, 0xFFFFFFFF : vu deux fois dans la série, après un tonique
    mis en main pour la première fois) : lire le nom de leur « classe » plantait à chaque balayage, trois exceptions
    du tick et le module coop s'éteignait (en vraie partie : plus de coop). Tous les balayages de GObjects sautent
    maintenant un objet dont l'indice propre ne le désigne pas ou dont la classe n'est pas un objet vivant
    (`ClasseSaine`, les premiers relevés notés au journal : entrées qui pointaient sur de la mémoire réutilisée,
    flottants à la place des champs, pendant plus de 90 s après Charge mis en main ; adresse vérifiée avant toute
    lecture, `AdressePlausible`). La commande `objets` de la sonde (kit, pas modifié) échoue tant que ces entrées sont
    là : l'essai des toniques ferme les fenêtres d'explication par la touche Entrée postée, la sonde en secours.
  - **Dégâts en double des balles perdues entre ennemis** : chez le client, un ennemi sans cerveau qui rejoue un tir
    de l'hôte par sa vraie arme blessait parfois un autre ennemi ; ces dégâts, partagés, arrivaient chez l'hôte en plus
    des siens (possession : l'ennemi posé perdait 15 points, « dernier blesseur XHuman_5 » chez le client ; 2 essais sur
    5). Une blessure dont le dernier blesseur (`XPawn.LastDamager`) est un ennemi piloté par l'hôte est annulée chez le
    client (`BlesseParEnnemiPilote`), comme celles de la tourelle recopiée. Après : possession 5 sur 5, essai_pilote
    inchangé (points perdus 0,38 fois l'estimation).
  - Essai de la possession : il lisait n'importe quelle ligne « rendue » (0 touche annulée affiché pour 80) ; il lit
    maintenant la ligne « touches sans effet » et garde les journaux des copies. Essai des options : un réglage ou
    l'ouverture de la page refaits jusqu'à 3 fois (une touche postée se perd parfois juste après un tir).
- **Copie restée ouverte (2026-11-12)** : `essai_relance` relance la copie 1 hors de gamepool ; avec `--garder`, le
  « gamepool down » de fin des essais BW2 la laissait tourner, sa sonde répondait à la place de la nouvelle copie (en
  jeu, jamais d'écran « Appuyer sur une touche ») et synchro puis ennemis échouaient après 600 s d'attente.
  `demarrer.demarrer` arrête maintenant toute copie restante avant de lancer ; en filet, une copie sans premier écran
  après 150 s est relancée une fois (journaux gardés dans `local/essais/blocages_au_demarrage`).
- **Mode Steam à un seul compte** : les deux copies ont le même SteamID et Steam remet chaque paquet à celle qui lit
  la première (copie 0 : 14 à 38 paquets reçus en tout, copie 1 : 420). L'écart de la marionnette y dépend du hasard
  (4,6 un jour, 70,6 le suivant) : `essai_coop.py --mode-steam` juge maintenant que Steam porte les paquets (au moins
  100 reçus) et plus la synchro. La vraie synchro par Steam reste à essayer avec deux comptes.
- **Outils** : `plantage.log` donne le module et le décalage de l'adresse fautive (`[d3d11.dll+3bafa]`) et les
  adresses de la pile dans ce module ; `compiler.bat` écrit `sonde\build\d3d11.map` (adresse préférée 0x10000000) pour
  retrouver la fonction.
- **Toujours sans essai automatique** : l'aérotram (monter demande la vraie touche Espace, fenêtre au premier plan),
  deux vrais PC, la perte et la latence du réseau.

## Essai de synchro du joueur stabilisé (2026-11-07)

- Constat : `essai_synchro.py` échouait souvent (6 fois sur 9 du 5 au 7/11 : un « saut » de la marionnette en
  courant ou en avançant, une animation de chute absente au saut, des à-coups en avançant en tournant). Relevés : à
  chaque fois, la marionnette suivait le joueur ; c'est le parcours de l'essai qui variait.
  - Le joueur finissait pas de côté et diagonales contre des obstacles, à un endroit qui changeait d'un essai à
    l'autre (pas de côté à droite 124 unités/s au lieu de 500). Ensuite, soit il restait bloqué pendant la course (13
    à 27 unités/s), soit il courait jusqu'à un mur. L'arrêt net comptait comme un saut de la marionnette, qui le suit
    avec 60 ms de retard (966 unités/s, moins que le joueur en course). Puis il sautait sous un obstacle : 8 à 63
    unités de haut au lieu de 200, pas d'animation de chute.
  - En avançant en tournant, le pilote réécrivait le regard à chaque tour de boucle : la boucle allait deux fois moins
    vite, et le joueur n'avançait qu'à 92 unités/s (une seule image de retard de la marionnette donnait 1 à-coup sur 8).
- L'essai repose maintenant le joueur à son point de départ avant chaque groupe de mouvements, regard tourné pour avoir
  de la place (0°, ou 45° pour les pas de côté et les diagonales). Le regard est réécrit au plus toutes les 30 ms. Un
  saut compare la marionnette au joueur des 0,45 s d'avant, et les à-coups demandent au moins 10 relevés en mouvement.
  Vitesses du joueur obtenues : avancer et courir 700, pas de côté 470 à 525, diagonales 435 à 520, en tournant 480.
  Neuf essais de suite réussis.
- Le mod n'a pas changé : la marionnette n'était pas en faute.
- Deux autres essais de la série corrigés le même jour :
  - `essai_coop.py` (cercle) : une pose de la marionnette lue à (0, 0, 0) par la sonde (68 091 unités d'écart) faisait
    passer l'écart moyen de ~5,5 à 407 ; relevé écarté maintenant, comme dans `essai_synchro.py`.
  - `essai_possession.py` : l'ennemi posé derrière la tourelle n'y restait que 15 s sur ~23, puis allait dans le combat ;
    il a perdu 15 points deux fois en série complète, jamais seul (9 essais avec relevé de sa vie). Il reste maintenant
    posé pendant toute la possession, et l'essai note quand il perd de la vie. Cause probable (tir perdu d'un autre
    ennemi), pas prouvée : l'échec ne s'est pas reproduit.

## Demi-tours sur place bloqués chez le client (2026-11-06, paquets v26)

- Constat (après v25) : chez le client, 7 à 27 demi-tours sur place en 90 s sans pareil chez l'hôte. Relevés en
  mémoire sur les deux copies : au départ (le graphe d'action du client part une ou deux images après l'hôte, voit
  son cap tourner sous lui, l'hôte partant en tournant, et pivote pour revenir), en marche (il finit un départ quand
  l'hôte court déjà, joue l'arrêt une seconde trop tard en pleine marche à reculons, puis repart en pivotant), et
  autour des gestes.
- Règle du demi-tour (exe désassemblé : `FUN_00bfb790`, validation de `XAction_TurnTo` ; `FUN_00bf7c60`, celle des
  départs `XAction_IdleMoveTransitionState`) :
  - avec une direction de pilotage (`ActionContext.DesiredSteeringParams` non nulle), demi-tour si le cap s'écarte de
    plus de `MoveDirectionTurnTresholdDeg` (30°, propriété de l'action, partagée par tous les ennemis de la copie,
    relue telle quelle et pas précalculée : le paragraphe v25 plus bas se trompait) ;
  - sans, vers la cible de face, sinon de visée, sinon de regard : seuil de la cible
    (`XAnimationTrackerTargetEntry.TurnToThresholdOverride`, +0x58, s'il est positif ; -1 partout), sinon celui de
    l'action (visée 50°, regard 65°).
- Maintenant :
  - l'hôte envoie `Signes` (un octet, remplace `Freine`) : `SignePivote` quand l'ennemi joue une séquence
    `TurnInPlace` ;
  - chez le client, tant qu'un ennemi est piloté, le seuil en mouvement des `XAction_TurnTo` passe à 180° (rendu à la
    fin) ;
  - sur chaque ennemi piloté, le seuil de ses cibles de visée et de regard passe à 180°, sauf quand celui de l'hôte
    pivote : il pivote alors comme lui. Rendu à son IA : -1.
- `SigneFreine` (accélération de l'hôte nulle) tenu tant qu'il dure : sans accélération, l'hôte ne marche pas, même en
  mouvement. Il s'arrête, ou une animation le porte (glissement lent, 59 à 121 unités/s, sur la pose de repos). Relevé
  à la gare (90 s, ennemis en mouvement) : sans accélération, vitesse stable 474 fois, jamais de séquence de marche ;
  avec, 301 fois, toujours. En v25, le client le gardait immobile au plus 1 s, puis le faisait marcher : départ et
  arrêt de trop, souvent juste après un geste. Le client le garde maintenant immobile tant que l'hôte n'accélère pas ;
  la limite d'1 s ne vaut plus que pour « arrivé » seul. (Essayé et écarté le même jour : « freine » seulement si la
  vitesse baisse, qui faisait marcher le client pendant ces glissements.)
- Mesure (trois combats de 90 s, transitions du client sans pareil chez l'hôte à ±0,7 s) :

  | Version | Demi-tours | Arrêts | Départs | Total |
  |---|---|---|---|---|
  | v25 | 27 | 36 | 11 | 74 |
  | v26 sans le blocage | 18 | 39 | 17 | 74 |
  | v26 avec le blocage, freine limité à 1 s | 2 | 23 | 7 | 32 |
  | v26 | 1 | 2 | 2 | 5 |

  Arrêts joués 0,04 à 0,06 s après l'hôte (médianes). Le seuil en mouvement seul, écrit en mémoire, donnait 18 demi-tours
  contre 37 sur deux combats.
- Limites :
  - le client rejoue une partie seulement des demi-tours de l'hôte (trois combats : 4 contre 7 ; le cap suit quand
    même). Essayé et écarté : seuil à 1° pendant que l'hôte pivote (11 contre 5 : demi-tours en trop) ;
  - les arrêts en marchant d'un ennemi qui part et s'arrête en boucle ont été vus joués environ 0,3 s après l'hôte
    (une fois, sur un combat).
- Essai : `essai_marche.py` vérifie que le blocage est actif, que le client fait au plus les demi-tours de l'hôte
  plus 4, et au plus 1,5 fois ses départs et ses arrêts plus 10 (avant : 2,5 fois). Copies de test, à côté de la
  DLL du client : `sans_pivot.essai` coupe le blocage ; `freine_limite.essai` rend la limite d'1 s de la v25.

## Demi-tours sur place et arrêts des ennemis chez le client (2026-11-05, paquets v25)

- Constat : chez le client, les ennemis pilotés par l'hôte faisaient 29 à 74 demi-tours sur place (`TurnInPlace`) en
  90 s de combat à la gare, contre 0 à 9 chez l'hôte, et jouaient leurs arrêts 0,5 à 0,6 s après l'hôte.
- Cause 1, la cible du suiveur de face (`ActionModel.FaceTracker`, ses `TrackTargetEntries`) : relevée en mémoire sur
  les deux copies, chez l'hôte les ennemis n'en ont pas ; chez le client, celle que leur IA d'ici avait choisie avant
  d'être suspendue (le joueur d'ici), gardée tant qu'ils sont pilotés. Le graphe d'action les faisait pivoter vers
  elle. Le client l'efface maintenant (acteur nul, comme chez l'hôte) et la rend à l'IA si c'est toujours le joueur d'ici.
  Désactiver l'entrée (`bIsEnabled`) faisait pire (51 et 96 demi-tours contre 30 et 35).
- Cause 2, les arrêts en retard : chez l'hôte, l'accélération de l'ennemi tombe à zéro quand commence sa séquence
  d'arrêt, vitesse encore pleine ; « arrivé » (`HasArrived`) vient 0,15 à 0,3 s plus tard, ou pas du tout. Le client
  attendait que la vitesse tombe (0,55 s), en gardant l'ennemi en pilotage manuel, donc en accélération. L'hôte envoie
  maintenant `Freine` (v25, un octet) ; dès qu'il freine (ou est arrivé), le client traite l'ennemi comme immobile (au
  plus 1 s s'il bouge encore). Arrêts joués 0,03 à 0,06 s après l'hôte au lieu de 0,53 à 0,57.
- Mesure (outil de relevé hors dépôt : chaque départ, arrêt et demi-tour du client sans pareil chez l'hôte à ±0,7 s,
  trois combats de 90 s chacun) : rien, 119 transitions sans pareille (dont 52 demi-tours) ; cible effacée, 91 (34) ;
  cible effacée et `Freine`, 62 (23).
- Essayés et écartés : but du pilotage manuel 6 ou 10 m devant comme celui de l'hôte au lieu d'une seconde (56 contre
  31 sans pareille sur deux combats) ; arrêt sur « arrivé » seul (sans effet sur le retard). Les seuils du graphe
  (`IdleToMoveAllowedYawOffsetDeg` 30°, `MaxHeadingYawOffsetDeg` 110° des `XAction_IdleMoveTransitionState`) sont
  partagés par tous les ennemis de la copie et précalculés en cosinus au chargement : pas touchés (celui de
  `XAction_TurnTo`, lui, est relu tel quel : voir v26).
- Limite (corrigée en v26, plus haut) : il en reste (7 à 19 demi-tours en 90 s contre 0 à 6 chez l'hôte). Surtout au départ : l'hôte part de
  l'arrêt par une séquence qui le met elle-même en mouvement (`IdleToRunR180`), le client ne sait qu'il part que
  quand la vitesse de l'hôte passe 20 unités/s, et son graphe choisit alors un demi-tour puis la course. Une partie des
  arrêts et départs sans pareille sont autour des actions rejouées (fin du geste ici avant ou après celle de l'hôte).
- Essai : `essai_marche.py` vérifie que la cible est effacée et que le client fait au plus 2 fois les demi-tours de
  l'hôte plus 25 (sans l'effacer, 30 à 48). Copies de test : `sans_face.essai` et `sans_arret.essai` à côté de la DLL
  du client coupent chaque réglage.

## Gestes des ennemis joués sur place chez le client (2026-11-05)

- Constat : les séquences jouées sur le nœud Matinee gardent le déplacement de leur os racine dans la pose. Pendant un
  pas de côté, une esquive ou une manœuvre rejoués (v23), le corps de l'ennemi s'éloignait de son pion (qui suit déjà la
  position de l'hôte), puis y revenait d'un coup. Mesuré en combat à la gare (écart bassin - pion à l'horizontale) :
  chez l'hôte, 95 % des relevés sous 37 unités (au plus 134) ; chez le client pendant les gestes, 95 % sous 233 à 281
  (jusqu'à 589, près de 6 m).
- Réglages regardés : le maillage ignore déjà le mouvement de racine (`RootMotionMode` 2) et le réseau Morpheme ne
  l'extrait pas (`OutputRootMotionTranslationX/Y/Z` faux ; les mettre à vrai ne change rien). Ce qui marche :
  `AnimNodeSlot.SetRootBoneAxisOption(1, 1, 0)` (X et Y écartés, Z gardé) : course jouée sur le nœud, 2 unités au lieu
  de 4 m ; pas de côté, 128 au lieu de 591 ; jambes toujours animées. `bForceDiscardRootMotion` du maillage marche aussi,
  mais pour tout le corps.
- Le réglage ne vaut que pour l'emplacement en cours du nœud (`CustomChildIndex`), et le nœud en a deux, qu'il alterne
  quand deux gestes se suivent de près : la DLL les règle tour à tour avant chaque geste, et les remet à 0 quand
  l'ennemi est rendu à son IA.
- Essayé et écarté : rejouer aussi la marche de l'hôte sur ce nœud, maintenant que le corps reste en place. Le nœud
  remplace tout le corps : l'ennemi accroupi qui visait se redresse et court les bras ballants (capture). La marche
  reste donc pilotée par le modèle de mouvement (v24).
- Essai : `essai_actions.py` vérifie maintenant aussi l'écart pendant les gestes (au plus 120 dans 95 % des cas) :
  74 (au plus 134, comme chez l'hôte) ; sans le réglage (`sans_surplace.essai` à côté de la DLL du client), 281 (au
  plus 554), et l'essai échoue.

## Marche des ennemis chez le client comme chez l'hôte (2026-11-05, paquets v24)

- Constat : les jambes d'un ennemi ne suivent pas sa vitesse. Son modèle d'action choisit départs, marche, course,
  marche à reculons et arrêts d'après son modèle de mouvement (`XPawn.ActionModel.MovementModel`), que son cerveau
  tient à jour. Coupé du cerveau chez le client (v18), ce modèle restait celui d'avant : ancien trajet recalculé à
  chaque image, jamais « arrivé », pédalage en avant. Mesuré à la gare (90 s de combat, transitions vues pendant le
  pilotage) : 148 à 228 départs et autant d'arrêts chez le client contre 16 à 36 chez l'hôte (un ennemi immobile
  repartait et s'arrêtait sur place en boucle), et aucune marche à reculons quand l'hôte reculait.
- Maintenant, l'hôte envoie avec la position l'allure de chaque ennemi (`Allure`, un octet : pédalage, 2 à reculons ;
  type de mouvement ; arrivé ; intention). Le client écrit à chaque image sur l'ennemi sans cerveau :
  - immobile chez l'hôte : « arrivé » (`HasArrived`) et mouvement gelé (`bMovementIsFrozen`) ;
  - en mouvement : pilotage manuel (`bManualSteeringMode`) vers un point une seconde devant, dans le sens de sa vitesse,
    pédalage, type de mouvement, intention et pédalage de combat (`bManageSmartCombatTrackPedalMoveType`) de l'hôte,
    et l'accélération du pion ;
  - son cap glissé vers celui de l'hôte au lieu d'être posé d'un coup 15 fois par seconde (les à-coups étaient pris
    pour des virages).
- Essayés et écartés : écrire `DesiredRotation` (plus de demi-tours sur place) ; rejouer la locomotion de l'hôte sur le
  nœud Matinee comme les actions (ces séquences déplacent le corps jusqu'à 3,5 m de son pion, puis il revient d'un
  coup ; corrigeable depuis, voir plus haut, mais le nœud remplace tout le corps).
- Essai : `python -I outils\essai_marche.py` (dans `essai_tout.py`) : départs 26/20 et arrêts 21/40 (hôte/client) ;
  sans l'allure (`sans_allure.essai` posé à côté de la DLL du client), 36/176 et 31/178, et l'essai échoue. La marche
  à reculons est recopiée le plus souvent (selon les combats, de 2 sur 7 à 18 sur 18).
- Demi-tours sur place (`TurnInPlace`) : 29 à 74 en 90 s de pilotage chez le client, contre 0 à 9 chez l'hôte ; en
  grande partie corrigés depuis (v25, voir plus haut). Enquête :
  - Où : surtout quand l'ennemi se remet en marche dans une autre direction. L'hôte démarre en tournant
    (`IdleToRunR180`, puis course) ; le client fait d'abord un demi-tour sur place. Le cap du client est pourtant celui
    de l'hôte à quelques degrés près.
  - Le trajet figé de l'IA d'ici n'est pas la cause (exe désassemblé le 5/11, voir plus bas) : la distance qui reste
    (`PreActionModelUpdatePathingDistanceRemaining`, 0 ou 2 000 à 4 900 unités à l'arrêt chez le client) ne sert qu'à
    choisir marche ou course.
  - Où, plus précisément (relevé en mémoire sur les deux copies, 75 s) : souvent un arrêt tournant chez le client
    (`WalkFwdToIdleR_TurnL90`) quand l'hôte s'arrête droit, puis un demi-tour sur place ; ou un demi-tour à l'arrêt,
    cap de l'hôte immobile, sans que direction de pilotage (`DesiredSteeringParams`), `MoveToTarget`, but ou drapeaux
    du modèle de mouvement ne changent. Le demi-tour va du côté du joueur du client 18 fois sur 21 (chez l'hôte, du
    côté de l'un ou l'autre joueur 8 fois sur 13) : l'ennemi du client suit sa propre cible, choisie ici.
  - Essayé le 5/11, sans effet (comparaisons sur 2 à 4 combats) : `DesiredRotation` égale au cap ;
    `InPlaceTurnThresholdDeg` à 360 ; `CurrentTrackerConfig` comme chez l'hôte (0 au lieu de 1) ; `KynapseResetTime`,
    `bMovementIsLocked`, `XPawn.OnStopMoving` pour effacer le trajet ; ne prendre l'ennemi que quand son IA d'ici n'a
    plus de trajet (avec : 74 et 29 demi-tours, sans : 40 et 34). Écart de visée et corps identiques des deux côtés.
    Puis, après le désassemblage : garder le pilotage manuel à l'arrêt, but 2 m devant (avec : 42 et 29, sans : 58 et
    42, dans le bruit, retiré) ; `MaxHeadingYawOffsetDeg` des états repos/départ du graphe d'action
    (`Gen_Human_LowerBody.XAction_IdleMoveTransitionState_*`, 110°) à 180 chez le client (52 contre 60 : sans effet,
    sans doute recopié à la création de l'ennemi).
  - Piste suivie ensuite : la cible suivie par le graphe d'action à l'arrêt ; c'était celle du suiveur de face (v25).
  - Désassemblage (Ghidra 12.2 et Java 25 portables dans `%USERPROFILE%\outils-re`, hors dépôt ; exe sans ASLR,
    base 0x400000, adresses valables en jeu) :
    - `FUN_00bddfc0` : mise à jour du modèle d'action (`XActionModel`). Appelle `FUN_00a197f0`, mise à jour du modèle
      de mouvement, puis `FUN_00bd81f0`, qui remplit le contexte d'action (`ActionContext`, ou `QueryContext`).
    - `FUN_00a13820` : écrit la distance qui reste (+0x2E4). Elle vaut `FUN_00a12730`, soit le plus grand du chemin
      Kynapse et de la ligne droite vers `TargetLocation`, si `HasArrived` ou si `FUN_00a123a0` ; sinon 0. Sert à
      forcer la marche près du but (`MinDistanceToRun`, +0xB8, `CurrentForcedWalkDistance`).
    - `FUN_00a10620` : ne recopie dans le contexte que le type de mouvement.
    - `FUN_00964740` : règle du demi-tour du bas du corps (`InPlaceTurn` quand le cap s'écarte de plus de
      `InPlaceTurnThresholdDeg`, 60°, de `TPLowerBodyFacingYaw2B`). Elle est appelée par `FUN_00974140` (tick du
      pion), mais pas pour ces ennemis : écart au-delà de 60° chez l'hôte sans demi-tour.

## Actions des ennemis rejouées chez le client (2026-11-04, paquets v23, étape 4)

- Constat : les ennemis sont animés par un réseau Morpheme (`XMorphemeNetwork`, en `Animations` du maillage). Relevé
  sur 30 s de combat à la gare (fichier `anims.essai` à côté de la DLL : chaque changement des séquences en cours,
  `CurrentlyActiveSequences`, écrit dans `coop.log`) : chez le client, l'ennemi sans cerveau marchait, s'accroupissait
  et tirait comme chez l'hôte (l'animation de tir vient de la vraie arme), mais rechargement, pas de côté, manœuvres
  vers une position de tir (`MoveToFire_Crouch`...), provocation, coups de matraque et réactions aux balles ne jouaient
  que chez l'hôte.
- Maintenant, l'hôte relève à chaque image la séquence d'action de chaque ennemi (tout sauf locomotion, accroupi,
  visée, tir, mort et animations additives) et l'envoie avec sa position (`Action` : empreinte de « jeu:séquence »,
  `ActionNumero` : compté à chaque nouvelle action ; le paquet porte 18 ennemis au lieu de 20). Le client la joue sur le
  nœud Matinee du réseau (`SlotNode`, `AnimNodeSlot.PlayCustomAnim` par le nom de séquence) ; fin de l'action chez
  l'hôte : `StopCustomAnim`. Vérifié sur les os : pendant un rechargement rejoué, la main gauche passe de 86 à 33 unités
  du bassin.
- Les manœuvres, pas de côté et provocations sont dans des jeux d'animations que le maillage du client n'a pas encore
  (son IA ne s'en est pas servie) : le jeu est greffé au maillage (`AnimSets`, comme pour la marionnette), puis
  l'action rejouée.
- Essai : `python -I outils\essai_actions.py` (dans `essai_tout.py`) : 40 s de combat, 37 à 61 actions envoyées,
  31 à 50 jouées chez le client, aucune refusée ; nœud Matinee vu en lecture sur les 6 ennemis ; aucun plantage.
- Limites : la couverture des ennemis de ce jeu, c'est s'accroupir (v20) et les manœuvres `MoveToFire` (rejouées) ;
  pas de couverture « collée au mur ». Les arrêts et départs de la marche du client restent un peu plus hachés que
  chez l'hôte (transitions `WalkFwdToIdle` en plus), et la marche à reculons de l'hôte devient une marche avant
  (corrigés en v24, voir plus haut).

## Tourelles détruites partagées (2026-11-03, paquets v21, début de l'étape 5)

- Constat (gare, `XTurret_0`) : détruite chez l'hôte (épave, `ReplicatedTurretState` 6, `CurrentHealth` 0), la
  tourelle restait intacte chez le client et continuait de lui tirer dessus. Écrire la vie à 0 ou appeler `KilledBy`
  ne la détruit pas ; seules de vraies balles le font.
- Maintenant, chaque copie relève ses tourelles (classe `XTurret`, même chemin des deux côtés ; relevé à l'arrivée
  dans le monde puis toutes les 10 s) et envoie 2 fois par seconde celles qui sont mortes chez elle (paquet BICT).
  L'autre éteint les siennes : `CurrentHealth` 0, `ReplicatedTurretState` 6, puis `XReplicatedEvent
  ReplicatedTurretState` (la mise à jour prévue pour le réseau du jeu) : dôme éteint, plus de cible ni de rafale.
  Pas d'explosion ni d'épave de ce côté-là.
- Les tirs des tourelles vivantes restent locaux : chacune tire sur le joueur de sa copie (et sur la marionnette du
  partenaire, sans dégât), et le jeu de chacun décide des touches.
- Essai : `python -I outils\essai_tourelle.py [--depuis 1]` (dans `essai_tout.py`) : tourelle détruite par de vrais
  tirs dans une copie (joueur invincible, vie abaissée à 60), éteinte dans l'autre en 1,2 à 1,4 s, puis 4 s devant
  elle sans cible, sans rafale ni dégât. Passe dans les deux sens.
- Reste à faire : même cible des deux côtés, explosion visible chez celui qui ne l'a pas détruite.

## Tourelles possédées partagées (2026-11-03, paquets v22)

- Constat (gare) : Possession passe la tourelle dans le camp des joueurs pendant ~21 s (`FactionID` 3 -> 1,
  `MesmerizedByPawn` le lanceur, `HackingData.bHacked`), puis le jeu remet tout. Chez l'autre, elle restait dans le
  camp des ennemis et continuait de lui tirer dessus.
- Maintenant, le paquet BICT porte aussi les tourelles possédées par le jeu chez l'envoyeur et leur faction. L'autre
  copie écrit cette faction sur la sienne : elle vise les ennemis, plus le joueur ni la marionnette. Elle reprend sa
  faction quand le partenaire ne l'annonce plus possédée (fin de la possession, ou plus de paquet depuis 3 s).
- Pas de dégâts comptés deux fois : les balles de la tourelle recopiée touchent sans blesser. Un ennemi dont le
  dernier coup vient d'elle (`XPawn.LastDamager`) retrouve les points de l'image d'avant. Seule la tourelle du
  lanceur blesse, et ses dégâts arrivent par le partage habituel. (`TurretDamageModificationInfo.StandardDamageModifier`
  à 0 ne changeait rien.)
- Essai : `python -I outils\essai_possession.py [--depuis 1]` (dans `essai_tout.py`) : Possession lancée sur la
  tourelle dans une copie, recopiée dans l'autre en 0,3 à 0,6 s, aucune cible joueur, un ennemi posé derrière la
  tourelle ne perd rien (17 à 88 touches annulées), faction rendue en moins d'une seconde à la fin. Passe dans les deux
  sens.
- Limite : chez l'autre, seule la lumière du dôme passe au vert, pas le voile vert de la possession. Recopier les
  drapeaux d'état (`StateFlags` 0x280000) faisait planter la copie à la première balle reçue par la tourelle (le jeu y
  cherche le lanceur, absent) : retiré.

## Tirs des ennemis par leur vraie arme chez le client (2026-11-03, paquets v19, étape 3 du plan « l'hôte décide pour les ennemis »)

- **Principe** : un ennemi sans cerveau chez le client (étape 2) tire maintenant pour de vrai, à chaque tir qu'il fait
  chez l'hôte, vers le même point par rapport à la même cible (le joueur du client, ou la marionnette de l'hôte). Le jeu
  du client fait le reste : trace, murs et sol, touche ou non, dégâts au joueur du client (`LastDamager` = l'ennemi),
  éclair, son, traînée, impacts. Les dégâts de balles ne sont donc plus décidés par l'hôte : un joueur à couvert chez
  lui n'est plus touché sur une pose vieille de 0,15 s.
- **Chez l'hôte** : pour chaque tir d'un ennemi, son genre (vers le partenaire, vers l'hôte, autre, mêlée) et le point
  visé moins le centre de la cible (pieds + 90, même repère des deux côtés). Le point visé est celui de la trace
  (`LastTraceShotEndLocation`) ramené à la distance de la cible, depuis le vrai départ des traces
  (`XPawn.GetWeaponStartTraceLocation` : à hauteur des yeux, 105 au-dessus du centre debout, 45 accroupi). BICX v19 :
  entrée de 50 octets (point visé en `int16`, genre, part mêlée des dégâts), 20 ennemis au plus par paquet (1 018 o).
- **Chez le client** : `XWeapon.StartFireTowardLoc` puis `StopFire` dans la même image = une balle (mitrailleuse et
  pistolet). Ce qui a demandé des essais (copie 1, réponse vérifiée à chaque fois) :
  - l'arme d'une IA **ignore** le point passé à `StartFireTowardLoc`, `AimLocation`, `ModifiedAimLocation` et
    `ModifiedAimDirection` du modèle de précision, et la rotation du contrôleur ; suspendue, elle tire vers l'ancien
    point visé par son IA, même si le joueur bouge ;
  - elle tire dans l'axe du **suiveur de visée de l'animation** : `ActionModel.AimTracker.CurrentRotationWorld`
    (et `…WithSaccade`), **et ses suiveurs enfants** (`ChildTracker` : sans eux, une trace sur trois partait encore
    vers l'ancienne cible). On les oriente à chaque image (certaines traces partent à l'image suivante, et l'arme
    pointe ainsi vers sa vraie cible), depuis le vrai départ des traces ;
  - modèle de précision (`bDisableAccuracyModel`) et dispersion de l'arme (`SpreadModifierAttrib.CurrentValue`) coupés
    le temps du tir : la dispersion de l'hôte est déjà dans le point visé ;
  - un biais propre à chaque tireur (animation) est corrigé tir après tir : direction obtenue (départ → fin de trace)
    comparée à la direction voulue, la moitié de l'écart retirée aux suivants ;
  - l'arme refuse une balle trop proche de la précédente (cadence) : retentée aux images suivantes (jusqu'à 8), puis
    rejouée en effets ;
  - la **matraque** tirée ainsi bouge sans blesser : les coups de mêlée restent décidés par l'hôte (part `DegatsMelee`
    du cumul, retirée au joueur du client comme à l'étape 2).
- **Repli** : `ennemis=pilote` dans `coop.ini` = étape 2 (tirs en effets, dégâts de l'hôte) ; automatique si l'arme ne
  tire jamais en 40 essais ou lève une exception. Copies de test : fichier `decale.essai` à côté de la DLL du client
  (« dx,dy,dz », 300 en X si vide) = point visé décalé, chaque tir noté au journal ; `dispersion.essai` = dispersion
  de l'arme gardée (comparaison).
- Essai : `python -I outils\essai_pilote.py` (dans `essai_tout.py`), tourelle de la copie 1 coupée :
  - autant de balles des deux côtés : 0,8 à 1,0 fois celles de l'hôte (baisse d'`AmmoCount`, recharges écartées) ;
  - tirs par la vraie arme : 80 à 145 en ~25 s, refusés 0 à 20 % (avant la file d'attente : 25 %) ;
  - `decale.essai` « 300,0,0 » : l'arme suit, le point visé est à 13 à 33 unités (médiane) de la trajectoire, contre
    ~300 avant de trouver le suiveur ; « 0,0,-700 », sous le sol : **toutes** les balles s'arrêtent au sol
    (z ≈ −3 253 pour un joueur à −3 076), bien avant le point visé ;
  - repli si l'hôte se tait, reprise, mort venue de l'hôte : comme à l'étape 2.
  Vu à l'image (copie 1) : traînée de balle et indicateur de coup reçu, bouclier vidé.
- **Mesure des dégâts** (bilan de `coop.log` : « tirs par la vraie arme N (refusés R ; vers moi M, arrivés sur moi
  A), dégâts comptés chez l'hôte H ; mon joueur a perdu P ») : environ la moitié des balles tirées vers le joueur du
  client finissent sur lui (62 % depuis les suiveurs enfants ; ~30 points chacune, mitrailleuse), contre ~75 % de
  « touches » comptées chez l'hôte, qui
  prend un cylindre de 40 unités de rayon, plus large que le corps. Le joueur du client perd donc 0,35 à 0,7 fois ce
  que l'hôte compte (300 à 600 points par 5 s à la gare, contre 500 à 1 200 à l'étape 2). C'est le jeu du client qui
  tranche, avec les vrais volumes de touche ; à surveiller en partie réelle (difficulté ressentie).
- **Accroupis** (paquets v20, début de l'étape 4) : un ennemi accroupi chez l'hôte (`bIsCrouched`, à couvert, 5 à 12 %
  du temps à la gare) l'est aussi chez le client : drapeau `EnnemiAccroupi` dans BICX, `bIsCrouched` écrit sur
  l'ennemi sans cerveau (l'animation suit, vu à l'image : soldat agenouillé). Chez l'hôte son cylindre est réduit
  (135 → 75) et son centre 60 plus bas ; chez le client le cylindre reste debout, on remonte donc le centre de 60
  (écart mesuré : 60 exactement, pieds au sol). Accord des deux côtés : 33 relevés sur 34 (essai_pilote : ≥ 70 %).
- **Limites connues** : une erreur de visée résiduelle de 15 à 35 unités à 15 m ; un tir vers une cible « autre » (ni l'un ni l'autre joueur : ennemi possédé, leurre) reste
  en effets ; les balles du client peuvent toucher un autre ennemi sur leur chemin (tir ami de l'IA, comme dans le jeu),
  et cette mort part alors du client ; les tourelles tirent toujours pour leur compte dans chaque copie (étape 5) ; pas
  de recul, de couverture ni de coup de matraque visible (étape 4).

## Ennemis sans cerveau chez le client (2026-11-02, paquets v18, étape 2 du plan « l'hôte décide pour les ennemis »)

- **Chez le client**, un ennemi passe sous l'autorité de l'hôte (cerveau `XAIController.bIsSuspended`, corps
  `Physics` 0) quand, depuis 0,5 s : l'hôte le dit « pilotable » (en combat chez lui, hors séquence de scénario
  `PlayingScriptedSequence`, seul vivant de son générateur, pas possédé, partenaire ciblable), le client l'a vu
  lui-même passer en attaque (sa Kismet a vu le combat) avec son arme en main (coupé avant, il courait les mains vides),
  et c'est le même des deux côtés (autant de morts de son générateur : `Rang` dans BICX). Il recopie alors à chaque
  image la position, le cap et la vitesse de l'hôte (la vitesse fait jouer la course).
- **Ses tirs** chez l'hôte (compte de `LastFiredTime` par ennemi, dans BICX) sont rejoués chez le client en effets :
  éclair `MuzzleFlashPrimary` du modèle d'arme vu de l'extérieur et son, sur l'acteur de son arme, qu'il faut d'abord
  poser devant lui (cet acteur reste où l'arme est apparue, à 35 m ; seul le maillage suit la main).
- **Dégâts** : ceux que l'ennemi fait chez l'hôte à la marionnette (cumul par ennemi, BICX) sont retirés au joueur du
  client, bouclier puis vie, au plus 400 par image. S'ils le tuent : `XKilledBy` avec l'ennemi pour tueur, l'écran de
  mort habituel (essayé : la porte du bureau, puis la reprise). Une seule source par ennemi : rendu à son IA, il blesse
  lui-même, et le cumul de l'hôte est ignoré ; à chaque prise d'autorité, ce qui a été cumulé avant ne compte pas.
- **Retour à l'IA du client** : tout de suite s'il est projeté, soulevé ou possédé ici, change de section ou n'est plus
  le même ; après 1 s si l'hôte ne le propose plus (plus en combat, scénario, partenaire mort ou caché) ; dès que
  l'hôte se tait 1 s. Mort venue de l'hôte : réveillé, puis tué. Le joueur du client le tue normalement.
- Réglage : `ennemis=cible` dans `coop.ini` de l'hôte = étape 1 seulement (ennemis avec leur cerveau des deux côtés) ;
  `ennemis=jumeaux` = avant l'étape 1. Copies de test : fichier `muet.essai` à côté de la DLL de l'hôte = plus de
  positions envoyées (essai du repli).
- BICX v18 : entrée de 40 octets (drapeaux, rang, tirs, dégâts au partenaire), 24 ennemis au plus par paquet (les plus
  proches de l'un des deux joueurs, et non plus du seul hôte).
- Essai : `python -I outils\essai_pilote.py` (ajouté à `essai_tout.py`) : à la gare, les 6 ennemis
  sans cerveau chez le client en ~2 s, leurs armes ne tirent plus d'elles-mêmes, écart de position médian ~0, dégâts
  de l'hôte reçus (500 à 1 200 par 5 s, contre 1 070 à 1 450 de l'IA du client à l'étape 1), tirs rejoués (15 à 45 par
  5 s) ; `muet.essai` : tous rendus à leur IA en moins de 3 s, repris en moins de 1 s au retour ; un ennemi tué chez
  l'hôte meurt chez le client. Vu à l'image : mitrailleur sans cerveau qui tire, éclair au canon. Les vagues
  suivantes partent bien des deux côtés.
- Coût mesuré (bilan de `coop.log`, « suivi des ennemis ») : 0,2 à 0,3 ms par image en combat ; tests de classe
  (`EstA`) gardés par classe, propriétés lues une fois.
- **Limites connues** : les ennemis sans cerveau ne font que courir et viser (pas de recul, de pas de côté, de mise à
  couvert ni de coup de matraque visible) ; l'éclair est posé devant le pion, pas exactement au canon ; les tourelles
  tirent encore sur chaque joueur dans sa copie ; les dégâts sont décidés sur une pose du partenaire vieille de
  ~0,15 s (touché un peu après s'être mis à couvert). Étape 3 : tirs natifs rejoués par la vraie arme
  (`StartFireTowardLoc`), le jeu du client décidant si la balle touche.

## L'IA voit le partenaire (2026-11-02, paquets v17, étape 1 du plan « l'hôte décide pour les ennemis »)

- Étude préalable (9 agents, puis expériences sur les copies) : la marionnette devient un
  `XCore.XProtectionObjectiveActor` (même famille que l'ancienne, plus une faction : `FactionID` 0 = Players, et
  `bTargetableForAI`), avec le même gabarit `Arc_ActorBase.XIdleActor`. Elle s'inscrit seule au registre des factions ;
  les ennemis la voient, la prennent pour cible, lui tirent dessus, la poursuivent et la frappent à la matraque, comme
  un joueur. Elle ne prend jamais de dégâts (balles, matraque, roquette) et les balles la traversent. Pas de second
  `XHuman` : son plantage venait de `XPawn.ActionModel` jamais créé avec un archétype de joueur.
- Dans les deux copies (chaque IA voit donc les deux joueurs, et choisit le plus proche) : `bTargetableForAI` écrit
  après la création (le gabarit l'amène à faux), `bBlockAIVision` à faux. Plus ciblable quand elle est cachée
  (silence, autre monde, collée à la caméra) ou que le partenaire est sur l'écran de mort (bit `JoueurMort` de la
  pose) : l'IA la lâche en moins d'une seconde. Repli : `ennemis=jumeaux` dans `coop.ini` (copies de test :
  fichier `jumeaux.essai` à côté de la DLL), ou automatique si la création échoue : ancienne classe, invisible pour l'IA.
- Mesure, **pas encore appliquée** : chaque copie compte les tirs de ses ennemis sur la marionnette (`LastFiredTime` de
  l'arme, balles par la baisse d'`AmmoCount`, touche si le segment pion → `LastTraceShotEndLocation` passe dans le
  cylindre ; mêlée : tir à moins de 170 unités) et les dégâts estimés (`DegatsArme`), dans le bilan de 5 s de
  `coop.log`, à côté des points perdus par le joueur d'ici. Premier relevé (joueur 1 au contact, joueur 0 hors de vue) :
  chez l'hôte, 6 ennemis sur le partenaire, ~1 000 à 1 700 dégâts estimés par 5 s ; chez le partenaire, 1 070 à 1 450
  points réellement perdus par 5 s. Écart des ennemis (`ecart_ennemis.py 30 --joueur1-au-contact`) : médian 14 cm.
- La marionnette n'apparaît que ~35 s après l'arrivée en jeu (maillage de Booker préchargé) et reste cachée tant que
  les deux joueurs sont au même endroit (départ d'une sauvegarde).
- Essai : `python -I outils\essai_cible.py` (ajouté à `essai_tout.py`) : marionnette ciblable, ennemis qui la visent,
  lâchée à la mort du partenaire (`mort.essai`) puis reprise, `jumeaux.essai` : invisible.
- Suite du plan (étape 2) : chez le client, ennemis sans cerveau (`XAIController.bIsSuspended` + `Physics` 0) qui
  recopient l'hôte, et dégâts au partenaire décidés par l'hôte.

## Ennemis vivants pilotés par l'hôte (2026-11-02, paquets v16)

- Constat en jeu : dégâts et morts bien partagés, mais les ennemis vivants pas au même endroit. Chaque copie fait
  tourner son IA, qui poursuit son propre joueur ; l'ancien replacement (toutes les 1,5 s au-delà de 2,5 m) laissait
  2,4 m d'écart médian, 8,5 m souvent, 18 m au pire, avec des sauts visibles.
- **Pilotage à chaque image** : l'hôte envoie 15 fois/s position, vitesse et cap de ses 30 ennemis les plus proches
  (paquet « BICX »). Chez l'autre, la position glisse vers celle de l'hôte prolongée par la vitesse, le cap est celui
  de l'hôte ; replacement d'un coup au-delà de 4 m. Pas de pilotage hors de la marche (ennemi soulevé ou projeté par
  un tonique d'ici) : il reprend au retour au sol.
- Mesure (`outils/ecart_ennemis.py 30 --combat`, TWN3, deux joueurs côte à côte, ennemis qui courent) : écart médian
  24 cm, 90 % sous 42 cm, 1,15 m au pire ; ajouté à `essai_tout.py`.
- **Limite** : les gestes restent ceux de l'IA de chaque copie, qui vise son propre joueur. Au même endroit, un
  ennemi peut courir chez l'un et viser chez l'autre (environ une capture sur deux). Ses déplacements viennent de ses
  animations : écrire `Velocity` ne le fait pas courir (essayé, avec ou sans physique). Pour aller plus loin, l'IA
  de l'hôte devrait viser aussi le partenaire, mais la marionnette n'est pas un pion.

## Aérotram (skyline), 2026-11-02

- Dans le code du jeu, l'aérotram est la « TBar » : actions natives (XAction_TBar_*), aucun champ de script ne dit
  « sur un rail ». Monter par la sonde n'a pas marché : la cible (`XPlayerController.GroundToTBarTarget`) n'est
  calculée que pendant la vraie touche Espace (`XActivateGroundToTBarTransfer`, géré par l'entrée native), et les
  zones de rails ne sont chargées qu'en y allant (téléporté, le joueur reste figé en l'air, physique 0). À Battleship
  Bay (BW2), les rails de Middletown ne sont pas encore accessibles ; à TWN3, ils sont près de la gare (S_TWN_Blockade_B_SL).
- **Détection chez le joueur, par la géométrie** : les rails chargés sont des `SplineComponent` posés sur des acteurs
  `XTBarSpline*` (points `SplineInfo`, courbes d'Hermite en coordonnées du monde) ; le joueur est « sur un rail »
  (bit `SurRail` des états de la pose) quand il ne marche pas et que son centre est sous un tronçon (70 unités à
  l'horizontale, 0 à 300 au-dessous). Chaque changement est noté avec la physique et l'écart mesurés : seuils à
  régler sur une vraie course (pas encore faite).
- **Chez le partenaire** : pose suspendue des PNJ (`GenMale_UA_SkyLine_AnimSet`, `Tbar_StoppedIdle` ; les poses de
  course sont additives), arme cachée (acteur et maillage), crochet du jeu (`Transit_Hook.TransitHook_RIG`) à l'os
  `L_Grip`, corps face à la course. Jeu absent du niveau : pose de chute. Essai (copies) : fichier `rail.essai` à côté
  de la DLL = état forcé ; vu à l'image à TWN3, à l'arrêt et en course.

## Essais automatiques remis d'aplomb (2026-11-02, lot 2)

`python -I outils/essai_tout.py` enchaîne tous les essais (une relance par sauvegarde, une dizaine de minutes) et
rend un bilan d'une ligne par essai ; `--complet` ajoute essai_coop.
- BW2 : `essai_tirs.py` (canon de la marionnette qui suit la visée sans tirer à 0, +30 et -30°, à 6° près ; fusil à
  pompe vers le plancher : tir joué, impacts rejoués, autant de trous de balle des deux côtés ; rafale de mitrailleuse
  de 2 s : trous à 2 près), puis `essai_relance.py` (copie 1 relancée seule, reprise par la copie 0, 0 paquet rejeté,
  ses tirs passent). `vers_ponton.py` fait apparaître les marionnettes à Battleship Bay.
- TWN2 : `essai_synchro.py` rend maintenant un verdict (écart moyen <= 25, à-coups <= 10 %, aucun saut, animation
  attendue jouée ; noms comparés sans casse : la course du fusil à pompe est `runFwd_AlternateA`).
- TWN3 : `essai_arme.py` mesure le canon (axe de l'arme contre la visée, à 10° près) au lieu des épaules (de trois
  quarts depuis 77dd362) ; le mod note de nouveau « premier tir du partenaire joué ». `essai_ennemis.py` juge une mort
  sur l'ennemi visé (le générateur en fait parfois réapparaître un autre dans la seconde).
- Tous : la marionnette est repérée par coop.log (`essai_coop.marionnette_de`), plus « le premier
  XReactiveSkeletalMeshActor » (l'arme et les corbeaux sont de la même classe) ; `remotecache.vdf`, que Steam réécrit
  à chaque lancement, n'entre plus dans les empreintes des fichiers du joueur.

## Réseau robuste (2026-11-02, paquets v15)

Suite du bilan en essaim du 2026-11-01 (lot 1). Essayé sur les deux copies de test, à Battleship Bay.
- **Partenaire qui relance son jeu** : chaque pose porte une session tirée au lancement. Avant, ses paquets
  repartaient de la séquence 1 et étaient tous rejetés (« en retard ») tant qu'on ne relançait pas aussi. Nouvelle
  session : historique vidé, compteurs de tirs et de lancers repris, effets du partenaire rangés, compteurs d'ennemis
  remis à zéro des deux côtés. Les paquets d'ennemis portent la session du destinataire qu'ils visent : ceux d'avant
  sa relance sont refusés (sinon ses ennemis réapparus mouraient d'office). Essai : copie 1 relancée seule
  (`outils/relancer_une.py 1`), la copie 0 la revoit (0 paquet rejeté), ses tirs et trous de balle passent.
- **Valeurs reçues vérifiées** : positions finies et dans le monde (pose, projectiles, effets de zone, positions
  d'ennemis), dégâts finis, section d'un projectile connue ici (sinon `MoveToFloatingSection` planterait).
- **Autre version du mod** : reconnue sur tous nos paquets (avant : pose et ennemis seulement), notée au journal et
  affichée dans le menu MULTIJOUEUR.
- **Partenaire silencieux ou ailleurs** : ses projectiles, arcs et effets de zone sont arrêtés et rangés (avant, ils
  restaient figés). Essai : piège de Possession posé par la copie 1, copie 1 coupée, piège rangé chez la copie 0.
- **Projectile perdu** (plus d'une seconde sans nouvelles) puis de nouveau reçu : recréé (avant, un piège posé
  disparaissait pour de bon après un trou réseau).
- **Exception dans le tick** : marionnette et arme cachées, effets rangés, tout oublié puis recréé, reprise 5 s plus
  tard ; arrêt définitif à la troisième. Création ratée de la marionnette : nouvel essai 10 s plus tard (3 fois),
  sans arrêter le reste du module. (Non provoqué en essai.)
- **Menu** : l'entrée REJOINDRE LE PARTENAIRE montre l'état quand on ne peut pas le rejoindre (PAS DE CONNEXION,
  ABSENT OU AILLEURS, AUTRE VERSION DU MOD, COOP ARRÊTÉ).
- Outils : `relancer_une.py <copie>` ; `relancer.py` arrête aussi les copies lancées hors de gamepool (copies de
  test seulement, repérées par le chemin de l'exécutable).

## Nuit du 31 : projectiles, tir allié, armes, ennemis (v0.12, paquets v9)

- **Projectiles partagés** (paquet « BICJ ») : le lanceur suit les `XProjectile` dont son pion est l'instigateur
  (boule de feu, piège `XProximityGrenadeProjectile`, `XHomingProjectile` de Possession, roquettes...) et envoie
  gabarit, position, état (vol / posé / fini). Chez le partenaire, un porteur `DynamicSMActor` suit la position et
  joue `FlyingEffect`, `StuckEffect` + `StuckStateEffect`, puis `ExplodedEffect`. Les particules à la main au lancer
  sont coupées (doublon, grossier).
- **Tir allié** (menu MULTIJOUEUR, NON par défaut ; la ligne d'état du partenaire a laissé sa place : la liste
  n'affiche que 6 entrées) : chez le tireur, ligne de visée (`XGetPlayerFloatingViewPoint`) contre le corps de la
  marionnette ; dégâts = moyenne du premier `DamageStimuli` du `XDamageType` de l'arme ; explosion à moins de 300 :
  150. Cumul dans le paquet de pose ; la victime retire bouclier puis vie, sans descendre sous 1. Pas de test des
  murs. Essai : 3 balles de pistolet, vie 1500 -> 1200.
- **Armes** : recul de l'arme de la marionnette au tir (90 ms). `XWeapon.LastTraceShotEndLocation` (toujours envoyé)
  n'est pas le point touché mais le bout de la portée (3 000 unités) : l'impact joué là partait dans le vide. Mise à
  jour du 2026-11-01 : les particules d'impact que le jeu du tireur allume au vrai point touché (réservoir
  `XEmitterPool`, une par plomb, matière et normale justes) passent par le paquet des effets de zone dans la
  demi-seconde qui suit un tir, avec le son d'impact de l'arme (non vérifié à l'oreille : copies muettes). Trous de
  balle (paquets v14) : chez le tireur, nouveaux composants de `DecalManager.ActiveDecals` (matériau fixe d'où descend
  l'instance à fondu, position, orientation, taille, rotation) ; chez le partenaire, `GetPooledComponent` +
  `SetDecalParameters` + `AttachComponent` (SpawnDecal et SpawnPooledComponent ne règlent rien), rendus par
  `DecalFinished` après 30 s (le jeu : ~32 s). Rafale de 2 s : 19 trous des deux côtés.
  Éclair de bouche du fusil à pompe : `XEffectSelectorFirstOrThirdPerson` ne reconnaissait pas l'arme de la
  marionnette, on joue son `ThirdPersonEffect`. Pas de traçante :
  les `TracerThirdPerson_par` sont des faisceaux réglés par `SetBeamTargetPoint`, natif non exposé.
- **Ennemis** (paquet « BICX ») : l'hôte envoie la position de ses ennemis 5 fois/s ; chez l'autre, replacés à plus
  de 250 unités, au plus toutes les 1,5 s. Écart en combat 2 à 10 m (23 m sans). `essai_ennemis.py` TWN3 : OK.
  (Remplacé le 2026-11-02 par le pilotage à chaque image, voir plus haut.)
- Essais : armes données par la sonde (Spawn avec gabarit + `AddInventory` + `StartGivenTo` + `TryToEquip`,
  munitions par `AddAmmo` ; `PlayerController.StartFireWeapon` ne tire pas avec elles, `XWeapon.StartFire 0` oui).

## Toniques du partenaire (v0.11, 2026-10-31)

- Envoi (paquet v8) : `Vigueur` = empreinte du modèle à la première personne du tonique en main gauche
  (`CurrentLHWeapon.FirstPersonModelDefinitionArchetype`), `Lancers` = compteur (`LastFiredTime` de la main gauche qui
  change). Commandes du jeu pour lancer : `StartFirePlasmid` / `StopFirePlasmid`.
- Les modèles de toniques « vus de l'extérieur » n'ont plus que le son (visuels du mode coop coupé). Ceux à la
  première personne mêlent effets d'écran (particules sur l'objectif, `CamFX`) et matériaux des mains : jamais
  joués ici. Au lancer : son `FireStopEffect` du modèle (action Kismet prêtée, comme les tirs) et un système de
  particules vu de l'extérieur, choisi par tonique (`MesmerizeBurst_par` pour Possession, `Flame_par` pour Devil's
  Kiss, vérifiés à l'image ; les autres pris dans les effets d'ennemis ou d'impact s'ils sont chargés).
- Particules : composant pris à l'`EmitterPool` (`GetPooledComponent`), rattaché (`AttachComponent`, sinon il ne
  s'affiche pas) à un acteur sans maillage posé sur l'os `L_Grip`, en position absolue recollée à la main à chaque
  image (rattaché en relatif, il restait à l'endroit du rattachement) ; arrêt : `DeactivateSystem` après 1,5 s, puis
  `KillParticlesForced` et `DetachComponent` (les systèmes en boucle ne s'arrêtaient pas sinon).
- Copies de test : `lancer.essai` (simule un lancer du partenaire), `particules.essai` (impose un système).
- Pas de geste du bras : le jeu n'a pas d'animation de lancer pour un homme vu de l'extérieur.
- **Triche TONIQUES ILLIMITÉS** (menu MULTIJOUEUR ; allumée d'office sur les copies de test) : les sels sont un
  entier natif du contrôleur à +0x510 (relevé par `scan.essai` : 60 avant un lancer de Possession, 10 après),
  vérifié contre `XWeapon.GetRawAmmoCount` avant toute écriture, remis au maximum
  (`XPawn.VigorEnergySizeAttrib`) à chaque image. Toniques : chaque gabarit chargé `PreCoalescedItemAssets.Plasmid_*`
  pas encore possédé est créé (Spawn avec gabarit), ajouté (`AddInventory`) et donné (`StartGivenTo`) ; l'emplacement
  de secours reçoit l'indice suivant (`ClientSetBackupPlasmidIndex`), la touche de changement passe de l'un à l'autre.
  Seulement 5 s après l'arrivée en jeu avec un tonique en main : donnés pendant le chargement, ils faisaient des
  doublons et le jeu plantait. `DynamicLoadObject` ne charge pas les toniques absents (le jeu les charge avec
  certains niveaux) : à Columbia au début, Possession et Devil's Kiss seulement.
- **Marionnette cachée quand elle est collée à nous** (moins de 40 unités à l'horizontale, réaffichée au-delà de
  55) : la caméra se retrouvait dans sa tête.

## Main de Booker : essayé puis retiré (2026-10-31)

Le seul Booker vu de l'extérieur du jeu (`Booker.Booker_MESH`, trois exemplaires identiques dans les niveaux du phare,
et le leurre de faille d'Elizabeth) a la main droite bandée. Essai (commit 4594998, annulé ensuite) : textures du corps
avec la main nue et la marque « AD », échangées en mémoire vidéo, selon les mains à la première personne du partenaire.
Le nœud du bandage, lui, est de la géométrie (46 sommets de plus sur la paume droite) : il restait, couleur peau. Jugé
pas beau : on garde le bandage. Les bras de Comstock ne s'y prêtent pas non plus (cacher un os cache ses enfants : on
ne peut pas garder son bras sans son torse). Reprendre l'idée demanderait de modifier les sommets du modèle.

## Menu MULTIJOUEUR, collisions, trot (v0.10, nuit du 2026-10-30 au 31)

- **Rubrique MULTIJOUEUR dans le vrai menu pause**, 3ᵉ entrée (après REPRENDRE POINT DE CONTRÔLE) : `PoserMenu`
  dans `sonde\coop.cpp` détourne le remplissage de la liste (0x00b43480), ses libellés (FUN_00b29050), le choix
  (FUN_00b44550) et le grisage des entrées (FUN_00b403c0), et passe le nombre d'entrées de 5 à 6 (octet du
  `PUSH 5`). Les entrées d'après sont décalées d'un cran (libellés, grisage, choix) ; les fenêtres de
  confirmation lisent toujours le bon titre. Page multijoueur : état du partenaire, collisions oui/non, rejoindre,
  retour ; redessinée en fermant puis rouvrant le menu. Aucun fichier du jeu modifié (libellés fournis par la DLL).
  Le jeu regrise ses entrées à chaque image, parfois avant de remplir la nouvelle liste : indice vérifié contre les
  tableaux du widget, sinon plantage (lecture hors tableau à 0x00b403eb).
- **Collisions avec le partenaire** : la marionnette a un cylindre 55 × 135 qui bloquait déjà le joueur local
  (`SetCollision` est sans effet sur elle). Le réglage écrit `bBlockActors` (acteur) et `BlockActors` (cylindre) ;
  NON par défaut. Essai : le joueur 1 avance sur la marionnette, arrêté à 119 unités (OUI) ou la traverse (NON).
- **Pas de pause au alt-tab** (réglage PAUSE AU ALT-TAB, NON par défaut) : le module cache au jeu WM_ACTIVATE /
  WM_ACTIVATEAPP / WM_KILLFOCUS de désactivation. Le jeu repose sa propre procédure de fenêtre après le démarrage :
  le filtre se remet devant (vérifié chaque seconde). Le mode « focus garder » de la sonde refermait aussi tout menu
  pause : `outils\continuer.py` repasse la sonde en « focus normal » une fois en jeu.
- **Trot** : le jeu n'a que marche, course et sprint. Au pas normal, course et marche jouent ensemble sur les deux
  enfants du nœud de mélange, à la même cadence de pas, mélangées selon la vitesse (20 à 90 % de course) ; la
  marche rejoint la course après le fondu d'entrée, calée sur sa phase (`SetPosition`). « En l'air » n'est pris
  qu'après 0,15 s (une marche descendue ne relance plus la chute).

## Jalon 2 : synchro dans la DLL, transports, version joueurs (nuit du 2026-10-30)

- `sonde\coop.cpp` (dans `d3d11.dll`) : inclut `pilote.cpp` de bi_sonde et remplace `Pilote::TickJeu`. Pose envoyée
  30 fois par seconde ; marionnette `XCore.XReactiveSkeletalMeshActor` + `Booker.Booker_MESH`, placée jusqu'à
  120 fois par seconde avec interpolation (retard 60 ms), cachée si le partenaire se tait (2 s), est dans un autre
  monde ou dans une section flottante qui n'existe pas ici.
- Réglage par `coop.ini` (à côté de la DLL) : `role=steam` + `ami=<SteamID64>` (API plate de `steam_api.dll`),
  ou `role=hote` / `role=client` + `hote=<nom:port>` (UDP) ; sans `coop.ini`, les copies de test utilisent
  `-coopinstance=<i> -coopports=7780,7781`.
- Plantages trouvés et évités (détails dans NOTES.md) : `ForceUpdateComponents` à appeler avec
  `bTransformOnly = True` ; un second `XHuman` sans contrôleur fait planter le jeu (pointeur nul dans `FUN_00bd35b0`),
  d'où un acteur à maillage. `sonde\journal_plantage.cpp` note la vraie adresse (`plantage.log`).
- Essais : `python -I outils\essai_coop.py [--mode-joueur | --mode-steam] [--garder]` (copies côte à côte, empreintes
  des fichiers du joueur avant et après). Derniers résultats : OK dans les trois modes (écart moyen 5,5 à 7 unités en
  mouvement, 0,0 à l'arrêt).
- Version joueurs : `sonde\build\joueur\d3d11.dll` (`COOP_JOUEUR`, sans tube), `joueurs\installer.ps1`,
  `desinstaller.ps1`, `LISEZMOI.txt` ; `outils\paquet.ps1` fabrique le zip.
- Animation : un acteur créé avec un archétype de la même classe hérite de son arbre d'animation Morpheme, et le
  squelette de Booker accepte ceux des hommes du jeu. `XIdleActor` → debout au repos ; `Lutece_Male` (barque) → il rame.
- Pas encore : animation de marche, partage d'autre chose que la position, essai Steam avec deux comptes.
- Attention : `externe_bi_sonde` suit les sources vivantes du kit ; un changement de `pilote.cpp` peut casser la compilation.

## Jalon 4 : ennemis partagés (2026-10-30)

- « Mondes jumeaux » : chaque copie fait tourner sa propre IA ; le module échange seulement les dégâts et les morts
  (paquet `BICE`, 10 fois par seconde, `SuivreEnnemis` dans `sonde\coop.cpp`). Une IA qui viserait le partenaire
  demanderait un vrai pion pour lui, et un second `XHuman` fait planter le jeu (jalon 2).
- Identité d'un ennemi, la même dans les deux copies : `SpawnInfo` du pion (`ContainingLevelName` +
  `NameOfSpawner`, par ex. `S_TWN_Station_Game.XAIScriptedSpawner_3`) et son rang parmi les ennemis de ce
  générateur ; sans générateur, archétype + point d'apparition arrondi.
- Ennemis : `WorldInfo.PawnList` / `NextPawn`, à chaque image, sauf les pions des joueurs. Santé : `XHealth`.
- Dégâts : chaque copie envoie le cumul des dégâts faits chez elle à chaque ennemi (un paquet perdu ne perd rien) ;
  la copie qui reçoit retire de `XHealth` la part pas encore appliquée.
- Morts : un ennemi mort chez l'un est tué chez l'autre par `XKilledBy` avec lui-même comme tueur (`None` lève une
  exception) ; s'il n'existe pas encore chez l'autre (partenaire en avance), il meurt dès qu'il apparaît.
- Essai : `python -I outils\essai_ennemis.py [TWN3] [--garder] [--deja] [--mode-steam]` (les deux copies reprennent
  la sauvegarde `TWN3` du joueur, gare de Columbia avec 6 ennemis ; dégâts et morts dans les deux sens). Résultat :
  OK en UDP (`local\essais\20261030_103409_ennemis`) et par Steam (`20261030_103746_ennemis`), fichiers du joueur
  inchangés. Les ennemis changés depuis 3 s partent dans chaque paquet, les autres tournent (la liste grandit sur
  toute la campagne, `Master_P` étant un seul monde).
- `python -I outils\demarrer.py <préfixe> [n]` : lance n copies sur une sauvegarde du joueur (copiée), par le menu.
- Boucliers (v0.3, paquets version 2) : `XPawn.XShield` / `XShieldMax` (flottants). Les dégâts échangés comptent
  bouclier + vie ; à la réception, ils sont retirés du bouclier d'abord, puis de la vie. Une recharge du bouclier
  n'est pas un dégât. Les ennemis de `TWN3` n'ont pas de bouclier : l'essai leur en donne un de 300 dans les deux
  copies, puis retire 100 (le jumeau tombe à 200, vie intacte) et 400 (bouclier vidé, 100 de vie en moins). OK en
  UDP (`20261030_130748_ennemis`) et par Steam (`20261030_130938_ennemis`) ; marionnette toujours OK
  (`20261030_131132`). Un partenaire avec une autre version de paquets est signalé une fois dans `coop.log`.
- Pas encore : ennemis qui ne visent que le joueur local, positions des ennemis non synchronisées, effets du
  bouclier brisé non joués chez celui qui reçoit, essai avec de vrais ennemis à bouclier et à deux vrais joueurs.

## Jalon 7 : déplacements et rotation au plus juste (soir du 2026-10-30)

- Marche, sprint, saut, accroupi (paquets version 7 : pose aux pieds, `Etats` = en l'air, accroupi) :
  - vitesses propres mesurées (déplacement de la racine joué sur place) : WalkFwd 210, RunFwd 691, SprintFwd 1 006
    unités/s ; le joueur va à 480-680 au pas normal, ~1 000 en sprint. Au pas normal, marche accélérée (au plus x2,4,
    les pieds glissent un peu) ; au-delà de 850 unités/s, course (RunFwd). Le joueur trouvait que RunFwd au pas
    normal « faisait course ».
  - en l'air (`Physics` = PHYS_Falling) : Falling_untitled (plus de LandLight, voir plus bas) ; accroupi (`bIsCrouched`) : CrouchIdle, CrouchWalkFwd / Bwd (jeux `GenMale_UA_Crouch_AnimSet`, et
    `GenMale_MG_Crouch_AnimSet` pour les armes).
  - pose aux pieds : centre du pion + `Mesh.Translation` de l'envoyeur au moment de l'envoi (accroupi, le centre
    descend de 60 et le corps remonte d'autant).
  - fondus (« il manque un lien entre les animations ») : l'arbre du figurant a un `AnimNodeBlendPerBone`
    « IsTalking » (enfant 1 « Idle », enfant 2 « Talking », quelques os). Ses 90 poids par os mis à 1 : chaque nouvelle
    séquence part sur l'enfant inactif et `SetBlendTarget` y passe en 0,2 s (poids mesuré : 0 → 1 en ~0,2 s).
  - pas d'animation d'atterrissage : `LandLight`, racine annulée, écrasait le corps au sol ; le fondu de la chute
    vers la séquence suivante suffit (genoux fléchis puis debout).
  - `essai_synchro.py` : saut (`Pawn.DoJump`), accroupi (`ToggleCrouch`), animation attendue vérifiée par mouvement
    (nœud dominant d'après le poids du mélange) ;
    tout OK, écart retard compensé 0,6 à 4,4 unités.

- `outils\essai_synchro.py` (place de Columbia, `TC_PreLottery` : ouvert, sans ennemi) : le joueur 0 bouge avec ses
  vrais contrôles (`aBaseY` / `aStrafe` réécrits à chaque image, `StartSprint`, rotation du contrôleur) sur un
  parcours qui revient à son départ ; on mesure par mouvement le retard, l'écart de position retard compensé, les
  à-coups (marionnette figée alors que le joueur bouge) et l'écart entre le corps et le regard.
- Avant : marionnette figée 11 à 54 % du temps en marche (l'instant affiché, 60 ms derrière la réception, tombait
  avant l'avant-dernier paquet), corps face au sens de la marche (180° de travers à reculons, 90° en pas de côté).
- Maintenant (paquets version 5, heure d'envoi dans `Paquet.Temps`) : historique des 64 derniers paquets, écart
  d'horloge (plus petit réception - envoi) et gigue (90e centile) ; la marionnette est placée une marge (gigue, au
  moins 1,5 période) derrière le dernier paquet, entre les deux qui encadrent l'instant, prolongée au plus 100 ms
  si un paquet tarde. Corps : regard à l'arrêt et à reculons (marche avant jouée à l'envers sans arme, `WalkBwd` /
  `RunBwd` armé), sens de la marche en avant, 45° vers le pas de côté (aucun pas chassé dans les jeux du jeu).
- Téléportations vues à la main (« si on marche dans une direction ça se tp ») : l'heure d'envoi était un float de
  QueryPerformanceCounter, qui compte depuis le démarrage du PC (524 000 s après six jours) ; un float n'y distingue
  que des pas de 62,5 ms. Paquets version 6 : millisecondes entières depuis le premier envoi. La marge d'affichage
  suit la gigue au plus à 5 % du temps écoulé (elle bondissait quand un paquet en retard entrait dans la fenêtre).
  `essai_synchro.py` compte les sauts (marionnette bien plus rapide que le joueur entre deux relevés) : 7 à 17 par
  mouvement avant, 0 (un seul en tout) après ; écart retard compensé 1,4 à 2,7 unités, retard 60 ms.
- Vraie cause des « téléportations » (vue par le joueur : « c'est un souci d'animation ») : les marches des hommes
  du jeu portent leur propre déplacement (root motion). Le bassin de la marionnette partait jusqu'à 418 unités devant
  elle puis revenait d'un coup quand la séquence repartait. `bZeroRootTranslation` sur ses nœuds d'animation : le
  bassin reste à 2-12 unités (balancement). `essai_synchro.py` mesure cet écart (« bassin »).
- Premier résultat (avant cette correction) : à-coups 0 à 4 %, retard 40 à 50 ms, écart retard compensé 5 à 12 unités en moyenne (le joueur va à
  400-700 unités/s), corps 0° du regard à reculons, 45° en pas de côté, 7° en tournant sur place à 120°/s.
- Lancement des copies en 44 s (logos remplacés par `LoopingMovieUntilStartupFinishes`, menus pressés dès qu'ils
  écoutent ; fenêtres de récompense fermées jusqu'à 3 s de jeu sans pause).
- 2026-11-01 : relance en 32 s avec `python -I outils/relancer.py [sauvegarde]` (dépose aussi les DLL compilées) :
  copies lancées l'une après l'autre sans attente (stagger 1 s, surveillance 3 s), intro de l'écran « Appuyer sur une
  touche » sautée (deux images de 3 s), copies qui ne prennent pas le premier plan (`-coopsansfocus`,
  `sonde/sans_focus.cpp`) et son coupé (`-coopmuet`, mixeur Windows). Reste l'attente de 7 s après l'appui
  (connexion 2K et annonce), qu'on ne sait pas raccourcir.

## Jalon 6 : arme et tirs du partenaire (2026-10-30)

- Paquet de pose version 4 : `Arme` (empreinte du chemin de `CurrentRHWeapon.ThirdPersonModelDefinitionArchetype`,
  par ex. `Arc_XPistol.Models_ThirdPerson.Pistol_TPModel`) et `Tirs` (compteur : `LastFiredTime` de l'arme en main
  qui change, vu à chaque image).
- Chez l'autre : le gabarit (`XWeaponModelThirdPerson`, cherché parmi les objets RF_ArchetypeObject 0x400) est créé
  par `Spawn`, son maillage montré (`HiddenGame` vrai dans le gabarit), et posé à chaque image sur l'os `R_Grip` de
  la marionnette (`GetBoneLocation` / `GetBoneQuaternion`, comme un soldat : écart nul). `SetBase` ne fait rien ici,
  même sur un soldat.
- Un tir : l'effet `MuzzleFlashPrimary` du modèle (flamme au socket `muzzle`, son du tir). Les scripts ne jouent un
  effet que par `XPlayerController.ClientScriptedPlayEffect(acteur, interface)` : une action Kismet
  `XSeqAct_PlayEffect` est prêtée le temps de l'appel (son champ `Effect` est remis aussitôt). `EmitterSpawnable`
  lève une exception à la création ; `EmitterPool.SpawnEmitter` n'existe pas dans ce jeu.
- Essai : `python -I outils\essai_arme.py` (le joueur 0 tire, captures dans la copie 1). OK : arme dans la main,
  flamme et fumée à l'image (`local\essais\20261030_161212_arme`). Essais ennemis et marionnette toujours OK.
- Visée (v0.6) : arme en main, la marionnette prend la locomotion des soldats, arme tenue prête
  (`GenMale_PI_*` pour le pistolet, `GenMale_MG_*` pour les armes à deux mains, rangés en fin du tableau `AnimSets`
  car les noms se répètent). L'arme est orientée selon le regard du partenaire (tangage du contrôleur, envoyé dans
  `Rotation[0]` ; la marionnette reste droite). Les poses de garde tournent les épaules de +63° (pistolet) et +60°
  (deux mains) : l'acteur est tourné d'autant en sens inverse. `AimPoses_untitled` ne s'emploie pas seule (bras
  au-dessus de la tête). `Destroy` rend False sur les modèles d'arme : un modèle par arme, caché et resservi.
  `essai_arme.py` passe deux armes (pistolet, puis mitrailleuse par `NextWeapon`) et mesure les épaules : écart
  0 à 5° avec la visée, une seule arme visible ; OK deux fois de suite.
- Corrections après le second essai à la main :
  - **Plantage des deux copies en quittant** (lecture à 0x8C en 00AC0339, depuis la boucle qui détruit tous les
    acteurs du niveau) : un `XWeaponModelThirdPerson` sans arme (`WeaponObject` vide) plante à sa destruction, même
    avec `bNoDelete`. L'arme de la marionnette est maintenant un acteur à maillage (comme elle) portant le maillage du
    gabarit ; les effets de tir sont lus sur le gabarit. `essai_arme.py` quitte la copie 1 à la fin (« exit »).
  - L'effet de tir sur cet acteur a levé une exception une fois : appel protégé, effets de tir coupés à la première
    erreur (le reste du module continue).
  - **Lag** : `Resoudre` (pilote.cpp) compare le chemin de chaque objet du jeu au texte cherché, 20 à 64 ms par
    commande qui nomme un objet par son chemin, sur le fil du jeu. Le module réécrit les lignes en attente du tube
    avec l'adresse (`0x...`, cache revérifié) : 4,7 ms par commande. Bot allégé (liste des ennemis une fois par
    seconde, boucle de visée à 30 tours par seconde, contrôle toutes les 10 s). Avec le bot : 144 images/s dans les
    deux copies (avant : 1 à 85).
- Pas encore : bras qui suivent le tangage, trace de balle (`TracerEffect`), vigueurs, saut, accroupi.

## Jalon 5 : premier essai à la main, corrections (après-midi du 2026-10-30)

Le joueur a joué la copie 0 pendant qu'un bot jouait la copie 1 (`python -I outils\bot.py`). Ce qu'il a vu, et ce qui
est corrigé :
- **Ennemis tués chez lui restés vivants chez le bot** : le jeu remplace parfois des ennemis vivants d'une seule copie
  (retour du joueur après sa mort), et les rangs « #2 » d'un côté ne retrouvaient plus les « #1 » de l'autre. Les morts
  sont maintenant comptées par générateur (paquets version 3). Essai « nettoyage » ajouté à `essai_ennemis.py`.
  Reste : une vague lancée d'un seul côté (par ex. générateurs 11 et 8 de la gare) n'existe pas chez l'autre.
- **Gros « error » violet** : la marionnette gardait le maillage d'erreur du gabarit (`Shared_Textures.CharacterWrong`),
  car `Booker.Booker_MESH` n'est rangé que dans les niveaux du phare. `DynamicLoadObject` ne charge pas de paquet ;
  `STREAMMAP` remplace les niveaux en cours (le joueur tombe dans le vide). Solution (`ChargerBooker`) :
  `PlayerController.ClientPrepareMapChange(S_Light_Capsule)` charge la capsule sans la montrer ; on attend
  `WorldInfo.IsMapChangeReady`, on marque comme racines (RF_RootSet 0x4000, drapeaux à +0x08) les objets apportés hors
  acteurs des niveaux, puis `ClientCancelPendingMapChange` (Master_P se sert lui-même de PrepareMapChange).
  Deux plantages du rendu évités : annuler sans racines (ramasse-miettes une minute plus tard) et utiliser le maillage
  avant `IsMapChangeReady` (tableau d'os vide, lecture à 0x200 en 00686CE1). Os de la marionnette calculés même hors
  de vue. Six essais complets de suite sans plantage.
- **Marionnette qui flotte** : la pose reçue est le centre du cylindre ; le corps est dessiné `Mesh.Translation`
  plus bas (Z = -133). Marionnette abaissée d'autant.
- `sonde\journal_plantage.cpp` note maintenant les objets du moteur trouvés dans les registres et la pile.
- `outils\copies.py` : verrou autour de la connexion (deux fils se mélangeaient les tubes).
- Pas encore : arme en main et tirs du partenaire, saut, accroupi ; positions des ennemis.

## Jalon 3 : un niveau à deux à Columbia (matin du 2026-10-30)

- **Copies à Columbia** : `python -I outils\essai_coop.py --colombie` dépose dans le `SaveCloud` de chaque copie une
  copie de la sauvegarde `TWN` du joueur (centre d'accueil), lance les copies **sans** `-nomovie`
  (`outils\gamepool_bi_menu.json`) et reprend la partie par le vrai menu (`outils\continuer.py` : « Appuyer sur une
  touche », « Jeu principal », « Continuer », chacun par `AcceptOrSelect`). Avec `-nomovie`, le menu n'est jamais créé.
- **Marche** : à Columbia, le jeu de locomotion des hommes est chargé ; le module le greffe au composant de la
  marionnette et choisit attente / marche / course selon la vitesse reçue (`WalkFwd_untitled`, `RunFwd_untitled`).
  En marche, la marionnette regarde dans le sens du déplacement.
- **F8 : rejoindre le partenaire** (jeu au premier plan) ; copies de test : fichier `rejoindre.demande`.
- Chacun a sa partie : argent, inventaire, vigueurs, ennemis et sauvegardes séparés, par construction.

## Jalon 1 : la marionnette (2026-10-30)

Le Booker de la copie 1 apparaît dans la copie 0 et suit sa position, par les tubes bi_sonde (pas encore de réseau).

```
python -I outils\marionnette.py creer 0         # Spawn XCore.XHuman (archétype XPlayerPawn) + maillage Booker.Booker_MESH
python -I outils\marionnette.py suivre 1 0 60    # la marionnette de la copie 0 suit le joueur de la copie 1
python -I outils\marionnette.py cercle 1 0       # test de sortie : cercle dans la copie 1, écart mesuré dans la copie 0
```

- `Location`/`Rotation` ne sont pas des propriétés dans ce build : la pose passe par les sections flottantes
  (`XGetFloatingLocation`, `XPrivateLocalLocation`, `MoveToFloatingSection`...).
- Les fonctions de déplacement du jeu (`XSetLocalLocationAndMoveActor`, `Move`) renvoient `False` par le tube ;
  on écrit `XPrivateLocalLocation`/`XPrivateLocalRotation`, puis `ForceUpdateComponents`.
- Test du cercle : 48 pas, écart 0,0 unité, même lacet, même section → OK.
- Limites : 2 à 5 mises à jour par seconde (une image de jeu par commande du tube), pas d'animation de marche.
  La vraie synchro devra tourner dans la DLL, à chaque image.

## Contenu

| Chemin | Rôle |
|---|---|
| `externe_bi_sonde` | jonction vers `C:\coffre\bioshock-infinite-mods\outils\bi_sonde` (sources de bi_sonde, hors git pour l'instant) |
| `sonde\tube_par_copie.h` | inclus de force : avec `-coopinstance=<X>`, le tube devient `\\.\pipe\bi_sonde_<X>` |
| `sonde\compiler.bat` | compile `sonde\build\d3d11.dll` (bi_sonde + tube par copie) |
| `outils\gamepool_bi.json` | config de `tools/gamepool` (coop-anything) pour les copies de test |
| `outils\copies.py` | client des tubes des copies (`python -I outils\copies.py <i> "<commande>"`) |
| `outils\marionnette.py` | jalon 1 : créer la marionnette, la faire suivre, test du cercle |
| `outils\essai_coop.py` | essai de la marionnette sur deux copies (cercle, marche, F8, endurance) |
| `outils\essai_ennemis.py` | essai des ennemis partagés sur deux copies |
| `outils\demarrer.py` | lance des copies sur une sauvegarde du joueur (copiée), par le menu |
| `outils\essai_arme.py` | essai de l'arme et des tirs du partenaire (captures dans la copie 1) |
| `outils\bot.py` | un bot joue la copie 1 (suit, vise, tire) pendant que tu joues la copie 0 |

## Copies de test

```
python -I tools/gamepool/gamepool.py --config <ce dépôt>\outils\gamepool_bi.json provision --n 2 --copy "<ce dépôt>\sonde\build\d3d11.dll=Binaries/Win32/d3d11.dll" ...
python -I tools/gamepool/gamepool.py --config <ce dépôt>\outils\gamepool_bi.json up --n 2 --allow-foreign
python -I tools/gamepool/gamepool.py --config <ce dépôt>\outils\gamepool_bi.json down
```
(commandes lancées depuis le dossier coop-anything ; les copies sont dans `coop-anything\local\instances\bioshock-infinite\0` et `1`)

- Options du jeu : `-nomovie -windowed -ResX=960 -ResY=540 -NOHOMEDIR -AllowMultipleInstances -coopinstance=<i>`.
- `-AllowMultipleInstances` est lu au démarrage (`FUN_00506e40`) : pas de correctif nécessaire pour la deuxième copie.
- `-NOHOMEDIR` (`FUN_004d6aa0`) : les `X*.ini` sont créés dans `XGame\Config` de la copie.

## Protection des fichiers du joueur

- `sonde\dinput8_proxy.cpp` + `sonde\garde_fichiers.cpp` → `dinput8.dll` des copies (actif seulement avec `-coopinstance=`).
  Il est chargé dès le lancement, avant la lecture de la config ; `d3d11.dll` n'arrive qu'à +1,7 s, trop tard.
  Toute écriture du jeu vers `\My Games\BioShock Infinite` est refusée, et chaque ouverture en écriture est notée dans
  `Binaries\Win32\garde_fichiers.log` de la copie.
- Incident du premier essai : `XEngine.ini` du joueur réécrit à 01:54:50 malgré `-NOHOMEDIR`. Non reproduit avec le garde ; cause inconnue.
- **Les sauvegardes passent par Steam Cloud** (`Steam\userdata\<compte>\8870\remote` : `profile.bin`, `SaveData/*.sav`),
  écrites par le client Steam, donc hors de portée du garde. `steam_appid.txt` à 480 (Spacewar) est refusé par le DRM
  de l'exe (« Application load error V:0000065432 »).
- **Solution : `sonde\stockage_steam.cpp`** (dans `dinput8.dll`). Quand le jeu demande `STEAMREMOTESTORAGE_INTERFACE_VERSION014`,
  il reçoit une enveloppe : les méthodes 0 à 23 (fichiers, quota, état du cloud) travaillent dans `<copie>\SaveCloud\`
  et n'appellent jamais Steam ; les suivantes (UGC, Workshop) sont transmises. L'ordre des méthodes est vérifié au
  démarrage par un autotest en lecture seule (`Binaries\Win32\stockage_steam.log`).
  Essai : nouvelle partie dans la copie 0 → `profile.bin` et la sauvegarde sont dans son `SaveCloud`, et le cloud du joueur est identique (empreintes).
- Une copie démarre avec un cloud vide (nouveau profil). Pour partir d'une sauvegarde donnée, la poser dans `SaveCloud`.
