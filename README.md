# ocsh — Mini-shell en C

Projet Semestriel — Systèmes d'Exploitation  
Pr. Ilias Tougui — UIR/ESIN  
Projet 3 — ocsh (Challenging)

---

## Description

`ocsh` est un mini-shell interactif écrit en C. Il reproduit le cœur de Bash en appelant directement les appels système du noyau : `fork()`, `execvp()`, `waitpid()`, `pipe()`, `dup2()`, `open()`, `chdir()`, `sigaction()`, `setpgid()`, `tcsetpgrp()` et `kill()`.

Il propose ses propres commandes renommées (`go`, `say`, `list`, `show`...), le pipe `->`, les redirections, l'arrière-plan `&`, le contrôle des tâches (`jobs`/`fg`/`bg`), les variables, la substitution de commande, un historique persistant, la complétion Tab et un mode script (`if`/`for`/`while`).

---

## Structure du projet

```
osch-c/
├── code/
│   ├── ocsh.h        # Constantes, variables globales, struct job_t, prototypes
│   ├── main.c        # Boucle REPL, signaux du shell, historique, .ocshrc
│   ├── lineedit.c    # Lecture de ligne (termios) : flèches, historique, Tab
│   ├── parser.c      # Expansion ($VAR, $(...)), découpage en arguments et en "->"
│   ├── exec.c        # Builtins, alias, redirections, pipes, fork/execvp
│   ├── jobs.c        # Arrière-plan, SIGCHLD, jobs / fg / bg
│   ├── script.c      # Mode script : if/else/fi, for, while (imbriqués)
│   ├── tests.sh      # Tests automatiques (make test, 27 tests)
│   └── demo.ocsh     # Script d'exemple
├── Makefile
├── README.md
├── report.pdf        # Rapport (2 à 4 pages)
└── demo.mp4          # Vidéo de démonstration
```

---

## Compilation et lancement

**Prérequis** : `gcc` et `make`, sous Linux (ou macOS).

```bash
make            # compile l'exécutable ./ocsh
make run        # compile puis lance le shell
make test       # lance les 27 tests automatiques
make clean      # supprime ocsh et les fichiers .o
```

### Mode interactif

```bash
./ocsh
ocsh> info          # aide
ocsh> quit          # quitter (ou Ctrl+D)
```

### Mode script

```bash
./ocsh code/demo.ocsh
```

### Fichiers de configuration

| Fichier | Rôle |
|---|---|
| `~/.ocshrc` | Exécuté au démarrage du mode interactif (ex. `export EDITOR=nano`) |
| `~/.ocsh_history` | Historique conservé entre les sessions (100 dernières commandes) |

---

## Commandes intégrées (builtins)

Ces commandes s'exécutent **dans le processus du shell**, sans `fork()`.

| Commande ocsh | Équivalent Bash | Description |
|---|---|---|
| `go [rep]` | `cd` | Changer de répertoire (sans argument : `$HOME`) |
| `quit [code]` | `exit` | Quitter le shell |
| `path` | `pwd` | Afficher le répertoire courant |
| `say [...]` | `echo` | Afficher un message |
| `info` | `help` | Afficher l'aide |
| `past` | `history` | Afficher l'historique |
| `osinfo` | — | Affiche `Systèmes d'Exploitation -- UIR/ESIN` |
| `export VAR=VAL` | `export` | Définir une variable d'environnement (`VAR=VAL` seul marche aussi) |
| `jobs` | `jobs` | Lister les tâches en arrière-plan / stoppées |
| `fg [%n]` | `fg` | Ramener une tâche au premier plan |
| `bg [%n]` | `bg` | Relancer en arrière-plan une tâche stoppée (Ctrl+Z) |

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

## Opérateurs

| Syntaxe | Effet |
|---|---|
| `cmd > fichier` | Redirige la sortie (écrase) |
| `cmd >> fichier` | Redirige la sortie (ajoute) |
| `cmd < fichier` | Redirige l'entrée |
| `cmd 2> fichier` | Redirige les erreurs (stderr, écrase) |
| `cmd 2>> fichier` | Redirige les erreurs (stderr, ajoute) |
| `cmd > fichier 2>&1` | Envoie sortie et erreurs dans le même fichier |
| `cmd1 -> cmd2 -> cmd3` | Pipe (équivalent de `\|`), autant de commandes que voulu |
| `cmd &` | Lance en arrière-plan |

## Variables et substitutions

| Syntaxe | Valeur |
|---|---|
| `$VAR`, `${VAR}` | Variable d'environnement |
| `$?` | Code de retour de la dernière commande |
| `$!` | PID du dernier processus en arrière-plan |
| `$$` | PID du shell |
| `$(cmd)`, `` `cmd` `` | Sortie de la commande (alias et `->` acceptés) |

`'...'` : texte littéral, sans expansion. `"..."` : les espaces sont gardés et `$VAR` est remplacé.

## Clavier (mode interactif)

| Touche | Action |
|---|---|
| Tab | Complétion des commandes et des noms de fichiers |
| Haut / Bas | Naviguer dans l'historique |
| Ctrl+C | Interrompre la commande au premier plan (le shell, lui, survit) |
| Ctrl+Z | Stopper la commande au premier plan (reprise avec `fg` / `bg`) |
| Ctrl+D | Quitter (sur une ligne vide) |
| Ctrl+A / Ctrl+E / Ctrl+U / Ctrl+L | Début / fin de ligne / effacer la ligne / effacer l'écran |

## Mode script

```sh
for i in 1 2 3; do
    say "tour $i"
done

if [ -f f.txt ]; then
    say "f.txt existe"
else
    say "absent"
fi

export N=0
while [ $N -lt 3 ]; do
    export N=$(expr $N + 1)
done
```

Une condition est une commande ordinaire : elle est vraie si son code de retour vaut 0. Les blocs peuvent être imbriqués.

---

## Démo de la soutenance

```bash
ocsh> list
ocsh> go ..
ocsh> path
ocsh> say hello > f.txt
ocsh> show f.txt
ocsh> show f.txt -> wc -l
ocsh> sleep 10 &
ocsh> ps
ocsh> osinfo
```

Pour aller plus loin : `sleep 30` puis Ctrl+Z, `jobs`, `bg`, `fg` ; `say $(list -> wc -l)` ; `./ocsh code/demo.ocsh`.

---

## Concepts du cours illustrés

- **Programme vs processus, fork/exec/wait** : `exec.c` (`executer_pipeline`)
- **Pourquoi `go` est un builtin** : `chdir()` ne change que le processus appelant (`exec.c`, `executer_builtin`)
- **Redirections et descripteurs 0/1/2** : `open()` + `dup2()`, `2>`, `2>&1` (`exec.c`, `appliquer_redirections`)
- **Pipe comme IPC** : N−1 `pipe()` pour N commandes (`exec.c`)
- **Signaux, zombies, orphelins** : gestionnaire `SIGCHLD`, groupes de processus, `tcsetpgrp` (`jobs.c`, `main.c`)
- **Frontière user / kernel** : chaque appel ci-dessus est un appel système

Les détails se trouvent dans `report.pdf`.

---

## Auteurs

Groupe : *(noms des membres du groupe)*
