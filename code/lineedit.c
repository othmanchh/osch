/*
 * lineedit.c - Lecture d'une ligne avec édition, historique et complétion
 *
 * Par défaut le terminal est en mode "canonique" : le noyau garde la ligne
 * jusqu'à Entrée et le programme ne voit pas les touches Tab ou flèches.
 * Pour gérer la complétion, on passe le terminal en mode "brut" avec
 * tcsetattr() (on désactive ICANON et ECHO) : on reçoit alors chaque touche
 * une par une et c'est nous qui affichons les caractères.
 *
 * Touches gérées :
 *   Tab              complétion (commande ou nom de fichier)
 *   Haut / Bas       naviguer dans l'historique
 *   Gauche / Droite  déplacer le curseur
 *   Retour arrière   effacer      Ctrl+A / Ctrl+E  début / fin de ligne
 *   Ctrl+U           effacer la ligne   Ctrl+L  effacer l'écran
 *   Ctrl+C           abandonner la ligne   Ctrl+D  quitter (ligne vide)
 *
 * Si l'entrée n'est pas un terminal (pipe, fichier), on utilise fgets().
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <termios.h>
#include <dirent.h>
#include <sys/stat.h>
#include "ocsh.h"

#define MAX_CANDIDATS 512

static struct termios terminal_origine;   /* réglages normaux du terminal */
static int terminal_sauve = 0;

/* Mémorise les réglages du terminal au démarrage du shell */
void sauver_terminal(void)
{
    if (tcgetattr(STDIN_FILENO, &terminal_origine) == 0)
        terminal_sauve = 1;
}

static void mode_brut(void)
{
    struct termios brut = terminal_origine;
    brut.c_lflag &= ~(ICANON | ECHO | ISIG);  /* touche par touche, sans écho,
                                                  Ctrl+C lu comme un caractère */
    brut.c_iflag &= ~(IXON | ICRNL);          /* Ctrl+S/Q et \r gérés par nous */
    brut.c_cc[VMIN]  = 1;                     /* read() rend au moins 1 octet */
    brut.c_cc[VTIME] = 0;
    tcsetattr(STDIN_FILENO, TCSADRAIN, &brut);
}

static void mode_normal(void)
{
    tcsetattr(STDIN_FILENO, TCSADRAIN, &terminal_origine);
}

static void ecrire(const char *s)
{
    if (write(STDOUT_FILENO, s, strlen(s)) < 0) { /* rien à faire */ }
}

/* Réaffiche le prompt et la ligne, puis place le curseur à 'pos' */
static void rafraichir(const char *prompt, const char *buf, int len, int pos)
{
    char seq[32];
    ecrire("\r");
    ecrire(prompt);
    if (write(STDOUT_FILENO, buf, len) < 0) { /* rien */ }
    ecrire("\x1b[K");                         /* efface la fin de la ligne */
    if (len - pos > 0) {
        snprintf(seq, sizeof(seq), "\x1b[%dD", len - pos);   /* recule */
        ecrire(seq);
    }
}

/* ------------------------------------------------------------------ */
/*  Complétion                                                         */
/* ------------------------------------------------------------------ */

static char *candidats[MAX_CANDIDATS];
static int   nb_candidats;

static void ajouter_candidat(const char *s)
{
    if (nb_candidats >= MAX_CANDIDATS) return;
    for (int i = 0; i < nb_candidats; i++)      /* pas de doublons */
        if (strcmp(candidats[i], s) == 0) return;
    candidats[nb_candidats++] = strdup(s);
}

static void vider_candidats(void)
{
    for (int i = 0; i < nb_candidats; i++)
        free(candidats[i]);
    nb_candidats = 0;
}

/* Complète un nom de commande : builtins, alias puis exécutables du PATH */
static void chercher_commandes(const char *prefixe)
{
    static const char *internes[] = {
        "go", "quit", "path", "say", "info", "past", "osinfo", "export",
        "jobs", "fg", "bg", "list", "show", "copy", "move", "del",
        "newdir", "newfile", NULL
    };
    size_t lp = strlen(prefixe);

    for (int i = 0; internes[i]; i++)
        if (strncmp(internes[i], prefixe, lp) == 0)
            ajouter_candidat(internes[i]);

    char *path = getenv("PATH");
    if (!path || lp == 0) return;    /* Tab sur rien : seulement les internes */
    char copie[4096];
    snprintf(copie, sizeof(copie), "%s", path);

    for (char *dir = strtok(copie, ":"); dir; dir = strtok(NULL, ":")) {
        DIR *d = opendir(dir);
        if (!d) continue;
        struct dirent *e;
        while ((e = readdir(d)) != NULL) {
            if (strncmp(e->d_name, prefixe, lp) != 0) continue;
            char complet[1024];
            snprintf(complet, sizeof(complet), "%s/%s", dir, e->d_name);
            if (access(complet, X_OK) == 0)
                ajouter_candidat(e->d_name);
        }
        closedir(d);
    }
}

/* Complète un chemin de fichier : "code/ma" -> dossier "code", préfixe "ma" */
static void chercher_fichiers(const char *mot)
{
    char dossier[1024] = ".";
    const char *prefixe = mot;
    const char *slash = strrchr(mot, '/');

    if (slash) {
        size_t l = slash - mot + 1;               /* garde le '/' */
        if (l >= sizeof(dossier)) return;
        memcpy(dossier, mot, l);
        dossier[l] = '\0';
        prefixe = slash + 1;
    }

    DIR *d = opendir(dossier);
    if (!d) return;
    size_t lp = strlen(prefixe);
    struct dirent *e;
    while ((e = readdir(d)) != NULL) {
        if (strcmp(e->d_name, ".") == 0 || strcmp(e->d_name, "..") == 0) continue;
        if (e->d_name[0] == '.' && prefixe[0] != '.') continue;   /* cachés */
        if (strncmp(e->d_name, prefixe, lp) != 0) continue;

        /* les dossiers reçoivent un '/' final */
        char complet[2048], nom[1024];
        snprintf(complet, sizeof(complet), "%s/%s", dossier, e->d_name);
        struct stat st;
        int est_dossier = (stat(complet, &st) == 0 && S_ISDIR(st.st_mode));
        snprintf(nom, sizeof(nom), "%s%s", e->d_name, est_dossier ? "/" : "");
        ajouter_candidat(nom);
    }
    closedir(d);
}

/*
 * Touche Tab : complète le mot sous le curseur.
 *   - 1 candidat       -> on l'insère entièrement
 *   - plusieurs        -> on insère leur préfixe commun, sinon on les affiche
 */
static void completer(const char *prompt, char *buf, int *len, int *pos, int taille)
{
    /* Début du mot courant */
    int debut = *pos;
    while (debut > 0 && buf[debut - 1] != ' ' && buf[debut - 1] != '>' &&
           buf[debut - 1] != '<')
        debut--;

    char mot[1024];
    int lm = *pos - debut;
    if (lm >= (int)sizeof(mot)) return;
    memcpy(mot, buf + debut, lm);
    mot[lm] = '\0';

    /* Premier mot (ou juste après "->") = nom de commande */
    int k = debut - 1;
    while (k >= 0 && buf[k] == ' ') k--;
    int est_commande = (k < 0) || (k >= 1 && buf[k] == '>' && buf[k - 1] == '-');

    vider_candidats();
    if (est_commande && strchr(mot, '/') == NULL)
        chercher_commandes(mot);
    else
        chercher_fichiers(mot);

    if (nb_candidats == 0) {
        ecrire("\a");                             /* bip */
        return;
    }

    /* Partie du nom déjà tapée (après le dernier '/') */
    const char *slash = strrchr(mot, '/');
    int deja = slash ? (int)strlen(slash + 1) : lm;

    /* Préfixe commun à tous les candidats */
    int commun = strlen(candidats[0]);
    for (int i = 1; i < nb_candidats; i++) {
        int c = 0;
        while (c < commun && candidats[i][c] == candidats[0][c]) c++;
        commun = c;
    }

    char ajout[1024];
    int la = commun - deja;
    if (la < 0) la = 0;
    memcpy(ajout, candidats[0] + deja, la);
    ajout[la] = '\0';
    /* Un seul candidat qui n'est pas un dossier : on ajoute un espace */
    if (nb_candidats == 1 && candidats[0][strlen(candidats[0]) - 1] != '/')
        strcat(ajout, " ");
    la = strlen(ajout);

    if (la > 0 && *len + la < taille - 1) {
        memmove(buf + *pos + la, buf + *pos, *len - *pos);   /* insertion */
        memcpy(buf + *pos, ajout, la);
        *len += la;
        *pos += la;
    } else if (nb_candidats > 1) {
        /* Rien à ajouter : on montre les possibilités */
        ecrire("\r\n");
        for (int i = 0; i < nb_candidats; i++) {
            ecrire(candidats[i]);
            ecrire((i % 6 == 5 || i == nb_candidats - 1) ? "\r\n" : "  ");
        }
    }
    vider_candidats();
    rafraichir(prompt, buf, *len, *pos);
}

/* ------------------------------------------------------------------ */
/*  Lecture d'une ligne                                                */
/* ------------------------------------------------------------------ */

/* Remplace le contenu de la ligne par s (navigation dans l'historique) */
static void charger(char *buf, int *len, int *pos, int taille, const char *s)
{
    snprintf(buf, taille, "%s", s);
    *len = *pos = strlen(buf);
}

/*
 * Lit une ligne. Retourne sa longueur, ou -1 en fin d'entrée (Ctrl+D).
 */
int lire_ligne(const char *prompt, char *buf, int taille)
{
    /* --- Entrée non interactive : simple fgets --- */
    if (!shell_interactif || !terminal_sauve) {
        if (fgets(buf, taille, stdin) == NULL)
            return -1;
        buf[strcspn(buf, "\n")] = '\0';
        return strlen(buf);
    }

    /* --- Terminal : mode brut --- */
    int len = 0, pos = 0;
    int idx_hist = nb_hist;              /* nb_hist = "nouvelle ligne" */
    char brouillon[MAX_LIGNE] = "";      /* ligne en cours avant Haut */
    buf[0] = '\0';

    mode_brut();
    ecrire(prompt);

    while (1) {
        char c;
        if (read(STDIN_FILENO, &c, 1) <= 0) {
            len = -1;
            break;
        }

        if (c == '\r' || c == '\n') {                /* Entrée */
            ecrire("\r\n");
            break;
        } else if (c == 4) {                          /* Ctrl+D */
            if (len == 0) { ecrire("\r\n"); len = -1; break; }
            if (pos < len) {
                memmove(buf + pos, buf + pos + 1, len - pos - 1);
                len--;
            }
        } else if (c == 3) {                          /* Ctrl+C */
            ecrire("^C\r\n");
            len = pos = 0;
            ecrire(prompt);
            idx_hist = nb_hist;
            buf[0] = '\0';
            continue;
        } else if (c == 127 || c == 8) {              /* Retour arrière */
            if (pos > 0) {
                memmove(buf + pos - 1, buf + pos, len - pos);
                pos--;
                len--;
            }
        } else if (c == '\t') {                       /* Tab */
            buf[len] = '\0';
            completer(prompt, buf, &len, &pos, taille);
            continue;
        } else if (c == 1) {                          /* Ctrl+A */
            pos = 0;
        } else if (c == 5) {                          /* Ctrl+E */
            pos = len;
        } else if (c == 21) {                         /* Ctrl+U */
            len = pos = 0;
        } else if (c == 12) {                         /* Ctrl+L */
            ecrire("\x1b[H\x1b[2J");
        } else if (c == 27) {                         /* séquence Échap */
            char seq[3];
            if (read(STDIN_FILENO, &seq[0], 1) <= 0) continue;
            if (read(STDIN_FILENO, &seq[1], 1) <= 0) continue;
            if (seq[0] != '[' && seq[0] != 'O') continue;

            if (seq[1] == 'A' || seq[1] == 'B') {     /* Haut / Bas */
                buf[len] = '\0';
                if (idx_hist == nb_hist)
                    snprintf(brouillon, sizeof(brouillon), "%s", buf);
                if (seq[1] == 'A' && idx_hist > 0) idx_hist--;
                else if (seq[1] == 'B' && idx_hist < nb_hist) idx_hist++;
                else continue;
                charger(buf, &len, &pos, taille,
                        idx_hist == nb_hist ? brouillon : historique[idx_hist]);
            } else if (seq[1] == 'C') {               /* Droite */
                if (pos < len) pos++;
            } else if (seq[1] == 'D') {               /* Gauche */
                if (pos > 0) pos--;
            } else if (seq[1] == 'H') {
                pos = 0;
            } else if (seq[1] == 'F') {
                pos = len;
            } else if (seq[1] == '3') {               /* Suppr : Échap [ 3 ~ */
                if (read(STDIN_FILENO, &seq[2], 1) > 0 && seq[2] == '~' && pos < len) {
                    memmove(buf + pos, buf + pos + 1, len - pos - 1);
                    len--;
                }
            }
        } else if ((unsigned char)c >= 32 && len < taille - 1) {   /* caractère */
            memmove(buf + pos + 1, buf + pos, len - pos);
            buf[pos++] = c;
            len++;
        }
        rafraichir(prompt, buf, len, pos);
    }

    mode_normal();
    if (len >= 0) buf[len] = '\0';
    return len;
}
