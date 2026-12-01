/*
 * jobs.c - Processus en arrière-plan, SIGCHLD et contrôle des tâches
 *
 * Rappel : quand un fils se termine, il reste un ZOMBIE (son code de retour
 * est gardé par le noyau) tant que le parent n'a pas appelé wait()/waitpid().
 *
 *   - Commande au premier plan : le shell attend avec waitpid() (bloquant).
 *   - Commande en arrière-plan (&) : le shell n'attend pas. Quand le fils
 *     se termine, le noyau envoie SIGCHLD au shell ; notre gestionnaire
 *     appelle waitpid(pid, WNOHANG) pour récupérer le zombie sans bloquer.
 *
 * Le gestionnaire ne regarde QUE les PID de la table des tâches : il ne
 * vole donc jamais le code de retour d'une commande au premier plan.
 *
 * Builtins optionnels : jobs (liste), fg (ramener au premier plan),
 * bg (relancer en arrière-plan une tâche stoppée par Ctrl+Z).
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <signal.h>
#include <unistd.h>
#include <sys/wait.h>
#include "ocsh.h"

static job_t table_jobs[MAX_JOBS];

/* ------------------------------------------------------------------ */
/*  SIGCHLD                                                            */
/* ------------------------------------------------------------------ */

/*
 * Gestionnaire de SIGCHLD. Il s'exécute "au milieu" du programme, donc on
 * n'y utilise que des fonctions sûres (waitpid) : pas de printf ici.
 * L'affichage "[1] Terminé" est fait plus tard par jobs_notifier().
 */
static void sigchld_handler(int sig)
{
    (void)sig;
    int sauv_errno = errno;          /* waitpid peut modifier errno */

    for (int i = 0; i < MAX_JOBS; i++) {
        job_t *j = &table_jobs[i];
        if (!j->utilise) continue;
        for (int k = 0; k < j->nb; k++) {
            int status;
            if (j->pids[k] > 0 && waitpid(j->pids[k], &status, WNOHANG) == j->pids[k]) {
                j->pids[k] = 0;      /* zombie récupéré */
                j->restants--;
            }
        }
    }
    errno = sauv_errno;
}

void installer_sigchld(void)
{
    struct sigaction sa;
    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = sigchld_handler;
    sigemptyset(&sa.sa_mask);
    /* SA_RESTART : read()/waitpid() interrompus sont relancés
       SA_NOCLDSTOP : pas de signal quand un fils est juste stoppé */
    sa.sa_flags = SA_RESTART | SA_NOCLDSTOP;
    sigaction(SIGCHLD, &sa, NULL);
}

/* Bloquer SIGCHLD pendant qu'on modifie la table (évite une course
 * entre le code principal et le gestionnaire de signal). */
void bloquer_sigchld(void)
{
    sigset_t s;
    sigemptyset(&s);
    sigaddset(&s, SIGCHLD);
    sigprocmask(SIG_BLOCK, &s, NULL);
}

void debloquer_sigchld(void)
{
    sigset_t s;
    sigemptyset(&s);
    sigaddset(&s, SIGCHLD);
    sigprocmask(SIG_UNBLOCK, &s, NULL);
}

/* ------------------------------------------------------------------ */
/*  Table des tâches                                                   */
/* ------------------------------------------------------------------ */

/* Ajoute une tâche à la table (SIGCHLD doit être bloqué par l'appelant) */
void job_ajouter(job_t *j)
{
    for (int i = 0; i < MAX_JOBS; i++) {
        if (!table_jobs[i].utilise) {
            table_jobs[i] = *j;
            table_jobs[i].utilise = 1;
            table_jobs[i].id = i + 1;
            j->id = i + 1;
            return;
        }
    }
    fprintf(stderr, "ocsh: trop de tâches\n");
}

/* Affiche les tâches terminées et libère leur case (appelé avant le prompt) */
void jobs_notifier(void)
{
    bloquer_sigchld();
    for (int i = 0; i < MAX_JOBS; i++) {
        job_t *j = &table_jobs[i];
        if (j->utilise && j->restants <= 0) {
            printf("[%d]  Terminé    %s\n", j->id, j->cmd);
            j->utilise = 0;
        }
    }
    debloquer_sigchld();
    fflush(stdout);
}

/* Envoie un signal à tous les processus d'une tâche */
static void signaler_job(job_t *j, int sig)
{
    if (j->pgid > 0) {
        kill(-j->pgid, sig);         /* PID négatif = tout le groupe */
    } else {
        for (int k = 0; k < j->nb; k++)
            if (j->pids[k] > 0) kill(j->pids[k], sig);
    }
}

/*
 * Attend la fin d'une tâche au premier plan. Si elle est stoppée par
 * Ctrl+Z (WUNTRACED), on la range dans la table pour un futur fg/bg.
 * Met à jour $? avec le code du dernier processus du pipeline.
 */
void attendre_premier_plan(job_t *j)
{
    /* En mode interactif, on donne le terminal au groupe de la tâche :
       c'est elle (et pas le shell) qui recevra Ctrl+C et Ctrl+Z. */
    if (shell_interactif && j->pgid > 0)
        tcsetpgrp(STDIN_FILENO, j->pgid);

    for (int k = 0; k < j->nb; k++) {
        if (j->pids[k] <= 0) continue;
        int status;
        pid_t r;
        do {
            r = waitpid(j->pids[k], &status, WUNTRACED);
        } while (r < 0 && errno == EINTR);
        if (r < 0) continue;

        if (WIFSTOPPED(status)) {                    /* Ctrl+Z */
            j->stoppe = 1;
            break;
        }
        j->pids[k] = 0;
        j->restants--;
        if (k == j->nb - 1) {
            if (WIFEXITED(status))
                dernier_code = WEXITSTATUS(status);
            else if (WIFSIGNALED(status)) {          /* tué par un signal */
                dernier_code = 128 + WTERMSIG(status);
                if (WTERMSIG(status) == SIGINT) printf("\n");
            }
        }
    }

    /* Le shell reprend le contrôle du terminal */
    if (shell_interactif && j->pgid > 0)
        tcsetpgrp(STDIN_FILENO, shell_pgid);

    if (j->stoppe) {
        bloquer_sigchld();
        job_ajouter(j);
        debloquer_sigchld();
        printf("\n[%d]  Stoppé     %s\n", j->id, j->cmd);
        dernier_code = 128 + SIGTSTP;
    }
}

/* ------------------------------------------------------------------ */
/*  Builtins jobs / fg / bg                                            */
/* ------------------------------------------------------------------ */

/* Trouve une tâche : "%2", "2" ou rien (= la plus récente) */
static job_t *trouver_job(char *args[], int n)
{
    if (n >= 2) {
        int id = atoi(args[1][0] == '%' ? args[1] + 1 : args[1]);
        if (id >= 1 && id <= MAX_JOBS && table_jobs[id - 1].utilise)
            return &table_jobs[id - 1];
        return NULL;
    }
    for (int i = MAX_JOBS - 1; i >= 0; i--)
        if (table_jobs[i].utilise && table_jobs[i].restants > 0)
            return &table_jobs[i];
    return NULL;
}

int builtin_jobs(char *args[], int n)
{
    (void)args; (void)n;
    bloquer_sigchld();
    for (int i = 0; i < MAX_JOBS; i++) {
        job_t *j = &table_jobs[i];
        if (j->utilise && j->restants > 0)
            printf("[%d]  %-10s PID %-7d %s\n", j->id,
                   j->stoppe ? "Stoppé" : "En cours", (int)j->pids[j->nb - 1], j->cmd);
    }
    debloquer_sigchld();
    return 0;
}

int builtin_fg(char *args[], int n)
{
    bloquer_sigchld();
    job_t *trouve = trouver_job(args, n);
    if (!trouve) {
        debloquer_sigchld();
        fprintf(stderr, "fg: tâche introuvable\n");
        return 1;
    }
    job_t j = *trouve;               /* copie, puis on la retire de la table */
    trouve->utilise = 0;
    debloquer_sigchld();

    printf("%s\n", j.cmd);
    j.stoppe = 0;
    if (shell_interactif && j.pgid > 0)
        tcsetpgrp(STDIN_FILENO, j.pgid);
    signaler_job(&j, SIGCONT);       /* relance la tâche si elle était stoppée */
    attendre_premier_plan(&j);
    return dernier_code;
}

int builtin_bg(char *args[], int n)
{
    bloquer_sigchld();
    job_t *j = trouver_job(args, n);
    if (!j) {
        debloquer_sigchld();
        fprintf(stderr, "bg: tâche introuvable\n");
        return 1;
    }
    j->stoppe = 0;
    signaler_job(j, SIGCONT);
    printf("[%d]  %s &\n", j->id, j->cmd);
    debloquer_sigchld();
    return 0;
}
