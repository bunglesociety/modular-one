# Modular One

**Un firmware pour la musique de film sur le M-VAVE FM-1**, par Alexis Arakis ([Bungle Society](https://bunglesociety.com)).

Modular One transforme le FM-1 en petit compagnon d'écriture : un moteur FM doux tiré du plugin
Modular Town, son delay, sa réverbe à plaque et son « île », une interface minimaliste dans les
quatre verts des consoles portables d'époque, une fenêtre sur Modular Town qui suit le son, et un
lecteur MIDI qui joue un morceau entier dans la machine.

Modular One est une version modifiée de [Felucca](https://github.com/hugelton/Felucca) de
Leo Kuroshita (Hügelton Instruments). Il n'est ni fait, ni approuvé, ni soutenu par
Hügelton Instruments ou par M-VAVE.

> **Bêta.** Il tourne sur le FM-1 de l'auteur et n'a pas encore été testé sur d'autres machines.
> Installer un firmware alternatif se fait à vos risques. Lisez « Avant d'installer » d'abord.

## Ce qu'il contient

- **Le moteur TOWN** : porteuse, modulateur avec feedback, second modulateur désaccordable,
  passe-bas doux. 40 presets en cinq familles, pensés pour écrire de la musique de film : SOUFFLES
  (nappes), KEYS (pianos électriques doux), LUMIERES (cloches feutrées), OMBRES (graves et tension),
  NEON (les synthés des films des années 80).
- **Les effets de Modular Town** : delay ping-pong stéréo, réverbe à plaque « années 80 », et l'île
  (un nuage scintillant sur tout le mix).
- **Les réglages** : BRIL (brillance), MONT (montée), NUIT (plus sombre, queues plus longues),
  ILE (l'île, on/off).
- **La fenêtre** : Modular Town de l'autre côté de l'eau ; l'heure, la lumière et l'eau suivent le
  son. Elle sert aussi d'écran de veille.
- **Le magnéto** : OCT- et OCT+ maintenus ensemble 1 seconde. Il joue tes morceaux (fichiers
  MIDI envoyés depuis l'ordinateur) et tes croquis, à la suite et en boucle, sur le son en cours, avec un magnéto à bandes
  à l'écran. Maintiens SEQ pour voir la liste des morceaux et des croquis (en lecture ou non) : le POTARD 1 choisit, REC deux
  fois efface un croquis, lâcher SEQ joue ton choix. OCT+ morceau suivant, OCT-
  retour au début, OCT- deux fois morceau précédent. On peut jouer par-dessus. Le même geste, ou
  HOME, l'arrête. Un premier morceau à essayer : `examples/01_satie_gymnopedie_1.mid` (Erik Satie,
  domaine public).
- **Le carnet de croquis** : le FM-1 écoute en permanence. Ce que tu viens de jouer te plaît ?
  Maintiens REC : il garde ta dernière phrase (depuis la première note après 4 s de silence).
  Maintiens REC encore : une phrase de plus en arrière. Les croquis restent après extinction et
  rejoignent le lecteur.
- **L'app Carnet** ([en ligne](https://bunglesociety.github.io/modular-one/carnet/), ou `web/carnet.html`, dans Chrome) : dépose des fichiers MIDI, range-les et
  renomme-les, envoie-les au FM-1 ; écoute tes croquis, exporte-les en MIDI, efface-les, fais-en des
  morceaux.
- **`tools/fm1_songs.py`** : la même chose en ligne de commande : envoie tes morceaux (`load dossier/`), récupère tes croquis en
  fichiers MIDI (`sketches dossier/`).
- **La synchro MIDI** (0.5, 0.5.9) : le FM-1 suit le tempo d'une autre machine (une boîte à rythmes, une
  groovebox, un DAW…). Page GLO (GLOBAL), réglage **CLK** : INT (son propre tempo), USB ou TRS (la prise jack).
  Le séquenceur, l'arpégiateur, le delay et le slicer suivent la clock du maître, sans dériver, et ses Start, Stop
  et Continue. Un maître lancé en cours de morceau (Song Position + Continue) est rejoint en place ; PLAY sur le
  FM-1 pendant que le maître joue le rejoint au temps suivant, chaque piste sur le pas où elle serait (toutes les
  mesures). Le tempo du maître s'affiche souligné en haut à droite ; la lumière PLAY bat avec lui. Si la clock
  s'arrête plus d'une demi-seconde, la lecture s'arrête (« NO CLOCK »). Le magnéto et le carnet gardent leur
  propre temps. Les Pocket Operators (synchro par impulsions audio) ne sont pas pris en charge.
- Trois pistes de synthé. La piste batterie de Felucca a été retirée.

Tous les détails (pages, potards, notes techniques) : [MODULAR_TOWN.md](MODULAR_TOWN.md).

## Installer

**Le plus simple : [bunglesociety.github.io/modular-one](https://bunglesociety.github.io/modular-one/)**,
dans Chrome ou Edge sur un ordinateur. Branchez le FM-1 en USB, cliquez Installer, attendez environ
deux minutes. Le même site propose l'app **Carnet** pour les morceaux et les croquis.

**FM-1 récents** (vendus depuis fin 2026, le logo imprimé sur la façade) : ils ont une autre puce de mémoire
(UC25HQ80, JEDEC 0xB36014 ; les premiers : Puya P25Q80, 0x856014). Modular One reconnaît les deux depuis la 0.3
(compatible, comme Felucca et d'autres firmwares ; pas encore testé par l'auteur sur un FM-1 récent : vos retours sont bienvenus). Sur
un FM-1 récent, la 0.1 et la 0.2 ne gardaient rien et refusaient les mises à jour : maintenez OCT- et OCT+
5 secondes (mode téléchargement) et récupérez-le avec un outil de secours.

Avant d'installer :

1. Branchez le câble USB **directement** sur l'ordinateur, sans hub. Empêchez la mise en veille.
2. Vos presets faits avec le firmware officiel sont perdus (on ne peut pas les exporter).
3. Si une installation échoue et que le FM-1 ne démarre plus, l'outil de récupération est
   [FM-1-transporter](https://github.com/kurogedelic/FM-1-transporter).

**En ligne de commande** à la place : téléchargez `modular-one-0.5.9.fwsc` (page Releases, ou
`docs/firmware/` dans ce dépôt), puis :

```
pip3 install mido python-rtmidi
python3 tools/fm1_install.py --info
python3 tools/fm1_install.py modular-one-0.5.9.fwsc
```

`--info` trouve seulement le FM-1 et n'écrit rien.

**Revenir en arrière** : réinstallez le firmware officiel avec l'outil M-UPGRADE de M-VAVE
(m-vave.com, rubrique Downloads).

SHA-256 de `modular-one-0.5.9.fwsc` :
`00e478b5e6001ce77fc6cdccf4dbf99406ad70868801a06f21a651936c30305a`

## Compiler depuis les sources

Comme Felucca : voir [BUILDING.md](BUILDING.md). Un guide en français pour Mac est dans
[docs/GUIDE_FR.md](docs/GUIDE_FR.md).

## Licence et crédits

- Code : **GPL-3.0-only**, comme Felucca (voir `LICENSE` et `LICENSING.md`). Le code source complet
  de ce firmware est dans ce dépôt.
- Felucca : Copyright (C) 2026 Leo Kuroshita (@kurogedelic), Hügelton Instruments. Le README
  d'origine de Felucca est conservé dans [README_FELUCCA.md](README_FELUCCA.md).
- Modifications de Modular One : Copyright (C) 2026 Alexis Arakis, publiées sous GPL-3.0-only.
- La synchro MIDI vient de Felucca 1.8.4 (`firmware/src/midi_clock.c`) : contributions de ChanceTheMaker et
  keremimo, conservation de la phase par Felix Gebhard (Felucca PR #269).
- Les éléments tiers gardent leur propre licence, listée dans `LICENSING.md`.
- « Felucca » et « Hügelton Instruments » sont des noms de Hügelton Instruments.
  « M-VAVE » et « FM-1 » sont des marques de leurs propriétaires respectifs.

English: [README.md](README.md)
