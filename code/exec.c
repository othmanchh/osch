/*
 * exec.c - Exécution des commandes
 *
 *   - builtins (go, quit, path, say, info, past, osinfo, export, jobs, fg, bg)
 *   - alias (list -> ls, show -> cat, ...)
 *   - redirections >, >>, < avec open() + dup2()
 *   - pipelines "->" avec pipe() + dup2()
 *   - création de processus : fork() -> execvp() -> waitpid()
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <unistd.h>
#include <fcntl.h>
#include <signal.h>
#include <sys/wait.h>
#include "ocsh.h"

/* ------------------------------------------------------------------ */
/*  Alias                                                              */
/* ------------------------------------------------------------------ */

/* Table des alias : commande ocsh -> vraie commande Linux */
static const char *alias_ocsh[][2] = {
    { "list",    "ls"    },
    { "show",    "cat"   },
    { "copy",    "cp"    },
    { "move",    "mv"    },
    { "del",     "rm"    },
    { "newdir",  "mkdir" },
    { "newfile", "touch" },
    { NULL,      NULL    }
};

/* Remplace args[0] par la commande Linux si c'est un alias */
void resoudre_alias(char *args[])
{
    if (args[0] == NULL) return;
    for (int i = 0; alias_ocsh[i][0] != NULL; i++) {
        if (strcmp(args[0], alias_ocsh[i][0]) == 0) {
            args[0] = (char *)alias_ocsh[i][1];
            return;
        }
    }
}

/* ------------------------------------------------------------------ */
/*  Builtins                                                           */
/* ------------------------------------------------------------------ */

/* Liste des builtins (utilisée aussi par la complétion Tab) */
static const char *noms_builtins[] = {
    "go", "quit", "path", "say", "info", "past", "osinfo",
    "export", "jobs", "fg", "bg", NULL
};

int est_builtin(const char *nom)
{
    for (int i = 0; noms_builtins[i] != NULL; i++)
        if (strcmp(nom, noms_builtins[i]) == 0)
            return 1;
    return 0;
}

/* Vérifie qu'un nom de variable est valide : lettre ou _, puis alphanum */
static int nom_variable_valide(const char *s, size_t len)
{
    if (len == 0 || !(isalpha((unsigned char)s[0]) || s[0] == '_')) return 0;
    for (size_t i = 1; i < len; i++)
        if (!(isalnum((unsigned char)s[i]) || s[i] == '_')) return 0;
    return 1;
}

/* Définit NOM=VALEUR dans l'environnement ; retourne 0 si OK */
static int affecter_variable(const char *affectation)
{
    const char *egal = strchr(affectation, '=');
    if (!egal || !nom_variable_valide(affectation, egal - affectation)) {
        fprintf(stderr, "ocsh: nom de variable invalide: %s\n", affectation);
        return 1;
    }
    char nom[64];
    size_t len = egal - affectation;
    if (len >= sizeof(nom)) len = sizeof(nom) - 1;
    memcpy(nom, affectation, len);
    nom[len] = '\0';
    setenv(nom, egal + 1, 1);   /* hérité par les fils lors de execvp */
    return 0;
}

/*
 * Exécute un builtin dans le processus courant.
 * Retourne son code de retour (0 = succès), qui deviendra $?.
 *
 * Pourquoi "go" (cd) DOIT être un builtin : chdir() ne change le répertoire
 * que du processus qui l'appelle. Si on faisait fork() puis chdir() dans le
 * fils, seul le fils changerait de dossier, puis il mourrait : le shell
 * resterait au même endroit.
 */
int executer_builtin(char *args[], int n)
{
    const char *cmd = args[0];

    if (strcmp(cmd, "go") == 0) {                       /* cd */
        const char *dest = (n >= 2) ? args[1] : getenv("HOME");
        if (dest == NULL) dest = "/";
        if (chdir(dest) != 0) {
            perror("go");
            return 1;
        }
        char cwd[1024];
        if (getcwd(cwd, sizeof(cwd))) setenv("PWD", cwd, 1);
        return 0;
    }

    if (strcmp(cmd, "quit") == 0) {                     /* exit */
        int code = (n >= 2) ? atoi(args[1]) : dernier_code;
        if (shell_interactif) printf("Au revoir !\n");
        exit(code);                                     /* atexit sauve l'historique */
    }

    if (strcmp(cmd, "path") == 0) {                     /* pwd */
        char cwd[1024];
        if (getcwd(cwd, sizeof(cwd)) == NULL) {
            perror("path");
            return 1;
        }
        printf("%s\n", cwd);
        return 0;
    }

    if (strcmp(cmd, "say") == 0) {                      /* echo */
        for (int i = 1; i < n; i++)
            printf("%s%s", args[i], (i < n - 1) ? " " : "");
        printf("\n");
        return 0;
    }

    if (strcmp(cmd, "info") == 0) {                     /* help */
        printf("ocsh - Mini-shell en C\n\n");
        printf("Builtins :\n");
        printf("  go [rep]        changer de répertoire        (cd)\n");
        printf("  quit [code]     quitter le shell             (exit)\n");
        printf("  path            répertoire courant           (pwd)\n");
        printf("  say [texte]     afficher un texte            (echo)\n");
        printf("  info            afficher cette aide          (help)\n");
        printf("  past            historique des commandes     (history)\n");
        printf("  osinfo          informations du cours\n");
        printf("  export V=val    définir une variable d'environnement\n");
        printf("  jobs / fg / bg  contrôle des tâches\n\n");
        printf("Alias : list=ls  show=cat  copy=cp  move=mv  del=rm\n");
        printf("        newdir=mkdir  newfile=touch\n\n");
        printf("Opérateurs : cmd > f   cmd >> f   cmd < f   cmd1 -> cmd2   cmd &\n");
        printf("             cmd 2> f   cmd 2>> f   cmd > f 2>&1   (erreurs, stderr)\n");
        printf("Variables  : $VAR ${VAR} $? $! $$   Substitution : $(cmd) `cmd`\n");
        printf("Script     : ./ocsh script.ocsh  (if/else/fi, for/do/done, while/do/done)\n");
        printf("Clavier    : Tab = complétion, flèches haut/bas = historique\n");
        return 0;
    }

    if (strcmp(cmd, "past") == 0) {                     /* history */
        for (int i = 0; i < nb_hist; i++)
            printf("%4d  %s\n", i + 1, historique[i]);
        return 0;
    }

    if (strcmp(cmd, "osinfo") == 0) {
        printf("Systèmes d'Exploitation -- UIR/ESIN\n");
        return 0;
    }

    if (strcmp(cmd, "export") == 0) {
        int code = 0;
        for (int i = 1; i < n; i++) {
            if (strchr(args[i], '='))
                code |= affecter_variable(args[i]);
            else if (getenv(args[i]) == NULL)
                setenv(args[i], "", 1);
        }
        return code;
    }

    if (strcmp(cmd, "jobs") == 0) return builtin_jobs(args, n);
    if (strcmp(cmd, "fg") == 0)   return builtin_fg(args, n);
    if (strcmp(cmd, "bg") == 0)   return builtin_bg(args, n);

    return 1;
}

/* ------------------------------------------------------------------ */
/*  Redirections                                                       */
/* ------------------------------------------------------------------ */

/*
 * Applique >, >>, <, 2>, 2>> et 2>&1 :
 *   1. open() du fichier -> nouveau descripteur fd
 *   2. dup2(fd, 1) : le descripteur 1 (stdout) pointe maintenant vers le
 *      fichier ; (dup2(fd, 0) pour stdin, dup2(fd, 2) pour stderr)
 *   3. close(fd) : la copie suffit
 * 2>&1 n'ouvre rien : dup2(1, 2) fait pointer stderr là où va stdout.
 * Les redirections sont appliquées de gauche à droite, comme bash :
 * "cmd > f 2>&1" envoie tout dans f.
 * Les jetons de redirection sont retirés de args.
 * Retourne 0 si tout va bien, -1 en cas d'erreur.
 */
static int appliquer_redirections(char *args[], int *n)
{
    int nouveau_n = 0;

    for (int i = 0; i < *n; i++) {
        const char *op = args[i];
        if (!est_redirection(op)) {
            args[nouveau_n++] = args[i];     /* argument normal : on le garde */
            continue;
        }

        if (op == REDIR_ERR_OUT) {           /* 2>&1 : pas de fichier */
            dup2(STDOUT_FILENO, STDERR_FILENO);
            continue;
        }

        if (i + 1 >= *n || est_redirection(args[i + 1])) {
            fprintf(stderr, "ocsh: erreur de syntaxe après '%s'\n", op);
            return -1;
        }
        const char *fichier = args[++i];

        int fd, cible;
        if (op == REDIR_SORTIE || op == REDIR_ERREUR) {
            fd = open(fichier, O_WRONLY | O_CREAT | O_TRUNC, 0644);
            cible = (op == REDIR_SORTIE) ? STDOUT_FILENO : STDERR_FILENO;
        } else if (op == REDIR_AJOUT || op == REDIR_ERR_AJOUT) {
            fd = open(fichier, O_WRONLY | O_CREAT | O_APPEND, 0644);
            cible = (op == REDIR_AJOUT) ? STDOUT_FILENO : STDERR_FILENO;
        } else {
            fd = open(fichier, O_RDONLY);
            cible = STDIN_FILENO;
        }
        if (fd < 0) {
            perror(fichier);
            return -1;
        }
        dup2(fd, cible);
        close(fd);
    }
    args[nouveau_n] = NULL;
    *n = nouveau_n;
    return 0;
}

static int contient_redirection(char *args[], int n)
{
    for (int i = 0; i < n; i++)
        if (est_redirection(args[i]))
            return 1;
    return 0;
}

/*
 * Builtin lancé directement dans le shell (sans fork) avec redirections :
 * on sauvegarde stdin/stdout/stderr avec dup(), on redirige, on exécute,
 * puis on restaure. Ex : "say hello > f.txt", "go /x 2> err.txt".
 */
static int builtin_avec_redirections(char *args[], int n)
{
    if (!contient_redirection(args, n))
        return executer_builtin(args, n);

    fflush(stdout);
    fflush(stderr);
    int sauv_in  = dup(STDIN_FILENO);
    int sauv_out = dup(STDOUT_FILENO);
    int sauv_err = dup(STDERR_FILENO);
    int code = 1;

    if (appliquer_redirections(args, &n) == 0 && n > 0)
        code = executer_builtin(args, n);

    fflush(stdout);                          /* vider AVANT de restaurer */
    fflush(stderr);
    dup2(sauv_in, STDIN_FILENO);
    dup2(sauv_out, STDOUT_FILENO);
    dup2(sauv_err, STDERR_FILENO);
    close(sauv_in);
    close(sauv_out);
    close(sauv_err);
    return code;
}

/* ------------------------------------------------------------------ */
/*  Pipelines et fork / exec                                           */
/* ------------------------------------------------------------------ */

/* Remet les signaux par défaut dans un fils (le shell, lui, les ignore) */
static void signaux_par_defaut(void)
{
    signal(SIGINT,  SIG_DFL);
    signal(SIGQUIT, SIG_DFL);
    signal(SIGTSTP, SIG_DFL);
    signal(SIGTTIN, SIG_DFL);
    signal(SIGTTOU, SIG_DFL);
    signal(SIGCHLD, SIG_DFL);
    debloquer_sigchld();          /* le masque est hérité par exec */
}

/*
 * Exécute "seg0 -> seg1 -> ... -> segN-1".
 * Pour N commandes on crée N-1 pipes. La commande i :
 *   - lit dans  tubes[i-1][0]  (sauf la première)
 *   - écrit dans tubes[i][1]   (sauf la dernière)
 *
 *   seg0 --tubes[0]--> seg1 --tubes[1]--> seg2
 */
static void executer_pipeline(char *segments[], int nb_seg, int bg, const char *texte)
{
    static char stock[MAX_SEGMENTS][2 * MAX_LIGNE + 2];
    char *args[MAX_SEGMENTS][MAX_ARGS];
    int   nargs[MAX_SEGMENTS];

    for (int i = 0; i < nb_seg; i++) {
        nargs[i] = decoupe_args(segments[i], stock[i], args[i], MAX_ARGS);
        if (nargs[i] == 0) {
            if (nb_seg > 1) fprintf(stderr, "ocsh: erreur de syntaxe près de '->'\n");
            dernier_code = 2;
            return;
        }
        resoudre_alias(args[i]);
    }

    /* Cas 1 : NOM=valeur tout seul -> variable */
    if (nb_seg == 1 && !bg && nargs[0] == 1 && strchr(args[0][0], '=') &&
        args[0][0][0] != '=') {
        dernier_code = affecter_variable(args[0][0]);
        return;
    }

    /* Cas 2 : builtin seul au premier plan -> dans le shell, SANS fork */
    if (nb_seg == 1 && !bg && est_builtin(args[0][0])) {
        dernier_code = builtin_avec_redirections(args[0], nargs[0]);
        return;
    }

    /* Cas 3 : commandes externes et/ou pipeline -> fork() */
    int tubes[MAX_SEGMENTS - 1][2];
    for (int i = 0; i < nb_seg - 1; i++) {
        if (pipe(tubes[i]) < 0) {
            perror("pipe");
            for (int k = 0; k < i; k++) { close(tubes[k][0]); close(tubes[k][1]); }
            dernier_code = 1;
            return;
        }
    }

    job_t job;
    memset(&job, 0, sizeof(job));
    snprintf(job.cmd, sizeof(job.cmd), "%s", texte);

    /* Chaque tâche a son propre groupe de processus (pgid) : ainsi Ctrl+C
       ne touche que la tâche au premier plan, pas celles en arrière-plan. */
    int groupe_propre = bg || shell_interactif;

    fflush(stdout);
    bloquer_sigchld();   /* pas de SIGCHLD avant d'avoir noté les PID */

    for (int i = 0; i < nb_seg; i++) {
        pid_t pid = fork();
        if (pid < 0) {
            perror("fork");
            break;
        }

        if (pid == 0) {
            /* ================= Processus FILS ================= */
            if (groupe_propre) {
                setpgid(0, job.pgid);           /* pgid 0 = mon propre PID */
                if (!bg && shell_interactif)    /* prendre le terminal */
                    tcsetpgrp(STDIN_FILENO, job.pgid ? job.pgid : getpid());
            }
            signaux_par_defaut();

            /* Brancher stdin / stdout sur les pipes voisins */
            if (i > 0)
                dup2(tubes[i - 1][0], STDIN_FILENO);
            if (i < nb_seg - 1)
                dup2(tubes[i][1], STDOUT_FILENO);

            /* Fermer TOUS les bouts de pipe : sinon le lecteur ne verrait
               jamais la fin de fichier (EOF) et attendrait pour toujours. */
            for (int k = 0; k < nb_seg - 1; k++) {
                close(tubes[k][0]);
                close(tubes[k][1]);
            }

            /* Redirections : elles passent après les pipes (comme bash) */
            if (appliquer_redirections(args[i], &nargs[i]) < 0)
                exit(1);
            if (nargs[i] == 0)
                exit(0);

            if (est_builtin(args[i][0])) {     /* builtin dans un pipeline */
                int code = executer_builtin(args[i], nargs[i]);
                fflush(stdout);
                exit(code);
            }

            /* execvp remplace l'image du processus par le programme :
               si tout va bien, cette fonction NE REVIENT JAMAIS. */
            execvp(args[i][0], args[i]);
            fprintf(stderr, "ocsh: commande introuvable: %s\n", args[i][0]);
            exit(127);
        }

        /* ================= Processus PARENT ================= */
        if (groupe_propre) {
            if (job.pgid == 0) job.pgid = pid;  /* le 1er fils = chef du groupe */
            setpgid(pid, job.pgid);            /* (aussi fait par le fils : course) */
        }
        job.pids[job.nb++] = pid;
        job.restants++;
    }

    /* Le parent ferme ses copies des pipes */
    for (int i = 0; i < nb_seg - 1; i++) {
        close(tubes[i][0]);
        close(tubes[i][1]);
    }

    if (bg) {
        /* Arrière-plan : on n'attend pas, SIGCHLD s'en chargera */
        job_ajouter(&job);
        debloquer_sigchld();
        if (job.nb > 0) dernier_bg_pid = job.pids[job.nb - 1];
        printf("[%d] %d\n", job.id, (int)dernier_bg_pid);
        dernier_code = 0;
    } else {
        debloquer_sigchld();
        attendre_premier_plan(&job);
    }
}

/* ------------------------------------------------------------------ */
/*  Point d'entrée : une ligne complète                                */
/* ------------------------------------------------------------------ */

void executer_ligne(const char *ligne_brute)
{
    char ligne[MAX_LIGNE];
    snprintf(ligne, sizeof(ligne), "%s", ligne_brute);
    ligne[strcspn(ligne, "\n")] = '\0';

    char *l = trim(ligne);
    if (*l == '\0' || *l == '#')
        return;

    /* 1. '&' final -> arrière-plan */
    int bg = 0;
    size_t len = strlen(l);
    if (len > 0 && l[len - 1] == '&') {
        bg = 1;
        l[len - 1] = '\0';
        l = trim(l);
    }
    if (*l == '\0') {
        if (bg) fprintf(stderr, "ocsh: erreur de syntaxe près de '&'\n");
        return;
    }

    char texte[MAX_LIGNE];                 /* copie pour l'affichage (jobs) */
    snprintf(texte, sizeof(texte), "%s", l);

    /* 2. Découpage par -> AVANT l'expansion : un "->" qui sortirait d'un
          $(...) ou d'une variable reste du texte, pas un pipe. */
    char *segments[MAX_SEGMENTS];
    int nb_seg = decoupe_pipeline(l, segments, MAX_SEGMENTS);

    /* 3. Expansion de chaque segment ($VAR, $?, $(...), `...`) */
    char etendus[MAX_SEGMENTS][MAX_LIGNE];
    for (int i = 0; i < nb_seg; i++) {
        expanser_ligne(segments[i], etendus[i], MAX_LIGNE);
        segments[i] = trim(etendus[i]);
    }
    if (nb_seg == 1 && *segments[0] == '\0')
        return;                            /* ex : "$VIDE" seul : rien à faire */

    /* 4. Exécution */
    executer_pipeline(segments, nb_seg, bg, texte);
}
