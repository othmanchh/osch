# Rapport — Projet 3 : ocsh, Mini-shell en C

**Module** : Systèmes d'Exploitation  
**Encadrant** : Pr. Ilias Tougui — UIR/ESIN  
**Projet** : Projet 3 — ocsh (Challenging, note max 19/20)

---

## 1. Approche et organisation du travail

### Idée générale

L'objectif était de créer un interpréteur de commandes en C qui appelle directement les appels système du noyau : il lit une commande, la découpe, crée les processus nécessaires et revient au prompt. Nous avons suivi les six jalons du sujet dans l'ordre : boucle REPL, builtins et alias, redirections, pipes `->` et arrière-plan, variables, substitution de commande et historique, puis le mode script. Nous avons aussi réalisé la partie optionnelle, le contrôle des tâches (`jobs`, `fg`, `bg`).

### Architecture du code

Une première version tenait dans un seul fichier `ocsh.c`. Quand il est devenu trop long, nous l'avons découpé en modules, chacun avec un rôle précis :

| Fichier | Rôle |
|---|---|
| `ocsh.h` | constantes, variables globales partagées, structure `job_t`, prototypes |
| `main.c` | boucle REPL, signaux du shell, historique (`~/.ocsh_history`), `.ocshrc` |
| `lineedit.c` | lecture de ligne en mode brut (`termios`) : flèches, historique, complétion Tab |
| `parser.c` | expansion (`$VAR`, `${VAR}`, `$?`, `$!`, `$$`, `$(...)`, `` `...` ``), découpage en arguments et en segments `->` |
| `exec.c` | builtins, alias, redirections, pipelines, `fork()` / `execvp()` |
| `jobs.c` | table des tâches, gestionnaire `SIGCHLD`, `jobs` / `fg` / `bg` |
| `script.c` | mode script : `if/else/fi`, `for/do/done`, `while/do/done`, imbriqués |

Le `Makefile` compile chaque `.c` en `.o` puis fait l'édition de liens. La commande `make test` lance `code/tests.sh`, qui contient 27 tests automatiques.

### Chemin d'une commande

1. `lire_ligne()` lit la ligne (avec édition si l'entrée est un terminal, sinon `fgets()`).
2. Un `&` final indique l'arrière-plan, puis `decoupe_pipeline()` coupe la ligne sur `->` (sauf entre guillemets ou dans `$(...)`).
3. `expanser_ligne()` remplace les variables et exécute les substitutions `$(...)` dans chaque segment.
4. `decoupe_args()` transforme chaque segment en tableau `argv` (guillemets respectés, `>`, `>>`, `<`, `2>`, `2>>` et `2>&1` deviennent des jetons séparés).
5. `resoudre_alias()` remplace `list` par `ls`, `show` par `cat`, etc.
6. `executer_pipeline()` exécute un builtin seul directement dans le shell, et fait un `fork()` pour tout le reste.

---

## 2. Explication des appels système principaux

### fork(), execvp() et waitpid()

Pour lancer `ls`, le shell crée un fils avec `fork()`, qui duplique le processus. Dans le fils, `execvp()` **remplace l'image** du processus (code, données, pile) par le programme demandé, en cherchant dans le `PATH`. Le PID, les descripteurs ouverts et l'environnement sont conservés, ce qui permet de préparer les redirections avant `exec`. Si `execvp()` revient, c'est qu'il a échoué : le fils affiche une erreur et fait `exit(127)`. Le parent attend avec `waitpid()` et range le code de retour dans `$?` (ou `128 + numéro du signal` si le fils a été tué).

### Pourquoi `go` (cd) doit être un builtin

`chdir()` ne modifie que le répertoire courant du processus qui l'appelle. Si `go` était lancé dans un fils, seul le fils changerait de dossier, puis il mourrait, et le shell resterait au même endroit. `go`, `quit`, `export` et `fg`/`bg` agissent donc sur l'état du shell lui-même : ils s'exécutent sans `fork()`.

### Redirections : open() + dup2()

`open()` renvoie un descripteur (par exemple 3). `dup2(3, 1)` fait pointer le descripteur 1 (stdout) vers le fichier, puis on ferme 3. Le programme lancé écrit sur stdout sans savoir qu'il écrit dans un fichier. On utilise `O_TRUNC` pour `>`, `O_APPEND` pour `>>` et `O_RDONLY` vers le descripteur 0 pour `<`. `2>` et `2>>` font la même chose sur le descripteur 2 (stderr), et `2>&1` n'ouvre rien : `dup2(1, 2)` envoie stderr là où va déjà stdout. Les redirections sont appliquées de gauche à droite, donc `cmd > f 2>&1` envoie tout dans `f`.

Pour un builtin redirigé sans fork (`say hello > f.txt`), le shell sauvegarde ses propres stdin/stdout/stderr avec `dup()`, applique la redirection, exécute le builtin, vide le tampon avec `fflush()`, puis restaure les descripteurs d'origine avec `dup2()`.

### Pipes `->` : pipe() comme mécanisme d'IPC

Pour N commandes, on crée N−1 tubes. La commande *i* lit dans `tubes[i-1][0]` et écrit dans `tubes[i][1]`, branchés avec `dup2()`. Chaque fils, puis le parent, **ferme tous les bouts de tube** qu'il n'utilise pas. Sinon le lecteur ne reçoit jamais la fin de fichier (EOF) et `wc -l` attend indéfiniment.

### Signaux, zombies et groupes de processus

- **Zombies** : un fils terminé reste zombie tant que le parent n'a pas récupéré son code avec `wait()`. Au premier plan, le shell attend avec `waitpid()`. En arrière-plan, le noyau envoie `SIGCHLD`, et notre gestionnaire (installé avec `sigaction`, `SA_RESTART`) appelle `waitpid(pid, WNOHANG)` **uniquement pour les PID de la table des tâches**, afin de ne jamais voler le code d'une commande au premier plan. Le gestionnaire n'appelle pas `printf` (fonction non sûre dans un gestionnaire de signal) : le message « [1] Terminé » est affiché plus tard, avant le prompt.
- **Orphelins** : si le shell meurt avant un fils en arrière-plan, le fils est adopté par `init` (PID 1), qui récupérera son code de retour.
- **Ctrl+C / Ctrl+Z** : le shell ignore `SIGINT`, `SIGTSTP`, `SIGTTOU`, etc. Chaque fils remet ces signaux à `SIG_DFL` avant `execvp()`. Chaque tâche a son propre groupe de processus (`setpgid`), et `tcsetpgrp()` donne le terminal au groupe au premier plan : Ctrl+C ne touche donc que la commande en cours, jamais le shell ni les tâches en arrière-plan.
- **Contrôle des tâches** : `waitpid(..., WUNTRACED)` détecte une tâche stoppée par Ctrl+Z et la range dans la table. `fg` lui rend le terminal et envoie `SIGCONT` à tout le groupe (`kill(-pgid, SIGCONT)`). `bg` la relance sans lui donner le terminal.

### Frontière user / kernel

Notre shell est un programme en mode utilisateur : il n'accède jamais directement au matériel. Chaque `fork`, `execvp`, `pipe`, `dup2`, `open`, `chdir`, `kill` ou `waitpid` est un **appel système** : le processeur passe en mode noyau, le noyau effectue l'opération sur ses propres structures (table des processus, table des descripteurs), puis revient en mode utilisateur.

---

## 3. Difficultés rencontrées

- **Builtins avec redirection** : `say hello > f.txt` s'exécute dans le shell, donc la redirection modifiait les descripteurs du shell lui-même. Nous avons d'abord fait un fork pour ce cas, puis nous sommes passés à la technique `dup()` / `dup2()` décrite plus haut. Il fallait penser au `fflush(stdout)` avant la restauration, sinon le texte partait dans le terminal au lieu du fichier.
- **Pipes qui ne se terminent jamais** : un oubli de `close()` sur un bout de tube bloquait `show f.txt -> wc -l`. Il faut fermer tous les descripteurs de tous les tubes dans chaque fils et dans le parent.
- **SIGCHLD qui vole les codes de retour** : notre première version appelait `waitpid(-1, ...)` dans le gestionnaire. Elle récupérait parfois le fils au premier plan avant le `waitpid()` principal, et `$?` était faux. Nous ne récupérons désormais que les PID des tâches en arrière-plan, et `SIGCHLD` est bloqué (`sigprocmask`) pendant qu'on modifie la table des tâches.
- **Le texte issu d'une expansion était relu comme du code** : `say $(say "a -> b")` n'affichait rien et créait un fichier `b`. Le `->` du résultat devenait un pipe et son `>` une redirection. Nous découpons maintenant sur `->` avant l'expansion, et l'expansion place un marqueur devant `>`, `<`, `"` et `'` qu'elle produit, pour que `decoupe_args()` les traite comme du texte (comme bash).
- **Distinguer `>` de `">"`** : un `>` entre guillemets est du texte. Le parseur renvoie des jetons de redirection spéciaux, comparés par adresse et non par contenu.
- **Complétion Tab** : en mode canonique, le noyau garde la ligne jusqu'à Entrée et le programme ne voit pas la touche Tab. Nous avons découvert `termios` pour passer le terminal en mode brut, et nous gérons nous-mêmes l'écho, l'effacement et les flèches.
- **Mode script imbriqué** : un `if` dans un `for` impose de trouver le bon `fi`/`done`. Nous chargeons tout le fichier, comptons la profondeur des blocs, puis exécutons récursivement le corps de chaque bloc.

---

## 4. Résultats et tests

### Commandes de la soutenance

| Commande | Résultat |
|---|---|
| `list` | ✅ contenu du répertoire |
| `go ..` puis `path` | ✅ change et affiche le répertoire |
| `say hello > f.txt` puis `show f.txt` | ✅ `hello` |
| `show f.txt -> wc -l` | ✅ `1` |
| `sleep 10 &` puis `ps` | ✅ `[1] PID`, `sleep` visible dans `ps`, puis « [1] Terminé » |
| `osinfo` | ✅ `Systèmes d'Exploitation -- UIR/ESIN` |

### Tests automatiques (`make test`)

27 tests, tous réussis : builtins, `>`, `>>`, `<`, `2>`, `2>>`, `2>&1`, pipe `->`, alias, `$?`, `export`/`$VAR`/`${VAR}`, guillemets simples et doubles, `->` entre guillemets, `$(...)` contenant un alias, backticks, builtin dans un pipeline, `->` et `>` produits par une expansion (qui doivent rester du texte), `&` et `$!`, script `for`/`if`/`else`.

Le script `code/demo.ocsh` montre aussi les variables, `for`, `while` avec compteur, `if` imbriqué dans `for`, et une substitution contenant un pipe.

### Limites

Les séparateurs `;`, `&&` et `||` ne sont pas gérés. Les variables sont celles de l'environnement : il n'y a pas de variables locales distinctes de `export`.

---

## 5. Liens avec le cours

| Notion du cours | Où dans ocsh |
|---|---|
| Programme vs processus, `fork`/`exec`/`wait` (TP04) | `exec.c` : `executer_pipeline()` |
| Zombie / orphelin, signaux (TP04) | `jobs.c` : gestionnaire `SIGCHLD`, `main.c` : signaux ignorés |
| Redirections, descripteurs 0/1/2, pipes (TP02) | `exec.c` : `appliquer_redirections()` (`>`, `<`, `2>`, `2>&1`), tubes `->` |
| Fichiers, `open()`, permissions `0644` (TP07) | création des fichiers de redirection |
| Commandes internes vs externes, compilation GCC (TP03) | builtins, `Makefile` |
| Variables d'environnement, `PATH` | `export`, `setenv()`, `execvp()` |

Ce projet nous a permis de comprendre concrètement pourquoi `cd` doit être un builtin, comment un pipe relie deux processus, ce qu'est un zombie, et comment le terminal et les signaux sont partagés entre le shell et ses tâches.
