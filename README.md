# ocsh — Mini-shell en C

Projet Semestriel — Systèmes d'Exploitation  
Pr. Ilias Tougui — UIR/ESIN

---

## Description

`ocsh` est un mini-shell interactif écrit en C. Il reproduit le fonctionnement de base de Bash en appelant directement les appels système Linux : `fork()`, `execvp()`, `wait()`, `dup2()`, `pipe()` et les signaux.

Le shell propose ses propres commandes renommées, des redirections, des pipes, la gestion de l'arrière-plan, l'expansion de variables et un mode script.

---

## Structure du projet

```
osch-c/
├── code/
│   └── ocsh.c        # Code source principal
├── Makefile          # Compilation
├── README.md         # Ce fichier
└── report.pdf        # Rapport du projet
```

---

## Compilation

```bash
make
```

Cela produit l'exécutable `ocsh` dans le répertoire courant.

Pour nettoyer :
```bash
make clean
```

**Prérequis** : GCC, système Linux ou macOS.

---

## Lancement

### Mode interactif

```bash
./ocsh
```

### Mode script

```bash
./ocsh mon_script.ocsh
```

---

## Commandes intégrées (builtins)

| Commande ocsh | Équivalent Bash | Description |
|---|---|---|
| `go [rep]` | `cd` | Changer de répertoire |
| `quit` | `exit` | Quitter le shell |
| `path` | `pwd` | Afficher le répertoire courant |
| `say [...]` | `echo` | Afficher un message |
| `info` | `help` | Afficher l'aide |
| `past` | `history` | Afficher l'historique des commandes |
| `osinfo` | — | Affiche `Systèmes d'Exploitation -- UIR/ESIN` |
| `export VAR=VAL` | `export` | Définir une variable d'environnement |

---

## Alias

| Commande ocsh | Commande Linux |
|---|---|
| `list` | `ls` |
| `show` | `cat` |
| `copy` | `cp` |
| `move` | `mv` |
| `del` | `rm` |
| `newdir` | `mkdir` |
| `newfile` | `touch` |

---

## Redirections et pipes

| Syntaxe | Effet |
|---|---|
| `cmd > fichier` | Redirige la sortie (écrase) |
| `cmd >> fichier` | Redirige la sortie (ajoute) |
| `cmd < fichier` | Redirige l'entrée |
| `cmd1 -> cmd2` | Pipe (équivalent de `\|`) |

---

## Fonctionnalités

- **Variables** : `$VAR`, `${VAR}`, `$?` (code retour), `$!` (PID arrière-plan)
- **Substitution de commande** : `$(commande)` et `` `commande` ``
- **Arrière-plan** : `commande &`
- **Signaux** : Ctrl+C ignoré dans le shell, transmis aux processus fils. Les zombies sont évités avec `SIGCHLD`.
- **Fichier de config** : `.ocshrc` dans le répertoire HOME, chargé au démarrage
- **Mode script** : supporte `if/fi`, `else`, `for/done`, `while/done`
- **Historique** : mémorise les 100 dernières commandes

---

## Exemples de la soutenance

```bash
# Lister le répertoire
list

# Changer de répertoire et afficher le chemin
go ..
path

# Rediriger la sortie et afficher le fichier
say hello > f.txt
show f.txt

# Pipe : compter les lignes
show f.txt -> wc -l

# Processus en arrière-plan
sleep 10 &
ps

# Infos du cours
osinfo
```

---

## Concepts utilisés (TP)

- **TP03** : compilation GCC, commandes internes/externes
- **TP04** : `fork()`, `execvp()`, `wait()`, `waitpid()`, signaux
- **TP02** : redirections (`>`/`>>`/`<`), pipes
- **TP07** : fichiers et permissions avec `open()`, `dup2()`, `close()`

---

## Enregistrement de la démo (`demo.mp4`)

1. Ouvrir un terminal, lancer `./ocsh`
2. Allumer la caméra
3. Exécuter les commandes de la section *Exemples de la soutenance*
4. Expliquer brièvement le code pendant la démo
5. Enregistrer la vidéo (OBS, QuickTime ou tout autre outil)
