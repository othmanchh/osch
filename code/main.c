/*
 * main.c - Point d'entrée d'ocsh : boucle REPL, signaux, historique, .ocshrc
 *
 * REPL = Read - Eval - Print - Loop :
 *   1. afficher le prompt "ocsh> "
 *   2. lire une ligne                    (lineedit.c)
 *   3. l'analyser et l'exécuter          (parser.c, exec.c)
 *   4. recommencer
 *
 * Utilisation :
 *   ./ocsh                 mode interactif
 *   ./ocsh script.ocsh     mode script
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <signal.h>
#include "ocsh.h"

/* ---------- Variables globales ---------- */
char *historique[MAX_HIST];
int   nb_hist = 0;
int   dernier_code = 0;
pid_t dernier_bg_pid = 0;
int   shell_interactif = 0;
pid_t shell_pgid = 0;

/* ------------------------------------------------------------------ */
/*  Historique (builtin past + flèches haut/bas)                       */
/* ------------------------------------------------------------------ */

/* Ajoute une ligne ; au-delà de MAX_HIST on oublie la plus ancienne */
void ajouter_hist(const char *ligne)
{
    if (nb_hist > 0 && strcmp(historique[nb_hist - 1], ligne) == 0)
        return;                                  /* pas de doublon consécutif */
    if (nb_hist == MAX_HIST) {
        free(historique[0]);
        memmove(historique, historique + 1, sizeof(char *) * (MAX_HIST - 1));
        nb_hist--;
    }
    historique[nb_hist++] = strdup(ligne);
}

/* Fichier ~/.ocsh_history : l'historique est conservé entre les sessions */
static void chemin_historique(char *chemin, size_t taille)
{
    const char *home = getenv("HOME");
    snprintf(chemin, taille, "%s/.ocsh_history", home ? home : ".");
}

static void charger_historique(void)
{
    char chemin[1024], ligne[MAX_LIGNE];
    chemin_historique(chemin, sizeof(chemin));
    FILE *f = fopen(chemin, "r");
    if (!f) return;
    while (fgets(ligne, sizeof(ligne), f)) {
        ligne[strcspn(ligne, "\n")] = '\0';
        if (ligne[0]) ajouter_hist(ligne);
    }
    fclose(f);
}

/* Appelée automatiquement à la sortie (atexit) */
static void sauver_historique(void)
{
    if (!shell_interactif || getpid() != shell_pgid) return;  /* pas dans un fils */
    char chemin[1024];
    chemin_historique(chemin, sizeof(chemin));
    FILE *f = fopen(chemin, "w");
    if (f) {
        for (int i = 0; i < nb_hist; i++)
            fprintf(f, "%s\n", historique[i]);
        fclose(f);
    }
    for (int i = 0; i < nb_hist; i++)
        free(historique[i]);
    nb_hist = 0;
}

/* ------------------------------------------------------------------ */
/*  Signaux                                                            */
/* ------------------------------------------------------------------ */

/*
 * Le shell lui-même ne doit pas mourir sur Ctrl+C ni s'arrêter sur Ctrl+Z :
 * ces signaux sont destinés à la commande au premier plan. On les ignore
 * donc dans le shell ; chaque fils les remet à SIG_DFL avant execvp().
 * SIGTTOU est ignoré pour pouvoir appeler tcsetpgrp() (donner le terminal
 * à une tâche puis le reprendre).
 */
static void installer_signaux(void)
{
    installer_sigchld();                 /* récupération des zombies (jobs.c) */

    if (shell_interactif) {
        signal(SIGINT,  SIG_IGN);
        signal(SIGQUIT, SIG_IGN);
        signal(SIGTSTP, SIG_IGN);
        signal(SIGTTIN, SIG_IGN);
        signal(SIGTTOU, SIG_IGN);
    }
}

/* En interactif, le shell se met dans son propre groupe de processus et
 * prend le contrôle du terminal. */
static void initialiser_terminal(void)
{
    shell_pgid = getpid();
    if (!shell_interactif) return;
    setpgid(shell_pgid, shell_pgid);
    tcsetpgrp(STDIN_FILENO, shell_pgid);
    sauver_terminal();
}

/* ------------------------------------------------------------------ */
/*  Boucle principale                                                  */
/* ------------------------------------------------------------------ */

static void boucle_principale(void)
{
    char ligne[MAX_LIGNE];

    while (1) {
        jobs_notifier();                 /* "[1] Terminé sleep 10" */

        const char *prompt = shell_interactif ? "ocsh> " : "";
        if (lire_ligne(prompt, ligne, sizeof(ligne)) < 0) {
            if (shell_interactif) printf("Au revoir !\n");
            break;                       /* Ctrl+D ou fin du fichier */
        }

        char *l = trim(ligne);
        if (*l == '\0') continue;

        if (shell_interactif) ajouter_hist(l);
        executer_ligne(l);
    }
}

int main(int argc, char *argv[])
{
    /* Interactif seulement si on lit un terminal et sans script */
    shell_interactif = (argc < 2) && isatty(STDIN_FILENO);

    initialiser_terminal();
    installer_signaux();

    /* ~/.ocshrc : commandes exécutées au démarrage (alias, export...) */
    const char *home = getenv("HOME");
    if (home && shell_interactif) {
        char rc[1024];
        snprintf(rc, sizeof(rc), "%s/.ocshrc", home);
        if (access(rc, R_OK) == 0)
            executer_fichier(rc);
    }

    /* Mode script : ./ocsh script.ocsh */
    if (argc >= 2)
        return executer_fichier(argv[1]);

    if (shell_interactif) {
        charger_historique();
        atexit(sauver_historique);
        printf("Bienvenue dans ocsh - Mini-shell en C\n");
        printf("Tapez 'info' pour l'aide, 'quit' pour quitter.\n");
    }

    boucle_principale();
    return dernier_code;
}
