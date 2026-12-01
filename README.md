# Corbeille Dock

La Corbeille de Windows dans la barre des tâches, comme une app :

- icône de la corbeille vide ou pleine (celle de Windows) ;
- pastille rouge avec le nombre d'éléments (99+ au-delà) ;
- clic sur l'icône : un menu avec « Vider la corbeille » (nombre d'éléments et taille) et « Ouvrir la corbeille ».

Elle marche avec la barre des tâches normale de Windows, et avec les docks qui s'en servent, comme le mod [Mac Island & Dock](https://windhawk.net/mods/mac-island-dock) de [Windhawk](https://windhawk.net) (pour lequel je l'ai d'abord faite). Avec [MonDock](https://github.com/Ganonduff/MonDock), la corbeille est déjà intégrée au dock ; CorbeilleDock y reste utilisable (elle se place toujours tout à droite).

## Installation

1. Télécharge `CorbeilleDock.exe` dans les [Releases](https://github.com/Ganonduff/CorbeilleDock/releases/latest) et copie-le dans un dossier permanent, par exemple `C:\Outils\CorbeilleDock\`.
2. Lance-le. Windows SmartScreen peut afficher « Windows a protégé votre ordinateur », parce que l'exe n'est pas signé : clique sur *Informations complémentaires* → *Exécuter quand même*.
3. La corbeille apparaît dans le dock comme une appli ouverte.
4. Clique dessus → menu → coche **Lancer au démarrage de Windows**.

La pastille ne s'affiche que si l'option Windows est activée : *Paramètres → Personnalisation → Barre des tâches → Comportements de la barre des tâches → Afficher les badges sur les applications de la barre des tâches*.

## Options (dans le menu)

- **Au clic sur l'icône** : afficher le menu (par défaut), ouvrir directement la corbeille, ou la vider directement (un seul clic). **Maj + clic** affiche toujours le menu, même si le clic est réglé sur « vider ».
- **Vider sans demander de confirmation** : désactivé par défaut. Sans cette option, Windows demande « Voulez-vous vraiment supprimer définitivement… ».
- **Lancer au démarrage de Windows**.
- **Quitter**. Tu peux aussi faire « Fermer la fenêtre » depuis le dock.

Les réglages sont dans `HKCU\Software\CorbeilleDock`. Le démarrage automatique est la valeur `CorbeilleDock` dans `HKCU\...\CurrentVersion\Run`.

## Bon à savoir

- **Épingler ou pas ?** Mieux vaut ne pas l'épingler et utiliser « Lancer au démarrage ». Une icône épinglée peut garder l'image du raccourci au lieu de passer de vide à pleine. La pastille fonctionne dans les deux cas.
- La fenêtre est invisible (transparente, hors écran) et reste toujours réduite. Elle peut apparaître vide dans Alt+Tab sous le nom « Corbeille ».
- La pastille est dessinée en 64 px : le dock l'affiche nette. Son texte ne contient volontairement aucun chiffre, pour que le dock ne fasse pas rebondir l'icône et que l'île ne la compte pas comme une notification.
- Clic droit sur la barre des tâches Windows standard : la liste de raccourcis propose aussi « Vider la corbeille » et « Ouvrir la corbeille ». Ça peut ne pas apparaître dans un dock.
- Ligne de commande : `CorbeilleDock.exe /vider` ou `CorbeilleDock.exe /ouvrir`.

## Mises à jour

Corbeille Dock regarde les [Releases](https://github.com/Ganonduff/CorbeilleDock/releases) de ce dépôt 20 secondes après son lancement, puis toutes les 12 heures. Quand une nouvelle version existe, son bouton clignote (dans MonDock, l'icône rebondit) et son menu propose **Installer Corbeille Dock x.y.z** : un clic la télécharge, remplace `CorbeilleDock.exe` et la relance. Tes réglages sont gardés.

Dans le menu : *Chercher les mises à jour automatiquement* et *Chercher une mise à jour maintenant*. Seul ce qui est publié dans les Releases de ce dépôt est installé, en https depuis GitHub. Le dossier de `CorbeilleDock.exe` doit être modifiable (pas dans `Program Files`). `CorbeilleDock.exe /maj-auto` installe une mise à jour trouvée sans rien demander.

## Compiler

C++17, Win32 seulement, aucune dépendance.

- **Sous Windows** : `powershell -ExecutionPolicy Bypass -File build.ps1`, avec [LLVM-MinGW](https://github.com/mstorsjo/llvm-mingw) (`clang++` dans le PATH, ou `$env:CLANG`) et `rc.exe` du Windows SDK (ou `$env:RC`).
- **Sous Linux** (ou MSYS2) avec MinGW-w64 : `./build.sh`.

Pour publier une version : changer `kVersion` dans `main.cpp` et la version dans `app.rc`, compiler, puis créer une Release `vX.Y.Z` avec `CorbeilleDock.exe` en pièce jointe.
Fichiers : `main.cpp` (tout le code), `app.rc` (icône, manifeste, version), `app.manifest`, `icon.ico`.

## Licence

MIT : tu peux utiliser, modifier et partager ce code librement (voir [LICENSE](LICENSE)).
