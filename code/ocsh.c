/* ocsh - Mini-shell en C, Projet 3 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/wait.h>
#include <sys/types.h>
#include <fcntl.h>
#include <signal.h>
#include <errno.h>
#include <glob.h>
#include <ctype.h>

/* ---- Constantes ---- */
#define MAX_LIGNE    1024
#define MAX_ARGS     128
#define MAX_HIST     100
#define MAX_SEGMENTS 32   /* nombre max de commandes dans un pipe */

/* ---- Historique ---- */
static char *historique[MAX_HIST];
static int nb_hist = 0;

/* Dernier code de retour ($?) et dernier PID arrière-plan ($!) */
static int dernier_code = 0;
static pid_t dernier_bg_pid = 0;

/* ---- Ajout à l'historique ---- */
static void ajouter_hist(const char *ligne)
{
    if (nb_hist < MAX_HIST) {
        historique[nb_hist] = strdup(ligne);
        nb_hist++;
    } else {
        /* On décale pour garder les plus récentes */
        free(historique[0]);
        for (int i = 0; i < MAX_HIST - 1; i++)
            historique[i] = historique[i + 1];
        historique[MAX_HIST - 1] = strdup(ligne);
    }
}

/* ---- Gestion des zombies : on récupère les enfants terminés ---- */
static void sigchld_handler(int sig)
{
    (void)sig;
    int status;
    pid_t pid;
    /* WNOHANG = ne pas bloquer si aucun enfant n'est terminé */
    while ((pid = waitpid(-1, &status, WNOHANG)) > 0) {
        if (pid == dernier_bg_pid)
            printf("\n[arrière-plan] PID %d terminé\n", pid);
    }
}

/* ---- Supprime les espaces en début et fin ---- */
static char *trim(char *s)
{
    while (isspace((unsigned char)*s))
        s++;
    if (*s == '\0')
        return s;
    char *fin = s + strlen(s) - 1;
    while (fin > s && isspace((unsigned char)*fin))
        fin--;
    *(fin + 1) = '\0';
    return s;
}

/* ================================================================
   EXPANSION DES VARIABLES  ($VAR, ${VAR}, $?, $!)
   ================================================================ */
static void expanse_variables(char *src, char *dst, int dst_size)
{
    int i = 0, j = 0;
    while (src[i] != '\0' && j < dst_size - 1) {
        if (src[i] == '$') {
            i++;
            char nom[64];
            int k = 0;

            if (src[i] == '?') {
                /* $? : code de retour du dernier processus */
                char buf[16];
                snprintf(buf, sizeof(buf), "%d", dernier_code);
                int len = strlen(buf);
                if (j + len < dst_size) {
                    memcpy(dst + j, buf, len);
                    j += len;
                }
                i++;
            } else if (src[i] == '!') {
                /* $! : PID du dernier processus arrière-plan */
                char buf[16];
                snprintf(buf, sizeof(buf), "%d", (int)dernier_bg_pid);
                int len = strlen(buf);
                if (j + len < dst_size) {
                    memcpy(dst + j, buf, len);
                    j += len;
                }
                i++;
            } else if (src[i] == '{') {
                /* ${VAR} */
                i++;
                while (src[i] != '}' && src[i] != '\0' && k < 63)
                    nom[k++] = src[i++];
                nom[k] = '\0';
                if (src[i] == '}') i++;
                char *val = getenv(nom);
                if (val) {
                    int len = strlen(val);
                    if (j + len < dst_size) {
                        memcpy(dst + j, val, len);
                        j += len;
                    }
                }
            } else {
                /* $VAR */
                while ((isalnum((unsigned char)src[i]) || src[i] == '_') && k < 63)
                    nom[k++] = src[i++];
                nom[k] = '\0';
                if (k > 0) {
                    char *val = getenv(nom);
                    if (val) {
                        int len = strlen(val);
                        if (j + len < dst_size) {
                            memcpy(dst + j, val, len);
                            j += len;
                        }
                    }
                } else {
                    dst[j++] = '$';
                }
            }
        } else {
            dst[j++] = src[i++];
        }
    }
    dst[j] = '\0';
}

/* ================================================================
   SUBSTITUTION DE COMMANDE  $(...)  et  `...`
   On exécute la sous-commande et on remplace par sa sortie.
   ================================================================ */
static void substitution_commande(char *src, char *dst, int dst_size)
{
    int i = 0, j = 0;
    while (src[i] != '\0' && j < dst_size - 1) {
        int est_subst = 0;
        char sous_cmd[MAX_LIGNE] = {0};
        int k = 0;

        if (src[i] == '$' && src[i+1] == '(') {
            /* $(commande) */
            i += 2;
            int profondeur = 1;
            while (src[i] != '\0' && profondeur > 0) {
                if (src[i] == '(') profondeur++;
                else if (src[i] == ')') { profondeur--; if (profondeur == 0) { i++; break; } }
                if (profondeur > 0) sous_cmd[k++] = src[i++];
            }
            sous_cmd[k] = '\0';
            est_subst = 1;
        } else if (src[i] == '`') {
            /* `commande` */
            i++;
            while (src[i] != '`' && src[i] != '\0')
                sous_cmd[k++] = src[i++];
            sous_cmd[k] = '\0';
            if (src[i] == '`') i++;
            est_subst = 1;
        }

        if (est_subst) {
            /* On exécute la sous-commande et on lit sa sortie */
            FILE *f = popen(sous_cmd, "r");
            if (f) {
                char buf[MAX_LIGNE];
                while (fgets(buf, sizeof(buf), f) && j < dst_size - 1) {
                    int len = strlen(buf);
                    /* Supprimer le \n final */
                    if (len > 0 && buf[len-1] == '\n') {
                        buf[len-1] = ' ';
                    }
                    if (j + len < dst_size) {
                        memcpy(dst + j, buf, len);
                        j += len;
                    }
                }
                pclose(f);
                /* Supprimer l'espace final ajouté */
                if (j > 0 && dst[j-1] == ' ') j--;
            }
        } else {
            dst[j++] = src[i++];
        }
    }
    dst[j] = '\0';
}

/* ================================================================
   DÉCOUPAGE EN TOKENS (arguments)
   Gère les guillemets simples et doubles.
   ================================================================ */
static int decoupe_args(char *ligne, char *args[], int max_args)
{
    int n = 0;
    char *p = ligne;

    while (*p != '\0' && n < max_args - 1) {
        /* sauter les espaces */
        while (*p == ' ' || *p == '\t') p++;
        if (*p == '\0') break;

        if (*p == '"') {
            /* guillemets doubles : on garde le contenu */
            p++;
            args[n++] = p;
            while (*p != '"' && *p != '\0') p++;
            if (*p == '"') *p++ = '\0';
        } else if (*p == '\'') {
            /* guillemets simples */
            p++;
            args[n++] = p;
            while (*p != '\'' && *p != '\0') p++;
            if (*p == '\'') *p++ = '\0';
        } else {
            args[n++] = p;
            while (*p != ' ' && *p != '\t' && *p != '\0') p++;
            if (*p != '\0') *p++ = '\0';
        }
    }
    args[n] = NULL;
    return n;
}

/* ================================================================
   REMPLACEMENT DES ALIAS
   ================================================================ */
static const char *alias_ocsh[] = {
    "list",   "ls",
    "show",   "cat",
    "copy",   "cp",
    "move",   "mv",
    "del",    "rm",
    "newdir", "mkdir",
    "newfile","touch",
    NULL
};

static void resoudre_alias(char *args[], int n)
{
    if (n == 0 || args[0] == NULL) return;
    for (int i = 0; alias_ocsh[i] != NULL; i += 2) {
        if (strcmp(args[0], alias_ocsh[i]) == 0) {
            args[0] = (char *)alias_ocsh[i + 1];
            return;
        }
    }
}

/* ================================================================
   REDIRECTIONS : détecte et configure >, >>, <
   On retire les tokens de redirections du tableau args.
   ================================================================ */
static void gerer_redirections(char *args[], int *n)
{
    int i = 0;
    int nouveau_n = 0;
    char *args_propres[MAX_ARGS];

    while (i < *n) {
        if (strcmp(args[i], ">") == 0 && i + 1 < *n) {
            /* Redirection sortie (écrasement) */
            int fd = open(args[i+1], O_WRONLY | O_CREAT | O_TRUNC, 0644);
            if (fd < 0) { perror("open"); }
            else { dup2(fd, STDOUT_FILENO); close(fd); }
            i += 2;
        } else if (strcmp(args[i], ">>") == 0 && i + 1 < *n) {
            /* Redirection sortie (ajout) */
            int fd = open(args[i+1], O_WRONLY | O_CREAT | O_APPEND, 0644);
            if (fd < 0) { perror("open"); }
            else { dup2(fd, STDOUT_FILENO); close(fd); }
            i += 2;
        } else if (strcmp(args[i], "<") == 0 && i + 1 < *n) {
            /* Redirection entrée */
            int fd = open(args[i+1], O_RDONLY);
            if (fd < 0) { perror("open"); }
            else { dup2(fd, STDIN_FILENO); close(fd); }
            i += 2;
        } else {
            args_propres[nouveau_n++] = args[i++];
        }
    }
    for (int j = 0; j < nouveau_n; j++)
        args[j] = args_propres[j];
    args[nouveau_n] = NULL;
    *n = nouveau_n;
}

/* ================================================================
   COMMANDES INTÉGRÉES (builtins)
   Retourne 1 si la commande a été traitée, 0 sinon.
   ================================================================ */
static int executer_builtin(char *args[], int n)
{
    if (n == 0 || args[0] == NULL) return 1;

    /* go = cd */
    if (strcmp(args[0], "go") == 0) {
        if (n < 2) {
            char *home = getenv("HOME");
            if (home) chdir(home);
        } else {
            if (chdir(args[1]) != 0)
                perror("go");
        }
        return 1;
    }

    /* quit = exit */
    if (strcmp(args[0], "quit") == 0) {
        int code = (n >= 2) ? atoi(args[1]) : 0;
        printf("Au revoir !\n");
        exit(code);
    }

    /* path = pwd */
    if (strcmp(args[0], "path") == 0) {
        char cwd[1024];
        if (getcwd(cwd, sizeof(cwd)))
            printf("%s\n", cwd);
        else
            perror("path");
        return 1;
    }

    /* say = echo */
    if (strcmp(args[0], "say") == 0) {
        for (int i = 1; i < n; i++) {
            printf("%s", args[i]);
            if (i < n - 1) printf(" ");
        }
        printf("\n");
        return 1;
    }

    /* info = help */
    if (strcmp(args[0], "info") == 0) {
        printf("Commandes intégrées d'ocsh :\n");
        printf("  go [rep]   - changer de répertoire (cd)\n");
        printf("  quit       - quitter le shell\n");
        printf("  path       - afficher le répertoire courant (pwd)\n");
        printf("  say [...]  - afficher un message (echo)\n");
        printf("  info       - afficher cette aide (help)\n");
        printf("  past       - afficher l'historique\n");
        printf("  osinfo     - infos du cours\n");
        printf("  export VAR=VAL - définir une variable d'environnement\n");
        printf("Alias disponibles :\n");
        printf("  list=ls  show=cat  copy=cp  move=mv  del=rm\n");
        printf("  newdir=mkdir  newfile=touch\n");
        printf("Redirections : >  >>  <   Pipe : ->\n");
        return 1;
    }

    /* past = history */
    if (strcmp(args[0], "past") == 0) {
        for (int i = 0; i < nb_hist; i++)
            printf("%3d  %s\n", i + 1, historique[i]);
        return 1;
    }

    /* osinfo */
    if (strcmp(args[0], "osinfo") == 0) {
        printf("Systèmes d'Exploitation -- UIR/ESIN\n");
        return 1;
    }

    /* export VAR=VAL */
    if (strcmp(args[0], "export") == 0) {
        for (int i = 1; i < n; i++) {
            char *egal = strchr(args[i], '=');
            if (egal) {
                /* putenv attend une chaîne "NOM=VAL" persistante */
                putenv(args[i]);
            } else {
                /* export VAR sans valeur : on le met à "" si pas défini */
                char *val = getenv(args[i]);
                if (!val) setenv(args[i], "", 1);
            }
        }
        return 1;
    }

    return 0; /* pas un builtin */
}

/* ================================================================
   VÉRIFIE si args[] contient une redirection (>, >>, <)
   ================================================================ */
static int a_redirection(char *args[], int n)
{
    for (int i = 0; i < n; i++) {
        if (strcmp(args[i], ">") == 0 ||
            strcmp(args[i], ">>") == 0 ||
            strcmp(args[i], "<") == 0)
            return 1;
    }
    return 0;
}

/* ================================================================
   EXÉCUTION D'UNE COMMANDE SIMPLE (avec fork/execvp)
   bg = 1 si on veut exécuter en arrière-plan
   ================================================================ */
static int executer_commande(char *args[], int n, int bg)
{
    if (n == 0 || args[0] == NULL) return 0;

    /* Si c'est un builtin SANS redirection, on l'exécute directement */
    if (!a_redirection(args, n)) {
        if (executer_builtin(args, n)) return dernier_code;
    }

    /* Résoudre les alias */
    resoudre_alias(args, n);

    /* Créer un processus fils */
    pid_t pid = fork();
    if (pid < 0) {
        perror("fork");
        return 1;
    }

    if (pid == 0) {
        /* --- Processus fils --- */

        /* Si arrière-plan, déconnecter du terminal (groupe de processus) */
        if (bg) setpgid(0, 0);

        /* Gérer les redirections dans le fils */
        gerer_redirections(args, &n);

        /* Restaurer SIGINT dans le fils (le parent l'ignore) */
        signal(SIGINT, SIG_DFL);

        /* Tenter builtin avec redirections déjà appliquées */
        if (executer_builtin(args, n)) exit(dernier_code);

        execvp(args[0], args);
        /* execvp n'a pas réussi */
        fprintf(stderr, "ocsh: commande introuvable: %s\n", args[0]);
        exit(127);
    }

    /* --- Processus parent --- */
    if (bg) {
        dernier_bg_pid = pid;
        printf("[arrière-plan] PID %d\n", pid);
        return 0;
    }

    /* Attendre la fin du fils */
    int status;
    waitpid(pid, &status, 0);
    if (WIFEXITED(status))
        dernier_code = WEXITSTATUS(status);
    else
        dernier_code = 1;
    return dernier_code;
}

/* ================================================================
   EXÉCUTION D'UN PIPELINE  cmd1 -> cmd2 -> cmd3
   segments : tableau de lignes de commande séparées par ->
   nb_seg   : nombre de segments
   bg       : arrière-plan pour toute la chaîne
   ================================================================ */
static int executer_pipeline(char *segments[], int nb_seg, int bg)
{
    if (nb_seg == 1) {
        /* Pas de pipe : commande simple */
        char *args[MAX_ARGS];
        int n = decoupe_args(segments[0], args, MAX_ARGS);
        return executer_commande(args, n, bg);
    }

    /* On crée nb_seg - 1 pipes */
    int tubes[MAX_SEGMENTS - 1][2];
    for (int i = 0; i < nb_seg - 1; i++) {
        if (pipe(tubes[i]) < 0) {
            perror("pipe");
            return 1;
        }
    }

    pid_t pids[MAX_SEGMENTS];

    for (int i = 0; i < nb_seg; i++) {
        char *args[MAX_ARGS];
        int n = decoupe_args(segments[i], args, MAX_ARGS);

        /* Vérifier si c'est un builtin : les builtins dans un pipe
           s'exécutent dans un sous-processus (comportement standard) */

        pids[i] = fork();
        if (pids[i] < 0) {
            perror("fork");
            return 1;
        }

        if (pids[i] == 0) {
            /* --- Fils i --- */
            signal(SIGINT, SIG_DFL);

            /* Brancher l'entrée sur le pipe précédent */
            if (i > 0) {
                dup2(tubes[i-1][0], STDIN_FILENO);
            }
            /* Brancher la sortie sur le pipe suivant */
            if (i < nb_seg - 1) {
                dup2(tubes[i][1], STDOUT_FILENO);
            }

            /* Fermer tous les descripteurs de pipe dans le fils */
            for (int j = 0; j < nb_seg - 1; j++) {
                close(tubes[j][0]);
                close(tubes[j][1]);
            }

            /* Redirections éventuelles (>, <, >>) sur ce segment */
            gerer_redirections(args, &n);

            /* Alias */
            resoudre_alias(args, n);

            /* Essayer builtin en sous-processus */
            if (executer_builtin(args, n)) exit(0);

            execvp(args[0], args);
            fprintf(stderr, "ocsh: commande introuvable: %s\n", args[0]);
            exit(127);
        }
    }

    /* Parent : fermer tous les pipes */
    for (int i = 0; i < nb_seg - 1; i++) {
        close(tubes[i][0]);
        close(tubes[i][1]);
    }

    /* Attendre tous les fils */
    int status = 0;
    if (!bg) {
        for (int i = 0; i < nb_seg; i++) {
            int s;
            waitpid(pids[i], &s, 0);
            if (i == nb_seg - 1 && WIFEXITED(s))
                status = WEXITSTATUS(s);
        }
    } else {
        dernier_bg_pid = pids[nb_seg - 1];
        printf("[arrière-plan] PID %d\n", pids[nb_seg - 1]);
    }

    dernier_code = status;
    return status;
}

/* ================================================================
   DÉCOUPAGE DE LA LIGNE EN SEGMENTS (séparés par ->)
   ================================================================ */
static int decoupe_pipeline(char *ligne, char *segments[], int max_seg)
{
    int n = 0;
    char *p = ligne;
    char *debut = ligne;

    while (*p != '\0' && n < max_seg - 1) {
        if (p[0] == '-' && p[1] == '>') {
            /* Fin du segment courant */
            *p = '\0';
            segments[n++] = trim(debut);
            p += 2;
            debut = p;
        } else {
            p++;
        }
    }
    /* Dernier segment */
    segments[n++] = trim(debut);
    return n;
}

/* ================================================================
   CHARGEMENT DU FICHIER .ocshrc
   ================================================================ */
static void charger_ocshrc(void);  /* déclaration anticipée */

/* ================================================================
   EXÉCUTION D'UNE LIGNE COMPLÈTE
   ================================================================ */
static void executer_ligne(char *ligne)
{
    /* Supprimer le \n */
    ligne[strcspn(ligne, "\n")] = '\0';

    /* Supprimer les espaces en début/fin */
    ligne = trim(ligne);
    if (strlen(ligne) == 0) return;

    /* Ignorer les commentaires */
    if (ligne[0] == '#') return;

    /* Substitution de commande d'abord */
    char apres_subst[MAX_LIGNE];
    substitution_commande(ligne, apres_subst, sizeof(apres_subst));

    /* Expansion des variables */
    char apres_vars[MAX_LIGNE];
    expanse_variables(apres_subst, apres_vars, sizeof(apres_vars));

    /* Vérifier arrière-plan */
    int bg = 0;
    int len = strlen(apres_vars);
    if (len > 0 && apres_vars[len - 1] == '&') {
        bg = 1;
        apres_vars[len - 1] = '\0';
        len--;
        while (len > 0 && apres_vars[len - 1] == ' ') {
            apres_vars[--len] = '\0';
        }
    }

    /* Découper en segments de pipe */
    char *segments[MAX_SEGMENTS];
    char copie[MAX_LIGNE];
    strncpy(copie, apres_vars, sizeof(copie) - 1);
    copie[sizeof(copie) - 1] = '\0';

    int nb_seg = decoupe_pipeline(copie, segments, MAX_SEGMENTS);

    executer_pipeline(segments, nb_seg, bg);
}

/* ================================================================
   MODE SCRIPT : exécuter un fichier .ocsh
   Supporte if/for/while simples (un niveau d'imbrication)
   ================================================================ */

/* Évalue une condition "simple" : exécute la commande et vérifie $? */
static int evaluer_condition(char *cond)
{
    char copie[MAX_LIGNE];
    strncpy(copie, cond, sizeof(copie) - 1);
    copie[sizeof(copie) - 1] = '\0';
    char *args[MAX_ARGS];
    int n = decoupe_args(copie, args, MAX_ARGS);
    if (n == 0) return 0;
    resoudre_alias(args, n);

    pid_t pid = fork();
    if (pid == 0) {
        execvp(args[0], args);
        exit(127);
    }
    int status;
    waitpid(pid, &status, 0);
    return WIFEXITED(status) ? WEXITSTATUS(status) : 1;
}

static void executer_script(const char *chemin)
{
    FILE *f = fopen(chemin, "r");
    if (!f) { perror(chemin); return; }

    char ligne[MAX_LIGNE];
    /* Bloc if/for/while : on stocke les lignes et on les exécute */
    char bloc[256][MAX_LIGNE];
    int  nb_bloc = 0;
    int  dans_if = 0, condition_if = 0;
    int  dans_for = 0;
    char for_var[64], for_vals[MAX_LIGNE];
    int  dans_while = 0;
    char while_cond[MAX_LIGNE];

    while (fgets(ligne, sizeof(ligne), f)) {
        ligne[strcspn(ligne, "\n")] = '\0';
        char *l = trim(ligne);
        if (strlen(l) == 0 || l[0] == '#') continue;

        /* --- if --- */
        if (strncmp(l, "if ", 3) == 0) {
            char *cond = trim(l + 3);
            /* Enlever "then" si présent */
            char *then = strstr(cond, " then");
            if (then) *then = '\0';
            condition_if = (evaluer_condition(cond) == 0); /* 0 = succès en shell */
            dans_if = 1;
            nb_bloc = 0;
            continue;
        }
        if (strcmp(l, "fi") == 0) {
            if (dans_if && condition_if) {
                for (int i = 0; i < nb_bloc; i++)
                    executer_ligne(bloc[i]);
            }
            dans_if = 0;
            nb_bloc = 0;
            continue;
        }
        if (strcmp(l, "else") == 0) {
            if (dans_if) {
                if (condition_if) {
                    for (int i = 0; i < nb_bloc; i++)
                        executer_ligne(bloc[i]);
                }
                condition_if = !condition_if;
                nb_bloc = 0;
            }
            continue;
        }

        /* --- for --- */
        if (strncmp(l, "for ", 4) == 0) {
            /* for VAR in val1 val2 ... */
            char *p = l + 4;
            char *var_fin = strchr(p, ' ');
            if (var_fin) {
                *var_fin = '\0';
                strncpy(for_var, p, sizeof(for_var) - 1);
                for_var[sizeof(for_var) - 1] = '\0';
                p = var_fin + 1;
                if (strncmp(p, "in ", 3) == 0) p += 3;
                strncpy(for_vals, p, sizeof(for_vals) - 1);
                for_vals[sizeof(for_vals) - 1] = '\0';
            }
            dans_for = 1;
            nb_bloc = 0;
            continue;
        }
        if (strcmp(l, "done") == 0 && dans_for) {
            /* Itérer sur les valeurs */
            char vals_copie[MAX_LIGNE];
            strncpy(vals_copie, for_vals, sizeof(vals_copie) - 1);
            vals_copie[sizeof(vals_copie) - 1] = '\0';
            char *tok = strtok(vals_copie, " \t");
            while (tok) {
                setenv(for_var, tok, 1);
                for (int i = 0; i < nb_bloc; i++)
                    executer_ligne(bloc[i]);
                tok = strtok(NULL, " \t");
            }
            dans_for = 0;
            nb_bloc = 0;
            continue;
        }

        /* --- while --- */
        if (strncmp(l, "while ", 6) == 0) {
            strncpy(while_cond, l + 6, sizeof(while_cond) - 1);
            while_cond[sizeof(while_cond) - 1] = '\0';
            /* Enlever "do" si présent */
            char *doo = strstr(while_cond, " do");
            if (doo) *doo = '\0';
            dans_while = 1;
            nb_bloc = 0;
            continue;
        }
        if (strcmp(l, "done") == 0 && dans_while) {
            /* Exécuter le bloc tant que la condition est vraie */
            int iterations = 0;
            while (evaluer_condition(while_cond) == 0 && iterations < 10000) {
                for (int i = 0; i < nb_bloc; i++)
                    executer_ligne(bloc[i]);
                iterations++;
            }
            dans_while = 0;
            nb_bloc = 0;
            continue;
        }

        /* Accumuler les lignes dans un bloc if/for/while */
        if (dans_if || dans_for || dans_while) {
            if (nb_bloc < 256) {
                strncpy(bloc[nb_bloc], l, MAX_LIGNE - 1);
                bloc[nb_bloc][MAX_LIGNE - 1] = '\0';
                nb_bloc++;
            }
            continue;
        }

        /* Ligne normale */
        executer_ligne(l);
    }

    fclose(f);
}

/* ================================================================
   CHARGEMENT DE .ocshrc
   ================================================================ */
static void charger_ocshrc(void)
{
    char chemin[512];
    char *home = getenv("HOME");
    if (!home) return;
    snprintf(chemin, sizeof(chemin), "%s/.ocshrc", home);
    if (access(chemin, F_OK) == 0)
        executer_script(chemin);
}

/* ================================================================
   BOUCLE PRINCIPALE (REPL)
   ================================================================ */
static void boucle_principale(void)
{
    char ligne[MAX_LIGNE];

    while (1) {
        /* Afficher le prompt avec le répertoire courant */
        char cwd[512];
        if (getcwd(cwd, sizeof(cwd)) == NULL)
            strcpy(cwd, "?");

        printf("ocsh:%s> ", cwd);
        fflush(stdout);

        /* Lire une ligne */
        if (fgets(ligne, sizeof(ligne), stdin) == NULL) {
            /* EOF (Ctrl+D) */
            printf("\nAu revoir !\n");
            break;
        }

        /* Supprimer le \n */
        ligne[strcspn(ligne, "\n")] = '\0';

        char *l = trim(ligne);
        if (strlen(l) == 0) continue;

        /* Ajouter à l'historique */
        ajouter_hist(l);

        /* Exécuter */
        executer_ligne(l);
    }
}

/* ================================================================
   MAIN
   ================================================================ */
int main(int argc, char *argv[])
{
    /* Gérer SIGCHLD pour éviter les zombies */
    struct sigaction sa;
    sa.sa_handler = sigchld_handler;
    sigemptyset(&sa.sa_mask);
    sa.sa_flags = SA_RESTART | SA_NOCLDSTOP;
    sigaction(SIGCHLD, &sa, NULL);

    /* Ignorer Ctrl+C dans le shell (les fils le reçoivent quand même) */
    signal(SIGINT, SIG_IGN);

    /* Charger la configuration */
    charger_ocshrc();

    /* Mode script : ocsh script.ocsh */
    if (argc >= 2) {
        executer_script(argv[1]);
        return dernier_code;
    }

    /* Mode interactif */
    printf("Bienvenue dans ocsh - Mini-shell en C\n");
    printf("Tapez 'info' pour l'aide, 'quit' pour quitter.\n");
    boucle_principale();

    /* Libérer l'historique */
    for (int i = 0; i < nb_hist; i++)
        free(historique[i]);

    return 0;
}
