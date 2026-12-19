# BA63 Studio : messages pour afficheur client Wincor Nixdorf BA63

Logiciel pour Windows XP SP3 32 bits qui compose et fait défiler des messages sur un
afficheur client BA63 (RS232, 2 lignes de 20 caractères). Rien à installer.

![Un BA63 affiche « 10 articles maximum / On vous a vu. 11. »](docs/ba63-en-vrai.jpg)

![La fenêtre de BA63 Studio](docs/ba63-studio.png)

Les programmes prêts à l'emploi sont dans les *Releases* du dépôt.

Projet personnel, sans lien avec Wincor Nixdorf / Diebold Nixdorf.

| Fichier | Rôle |
|---|---|
| `BA63-Studio.exe` | Le logiciel, avec sa fenêtre |
| `messages.txt` | Les messages de départ |
| `ba63.exe` | Version console, facultative |
| `test.bat` | Test minimal du câble, sans le logiciel |

## Installation sur la caisse

1. Copier `BA63-Studio.exe` et `messages.txt` dans un même dossier, par exemple
   `C:\BA63`.
2. Double-cliquer sur `BA63-Studio.exe` et choisir le port (COM2 par défaut).
3. Cliquer sur **Tester** : vérifier la mire et les accents.
4. Cliquer sur **Lancer la boucle**.

En cas de problème, lancer `test.bat` : `LABBEJ27` doit s'afficher.

## Utilisation

En haut, l'aperçu montre ce qui part vers l'afficheur. Sans lecture en cours, il joue
le message sélectionné. Le port « Aucun (aperçu seul) » permet de préparer des
messages sur un PC sans afficheur.

- **Nouveau** crée un message ; on le règle à droite. Chaque ligne a son texte, sa
  position et son effet. Les changements sont pris en compte tout de suite, même
  pendant la lecture.
- **Case à cocher** : un message décoché reste dans la liste mais n'est pas joué.
- **Afficher ce message en continu** joue seulement le message sélectionné.
- **Insérer l'heure / la date** ajoute `{HEURE}` ou `{DATE}`, mis à jour en direct.
- **Enregistrer** écrit le fichier. Le logiciel le propose aussi à la fermeture.
- **Réduire** la fenêtre la place près de l'horloge, sans arrêter la lecture. Un clic
  sur l'icône la rouvre, un clic droit ouvre un menu.
- **Arrêter**, ou fermer le logiciel, efface l'afficheur.

Pour une caisse autonome, cocher **Lancer la boucle à l'ouverture** et **Démarrer
avec Windows** : le logiciel démarre alors réduit et joue les messages. Si le dossier
est déplacé ensuite, décocher puis recocher « Démarrer avec Windows ».

Les réglages sont dans `ba63.ini`, à côté du logiciel.

## Effets

| Dans la fenêtre | Dans le fichier | Comportement |
|---|---|---|
| Aucun effet | `fixe`, `centre`, `droite` | Texte à gauche, centré ou à droite |
| Clignotement | `clignote` | 0,5 s allumé, 0,5 s éteint |
| Clignotement rapide | `flash` | 0,2 s allumé, 0,2 s éteint |
| Défilement | `defile` | Passe de droite à gauche, jusqu'à 256 caractères |
| Va-et-vient | `rebond` | Texte court : d'un bord à l'autre. Texte long : du début à la fin, puis retour |
| Machine à écrire | `machine` | Lettre par lettre |
| Arrivée par la droite | `glisse` | Glisse jusqu'à sa place, puis s'arrête |
| Décryptage | `decrypte` | Caractères au hasard qui se fixent un à un |
| Prix (arrive après) | `caisse` | Apparaît après 0,5 s, à droite par défaut |

La vitesse (lente, normale, rapide) agit sur tous les effets animés sauf « Prix ».
Une animation va toujours au bout, et un défilement fait un nombre entier de passages :
la durée réelle peut donc différer un peu de la durée demandée.

## Format de messages.txt

Le fichier peut aussi être modifié à la main, logiciel fermé :

```
ligne1|ligne2|effet|durée_en_secondes|vitesse
```

```
# Ceci est un commentaire
LABBEJ27|labbej27.fr|centre|4
TOTAL|128,50 F|caisse|5
PROMO|Un long texte qui défile sous un titre qui clignote|clignote/defile|10|rapide
{DATE}|{HEURE}|centre|8
#off|Message désactivé|non joué|centre|5
```

- **Effet** : un seul nom pour les deux lignes, ou `effet1/effet2`. Une position peut
  s'ajouter avec `+`, par exemple `droite+clignote`.
- **`defile` seul** ne fait défiler que les lignes de plus de 20 caractères (la ligne 2
  si aucune ne dépasse). **`caisse` seul** met le libellé en haut à gauche et le prix en
  bas à droite.
- **Valeurs par défaut** : `fixe`, 5 secondes, vitesse `normale`.
- **Caractères spéciaux** : `\|` pour une barre, `\#` pour commencer par un dièse, `\\`
  pour une barre oblique inverse.
- **Encodage** : UTF-8, ANSI ou « Unicode » du Bloc-notes, détecté automatiquement ; le
  logiciel enregistre en UTF-8. Le texte est converti en CP850 : `€` devient `EUR`, `œ`
  devient `oe`, un caractère impossible devient `?`.
- Une ligne incorrecte est signalée et ignorée, mais conservée dans le fichier.

## Version console

```
ba63 [/port COM2] [/baud 9600] [/fichier messages.txt]
ba63 [/port COM2] [/baud 9600] /test | /clear | /ident
```

Ctrl+C arrête la lecture et efface l'écran. Codes de sortie : 0 = correct, 1 = option
ou fichier invalide, 2 = problème de port, 3 = pas de réponse (ou réponse incomplète)
à `/ident`.

## Câble

| BA63 (DIN6) | Caisse (DB9) | Signal |
|---|---|---|
| 4 | 3 | Données vers l'afficheur |
| 5 | 2 | Retour de l'afficheur |
| 3 | 5 | Masse (GND) |
| 6 | 1 | Alimentation +12 V |
| 1 | 7 | RTS |
| 2 | 8 | CTS |

Liaison : 9600 bauds, 8 bits, parité impaire, 1 bit d'arrêt, sans contrôle de flux, RTS
et DTR actifs.

**Attention :** la broche 1 du port COM2 de la caisse fournit du +12 V. Ne pas brancher
ce câble sur un port série ordinaire, ni un autre appareil sur ce port sans vérifier son
brochage.

## Compilation

Depuis Debian ou Ubuntu :

```
sudo apt install make gcc-mingw-w64-i686-win32
make          # produit BA63-Studio.exe et ba63.exe
make verif    # contrôle la compatibilité avec XP
```

`make verif` affiche la version de Windows exigée (5.01 = XP) et compare les fonctions
importées à `imports-xp.txt`, une liste relue à la main. Il échoue si une nouvelle
fonction apparaît : vérifier alors dans la documentation Microsoft qu'elle existe dans
XP avant de l'ajouter.

| Source | Contenu |
|---|---|
| `moteur.c`, `moteur.h` | Port série, protocole, fichier, effets |
| `studio.c`, `studio.h`, `studio.rc`, `studio.manifest` | La fenêtre |
| `ba63.c` | La version console |
| `ressources.py` | Dessine `studio.ico` et `police.h` (`make ressources`, demande `python3-pil`) |

## Dépannage

| Symptôme | Piste |
|---|---|
| « Ce port n'existe pas » | Vérifier le numéro dans le Gestionnaire de périphériques. |
| « Le port est déjà utilisé » | Fermer le logiciel de caisse ou HyperTerminal. |
| Rien ne s'affiche, sans erreur | Câble, alimentation +12 V, ou mauvais port. |
| Caractères faux partout | Vitesse. |
| Seuls les accents sont faux | Page CP850 non prise en compte : cliquer sur Tester. |
| Identification sans réponse, mais affichage correct | Fil de retour (DIN6 5 vers DB9 2). |

## Licence

[MIT](LICENSE)
