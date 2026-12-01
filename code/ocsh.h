/*
 * ocsh.h - Déclarations communes du mini-shell ocsh
 *
 * Organisation du code :
 *   main.c     : boucle REPL, signaux, historique, .ocshrc
 *   lineedit.c : lecture de ligne (flèches, historique, complétion Tab)
 *   parser.c   : expansion ($VAR, $(...)), découpage en arguments et en "->"
 *   exec.c     : builtins, alias, redirections, pipes, fork/execvp/wait
 *   jobs.c     : tâches en arrière-plan, SIGCHLD, jobs / fg / bg
 *   script.c   : mode script (if / else / for / while, imbriqués)
 */
#ifndef OCSH_H
#define OCSH_H

#include <sys/types.h>

#define MAX_LIGNE    1024   /* taille max d'une ligne de commande      */
#define MAX_ARGS     128    /* nombre max d'arguments par commande     */
#define MAX_HIST     100    /* nombre de commandes gardées en mémoire  */
#define MAX_SEGMENTS 32     /* nombre max de commandes reliées par ->  */
#define MAX_JOBS     32     /* nombre max de tâches simultanées        */

/* ---------- Variables globales (définies dans main.c) ---------- */
extern char *historique[MAX_HIST];
extern int   nb_hist;
extern int   dernier_code;      /* valeur de $?                        */
extern pid_t dernier_bg_pid;    /* valeur de $!                        */
extern int   shell_interactif;  /* 1 si stdin est un terminal          */
extern pid_t shell_pgid;        /* groupe de processus du shell        */

/* ---------- main.c ---------- */
void ajouter_hist(const char *ligne);

/* ---------- lineedit.c ---------- */
void sauver_terminal(void);
int  lire_ligne(const char *prompt, char *buf, int taille);

/* ---------- parser.c ---------- */
/* Jetons spéciaux de redirection : on les compare par adresse, ce qui
 * permet de distinguer  >  (redirection) de  ">"  (texte entre guillemets). */
extern const char REDIR_SORTIE[];   /* >  */
extern const char REDIR_AJOUT[];    /* >> */
extern const char REDIR_ENTREE[];   /* <  */
extern const char REDIR_ERREUR[];   /* 2>   (stderr vers un fichier)       */
extern const char REDIR_ERR_AJOUT[];/* 2>>  (stderr ajouté à un fichier)   */
extern const char REDIR_ERR_OUT[];  /* 2>&1 (stderr vers la même sortie)   */

/* Marqueur placé par expanser_ligne() devant un caractère spécial (> < " ')
 * venant d'une expansion : decoupe_args() le traite alors comme du texte.
 * Ainsi  say $(say "a -> b")  affiche "a -> b" au lieu de rediriger. */
#define LITTERAL '\x01'

char *trim(char *s);
int   est_redirection(const char *arg);
void  expanser_ligne(const char *src, char *dst, int dst_size);
int   decoupe_args(const char *ligne, char *stock, char *args[], int max_args);
int   decoupe_pipeline(char *ligne, char *segments[], int max_seg);

/* ---------- exec.c ---------- */
void resoudre_alias(char *args[]);
int  est_builtin(const char *nom);
int  executer_builtin(char *args[], int n);
void executer_ligne(const char *ligne);

/* ---------- jobs.c ---------- */
typedef struct {
    int   utilise;                 /* case occupée ?                      */
    int   id;                      /* numéro affiché : [1], [2]...        */
    pid_t pgid;                    /* groupe de processus (0 si aucun)    */
    pid_t pids[MAX_SEGMENTS];      /* PID de chaque commande (0 = fini)   */
    int   nb;                      /* nombre de processus                 */
    volatile int restants;         /* processus encore vivants            */
    volatile int stoppe;           /* arrêté par Ctrl+Z ?                 */
    char  cmd[128];                /* texte de la commande                */
} job_t;

void installer_sigchld(void);
void bloquer_sigchld(void);
void debloquer_sigchld(void);
void job_ajouter(job_t *j);
void jobs_notifier(void);
void attendre_premier_plan(job_t *j);
int  builtin_jobs(char *args[], int n);
int  builtin_fg(char *args[], int n);
int  builtin_bg(char *args[], int n);

/* ---------- script.c ---------- */
int executer_fichier(const char *chemin);

#endif
