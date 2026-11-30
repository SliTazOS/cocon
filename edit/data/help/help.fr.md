# Aide de Cocon Edit

Cocon Edit est l'éditeur de texte et de code du bureau SliTaz. Il colore
le code, affiche les fichiers Markdown comme une page lisible (comme
celle-ci) et suit un fichier qu'un autre programme est en train de
modifier. **F1** ramène à cette aide à tout moment.

## Premiers pas

- **Nouvel** onglet : le bouton **+**, Ctrl+N ou Ctrl+T.
- **Ouvrir** : le bouton *Ouvrir*, Ctrl+O. Sa flèche liste les fichiers
  récents. On peut aussi déposer des fichiers sur la fenêtre.
- **Enregistrer** : le bouton *Enregistrer*, Ctrl+S. *Enregistrer sous…*
  (Ctrl+Maj+S) est dans le menu ☰.
- **Fermer** un onglet avec sa ×, ou Ctrl+W. Fermer la fenêtre avec sa
  ×, ou Ctrl+Q : Cocon Edit demande avant de perdre des modifications.

Un titre d'onglet avec une `*` a des modifications non enregistrées.
Annuler et rétablir sont dans le menu du clic droit, ou Ctrl+Z et
Ctrl+Maj+Z (Ctrl+Y). Annuler jusqu'à l'état enregistré fait disparaître
l'`*`.

Depuis un terminal :

```sh
cocon-edit notes.txt              # ouvrir un fichier
cocon-edit main.c:120             # ouvrir à la ligne 120 (colonne : main.c:120:8)
cocon-edit -r /etc/fstab          # lecture seule
cocon-edit -v README.md           # fichier Markdown dans la vue
```

Un seul Cocon Edit tourne : un second appel ouvre ses fichiers dans de
nouveaux onglets de la fenêtre déjà ouverte.

## Onglets

- Ctrl+Tab ou Alt+1 à Alt+9 pour changer d'onglet.
- Glisser un onglet pour le déplacer.
- Les nouveaux onglets s'appellent *Sans titre*, *Sans titre 2*…
  jusqu'à leur enregistrement.
- Avec *Rouvrir les derniers fichiers* dans les préférences, Cocon Edit
  lancé sans fichier rouvre ceux de la dernière session, à leur ligne.

## Rechercher et remplacer

- **Ctrl+F** ouvre la barre de recherche : elle cherche pendant la
  frappe et surligne toutes les occurrences. Les cases *Respecter la
  casse* et *Expression régulière* (Alt+C, Alt+G) changent la recherche.
- **Entrée**, Ctrl+G ou F3 va à l'occurrence suivante, Maj+Entrée,
  Ctrl+Maj+G ou Maj+F3 à la précédente, Échap ferme la barre.
- **Ctrl+H** recherche et remplace : Tab passe du champ de recherche au
  champ de remplacement.
- **Ctrl+L** va à une ligne. Un clic sur *Ln, Col* dans la barre d'état
  fait de même.

## Code

- Les couleurs suivent le type de fichier : shell (et receipts SliTaz),
  C, Markdown, et une quarantaine d'autres langages quand nano est
  installé. Un clic sur le nom de la syntaxe dans la barre d'état en
  choisit une autre.
- **Ctrl+/** commente ou décommente les lignes sélectionnées.
- Une nouvelle ligne garde l'indentation. La touche Tab insère une
  tabulation ou des espaces, selon le langage ou les préférences.
- La barre d'état montre la largeur de tabulation, l'encodage (UTF-8, ou
  ISO-8859-1 pour un vieux fichier, réenregistré de même), les fins de
  ligne (LF ou CRLF, gardées telles quelles) et INS ou OVR (touche
  Inser).

## Markdown

Un fichier `.md` s'ouvre comme une **page** : titres, listes, tableaux,
liens, images et blocs de code colorés.

- **Ctrl+E**, ou le bouton *Éditer* / *Vue* de la barre de titre, passe
  de la page au texte source et inversement, au même endroit.
- **F9** affiche le sommaire : la liste des titres, un clic pour y
  aller.
- Le bouton **Copier** d'un bloc de code copie le code.
- Les cases de tâche ☐ et ☑ se cliquent : la source change, enregistrer
  pour garder.
- Un lien vers un autre fichier texte l'ouvre dans un onglet, un lien
  web ouvre le navigateur.
- Le texte de la page se sélectionne et se cherche avec Ctrl+F.

## Fichiers modifiés par un autre programme

Un agent IA, une compilation ou un autre éditeur modifie un fichier
ouvert :

- Sans modification de votre part, l'onglet se recharge tout seul. Les
  lignes changées prennent un fond **ambre** qui s'efface une fois vues.
  Ctrl+Z rend le texte d'avant le changement.
- Avec des modifications non enregistrées, une barre demande :
  **Recharger** prend le fichier du disque (votre texte reste à un
  Ctrl+Z), **Garder les miennes** garde le vôtre.
- Si le fichier est supprimé ou déplacé, une barre le signale ; Ctrl+S
  le réécrit.

## Outils

Le sous-menu *Outils* du menu ☰ lance de petites actions sur la
sélection, ou sur tout le document quand rien n'est sélectionné :

| Outil | Ce qu'il fait |
|-------|---------------|
| Trim Trailing Spaces | retire les espaces en fin de ligne |
| Sort Lines | trie les lignes |
| Insert Date | insère la date (Ctrl+Maj+D) |
| Pretty Print JSON | indente du JSON |
| Align Markdown Table | aligne le tableau sélectionné |
| Diff with the Repository | montre les changements non commités (hg ou git) |
| ShellCheck | vérifie un script shell |
| Run in a Terminal | lance le fichier dans un terminal |
| New Wok Receipt | un receipt pour démarrer un paquet SliTaz |

Certains outils n'apparaissent que pour leur langage. Leur sortie va
dans un panneau en bas (F8, Échap le ferme) : un `fichier:ligne` s'y
clique. **Arrêter** dans le panneau stoppe un outil trop long.

**F7** vérifie le fichier (*Vérifier*) et **Maj+F7** le formate
(*Formater*) quand le langage a un vérificateur ou un formateur :
`sh -n` pour les scripts shell.

Un outil est un petit script : *Ouvrir le dossier des outils* dans le
menu *Outils*, y ajouter un script, puis *Recharger les outils*. Le
README développeur décrit le format.

## Éditer en root

Un fichier que vous ne pouvez pas écrire (dans `/etc` par exemple)
s'ouvre en lecture seule, avec un bouton **Éditer en root**. *Éditer en
root* dans le menu ☰ fait de même pour le fichier courant. Le mot de
passe est demandé, puis le fichier s'ouvre dans une seconde fenêtre,
avec les droits root. Fermez-la dès que vous avez fini.

## Préférences

*Préférences…* dans le menu ☰, appliquées tout de suite :

- la police et la largeur de tabulation ;
- espaces au lieu des tabulations, retour à la ligne, numéros de ligne ;
- fichiers Markdown ouverts comme une page, le sommaire ;
- rouvrir les derniers fichiers.

Elles sont gardées dans `~/.config/cocon/edit.conf`.

## Raccourcis

| Touche | Action |
|--------|--------|
| Ctrl+N, Ctrl+T | nouvel onglet |
| Ctrl+O | ouvrir |
| Ctrl+S | enregistrer |
| Ctrl+Maj+S | enregistrer sous |
| Ctrl+W | fermer l'onglet |
| Ctrl+Q | quitter |
| Ctrl+Z | annuler |
| Ctrl+Maj+Z, Ctrl+Y | rétablir |
| Ctrl+F | rechercher |
| Ctrl+H | rechercher et remplacer |
| Ctrl+G, F3 | occurrence suivante |
| Ctrl+Maj+G, Maj+F3 | occurrence précédente |
| Ctrl+L | aller à la ligne |
| Ctrl+/ | commenter / décommenter |
| Ctrl+E | page Markdown / source |
| Ctrl+Maj+D | insérer la date |
| Ctrl+Tab, Alt+1…9 | changer d'onglet |
| F1 | cette aide |
| F7 | vérifier |
| Maj+F7 | formater |
| F8 | panneau de sortie |
| F9 | sommaire |
