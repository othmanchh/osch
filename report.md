# Rapport — Projet 3 : ocsh, Mini-shell en C

**Module** : Systèmes d'Exploitation  
**Encadrant** : Pr. Ilias Tougui — UIR/ESIN  
**Projet** : Projet 3 — ocsh (Challenging, note max 19/20)

---

## 1. Approche et organisation du travail

### Idée générale

L'objectif était de créer un interpréteur de commandes fonctionnel en C, capable de lire une commande tapée par l'utilisateur, de la découper, de la lancer et de revenir au prompt. Nous avons suivi les jalons du sujet dans l'ordre : d'abord la boucle de lecture, puis les commandes intégrées, les alias, les redirections, les pipes, les signaux et enfin les variables.

### Organisation

Tout le code est dans un seul fichier `code/ocsh.c` pour garder le projet simple et lisible. Le fichier fait environ 650 lignes, ce qui reste raisonnable. Nous avons découpé le code en fonctions courtes et claires, en suivant les mêmes pratiques que lors des TP.

### Déroulement

Nous avons développé le projet en 8 étapes :

1. Boucle `while` avec `fgets()` et affichage du prompt
2. Découpage de la ligne avec un tableau de `char*`
3. Commandes intégrées (`go`, `quit`, `path`, `say`, `info`, `past`, `osinfo`)
4. Alias (`list`→`ls`, `show`→`cat`, etc.)
5. Redirections (`>`, `>>`, `<`) avec `open()` et `dup2()`
6. Pipe personnalisé `->` avec `pipe()` et `dup2()`
7. Arrière-plan (`&`) et signaux (`SIGCHLD`, `SIGINT`)
8. Variables (`$VAR`, `${VAR}`, `$?`, `$!`) et substitution `$(...)`, mode script

---

## 2. Explication des appels système principaux

### fork() et execvp()

Pour exécuter une commande externe comme `ls` ou `sleep`, on ne peut pas simplement appeler la fonction en C — il faut créer un nouveau processus. C'est ce que fait `fork()` : il duplique le processus courant (le shell) pour obtenir un processus fils. Dans le fils, on appelle `execvp()` qui remplace complètement le programme en cours par la commande voulue. Le parent attend la fin du fils avec `waitpid()`.

```c
pid_t pid = fork();
if (pid == 0) {
    execvp(args[0], args);  // dans le fils
    exit(127);              // si execvp échoue
}
waitpid(pid, &status, 0);  // dans le parent
```

### Pourquoi go/cd doit être un builtin

La commande `go` (équivalent de `cd`) doit s'exécuter directement dans le processus shell, sans `fork()`. Si on la forquait, le changement de répertoire s'appliquerait uniquement dans le fils et disparaîtrait quand le fils se termine. Le shell parent resterait dans le même répertoire. C'est pourquoi `chdir()` est appelé directement dans le shell.

### Redirections avec dup2()

Pour rediriger `>`, on ouvre le fichier avec `open()` pour obtenir un descripteur de fichier (par exemple `fd = 5`), puis on appelle `dup2(fd, 1)` pour que la sortie standard (descripteur 1) pointe vers ce fichier. Le processus fils écrit ensuite dans `stdout` sans rien savoir de la redirection.

```c
int fd = open("f.txt", O_WRONLY | O_CREAT | O_TRUNC, 0644);
dup2(fd, STDOUT_FILENO);
close(fd);
```

### Pipes avec pipe()

Pour le pipe `cmd1 -> cmd2`, on crée un tableau de deux descripteurs avec `pipe(tubes)`. Le fils de gauche écrit dans `tubes[1]` (la sortie du pipe), et le fils de droite lit depuis `tubes[0]` (l'entrée du pipe). `dup2()` connecte ces descripteurs à stdin/stdout.

### SIGCHLD et les zombies

Quand un processus fils se termine, il devient un zombie jusqu'à ce que le parent appelle `wait()`. Pour les processus en arrière-plan, on ne peut pas bloquer le shell pour attendre. On installe donc un gestionnaire pour le signal `SIGCHLD` : chaque fois qu'un fils se termine, le signal est envoyé au parent, qui appelle `waitpid(-1, &status, WNOHANG)` pour récupérer le fils sans bloquer.

---

## 3. Difficultés rencontrées

### Builtins avec redirections

La première difficulté était que les commandes intégrées comme `say` s'exécutent dans le parent, donc les redirections (traitées dans le fils) ne leur étaient pas appliquées. Par exemple, `say hello > f.txt` n'écrivait pas dans le fichier. La solution a été : si la commande contient une redirection, on fork quand même, et on exécute le builtin dans le fils après avoir appliqué les redirections.

### Gestion des pipes multiples

Pour enchaîner plusieurs commandes avec `->`, il faut créer N-1 pipes pour N commandes, et bien connecter l'entrée de chaque fils à la sortie du fils précédent. Il faut aussi fermer tous les descripteurs non utilisés dans chaque fils, sinon les commandes ne se terminent jamais (les pipes restent ouverts).

### Variables dans les guillemets

La substitution de variables (`$VAR`) devait fonctionner même dans des chaînes entre guillemets doubles. On a simplifié en faisant l'expansion sur toute la ligne avant le découpage en arguments.

---

## 4. Résultats et tests

### Commandes de la soutenance testées

| Commande | Résultat |
|---|---|
| `list` | ✅ Affiche le contenu du répertoire |
| `go ..` puis `path` | ✅ Change et affiche le répertoire |
| `say hello > f.txt` | ✅ Crée le fichier avec "hello" |
| `show f.txt` | ✅ Affiche le contenu du fichier |
| `show f.txt -> wc -l` | ✅ Compte les lignes via pipe |
| `sleep 10 &` puis `ps` | ✅ Lance en arrière-plan, ps le montre |
| `osinfo` | ✅ Affiche le message du cours |

### Autres fonctionnalités testées

- Variables : `export NOM=test` puis `say $NOM` → ✅
- Code retour : `say $?` → ✅
- Substitution : `say $(date)` → ✅
- Mode script avec `for`, `if` → ✅
- Fichier `.ocshrc` chargé au démarrage → ✅

---

## 5. Liens avec le cours

| Fonctionnalité | TP associé |
|---|---|
| Compilation GCC, fonctions C, commandes internes/externes | TP03 |
| `fork()`, `execvp()`, `wait()`, `waitpid()`, signaux | TP04 |
| Redirections, pipes, descripteurs de fichiers | TP02 |
| Permissions, `open()`, inodes | TP07 |
| Expressions régulières, traitement de texte | TP05, TP06 |

Ce projet nous a permis de mettre en pratique tous les concepts vus en TP dans un programme complet. On comprend maintenant concrètement pourquoi `cd` doit être un builtin, ce qu'est un zombie, et comment les pipes fonctionnent comme mécanisme de communication entre processus.
