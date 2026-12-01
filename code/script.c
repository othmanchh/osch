/*
 * script.c - Mode script : ./ocsh script.ocsh
 *
 * Structures reconnues (imbriquables) :
 *
 *   if CONDITION; then          for VAR in a b c; do        while CONDITION; do
 *       ...                         ...                         ...
 *   else                        done                        done
 *       ...
 *   fi
 *
 * Une CONDITION est une commande ordinaire : elle est "vraie" si son code
 * de retour vaut 0 (comme en bash). Exemple : if [ -f f.txt ]; then
 * "then" et "do" peuvent être sur la même ligne (après ';') ou sur la
 * ligne suivante.
 *
 * Principe : on lit tout le fichier dans un tableau de lignes, puis
 * executer_bloc() parcourt les lignes et s'appelle récursivement pour le
 * corps des if / for / while.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "ocsh.h"

#define MAX_LIGNES_SCRIPT 2048

static char *lignes[MAX_LIGNES_SCRIPT];
static int   nb_lignes;

/* La ligne commence-t-elle par le mot-clé 'mot' (suivi d'un espace ou fin) ? */
static int commence_par(const char *ligne, const char *mot)
{
    size_t l = strlen(mot);
    return strncmp(ligne, mot, l) == 0 && (ligne[l] == ' ' || ligne[l] == '\0');
}

static void ajouter_ligne(const char *s)
{
    if (nb_lignes < MAX_LIGNES_SCRIPT)
        lignes[nb_lignes++] = strdup(s);
}

/*
 * Ajoute une ligne du fichier au tableau. "if X; then" est séparé en deux
 * lignes "if X" et "then" (idem pour "; do") afin de simplifier l'analyse.
 */
static void ranger_ligne(char *l)
{
    l = trim(l);
    if (*l == '\0' || *l == '#') return;

    size_t len = strlen(l);
    const char *mots[] = { "then", "do", NULL };
    int entete = commence_par(l, "if") || commence_par(l, "for") ||
                 commence_par(l, "while");
    for (int i = 0; entete && mots[i]; i++) {
        size_t lm = strlen(mots[i]);
        if (len > lm && strcmp(l + len - lm, mots[i]) == 0 &&
            (l[len - lm - 1] == ';' || l[len - lm - 1] == ' ')) {
            char *fin = l + len - lm;
            *fin = '\0';
            char *tete = trim(l);
            size_t lt = strlen(tete);
            if (lt > 0 && tete[lt - 1] == ';') tete[lt - 1] = '\0';
            tete = trim(tete);
            if (*tete) ajouter_ligne(tete);
            ajouter_ligne(mots[i]);
            return;
        }
    }
    if (len > 0 && l[len - 1] == ';') l[len - 1] = '\0';   /* "fi;" -> "fi" */
    ajouter_ligne(trim(l));
}

/*
 * Cherche la fin ("fi" ou "done") du bloc qui commence à la ligne 'debut',
 * en comptant les blocs imbriqués. Si pos_else n'est pas NULL, y range la
 * position du "else" de même niveau (ou -1).
 */
static int trouver_fin(int debut, int fin, int *pos_else)
{
    int profondeur = 0;
    if (pos_else) *pos_else = -1;

    for (int i = debut; i < fin; i++) {
        const char *l = lignes[i];
        if (commence_par(l, "if") || commence_par(l, "for") || commence_par(l, "while"))
            profondeur++;
        else if (strcmp(l, "fi") == 0 || strcmp(l, "done") == 0) {
            if (--profondeur == 0) return i;
        } else if (strcmp(l, "else") == 0 && profondeur == 1 && pos_else)
            *pos_else = i;
    }
    return -1;
}

/* Exécute une condition et retourne 1 si elle est vraie ($? == 0) */
static int condition_vraie(const char *cond)
{
    executer_ligne(cond);
    return dernier_code == 0;
}

/* Exécute les lignes [debut, fin[ ; retourne -1 en cas d'erreur de syntaxe */
static int executer_bloc(int debut, int fin)
{
    int i = debut;
    while (i < fin) {
        const char *l = lignes[i];

        /* ---------- if ... then ... [else ...] fi ---------- */
        if (commence_par(l, "if")) {
            int pos_else;
            int f = trouver_fin(i, fin, &pos_else);
            if (f < 0) { fprintf(stderr, "ocsh: 'fi' manquant\n"); return -1; }
            int corps = i + 1;
            if (corps < f && strcmp(lignes[corps], "then") == 0) corps++;
            int fin_alors = (pos_else >= 0) ? pos_else : f;

            if (condition_vraie(l + 2)) {
                if (executer_bloc(corps, fin_alors) < 0) return -1;
            } else if (pos_else >= 0) {
                if (executer_bloc(pos_else + 1, f) < 0) return -1;
            } else {
                dernier_code = 0;
            }
            i = f + 1;
            continue;
        }

        /* ---------- while ... do ... done ---------- */
        if (commence_par(l, "while")) {
            int f = trouver_fin(i, fin, NULL);
            if (f < 0) { fprintf(stderr, "ocsh: 'done' manquant\n"); return -1; }
            int corps = i + 1;
            if (corps < f && strcmp(lignes[corps], "do") == 0) corps++;

            while (condition_vraie(l + 5))
                if (executer_bloc(corps, f) < 0) return -1;
            dernier_code = 0;
            i = f + 1;
            continue;
        }

        /* ---------- for VAR in v1 v2 ...; do ... done ---------- */
        if (commence_par(l, "for")) {
            int f = trouver_fin(i, fin, NULL);
            if (f < 0) { fprintf(stderr, "ocsh: 'done' manquant\n"); return -1; }
            int corps = i + 1;
            if (corps < f && strcmp(lignes[corps], "do") == 0) corps++;

            /* "for i in a b c" -> var = "i", valeurs = "a b c" */
            char tete[MAX_LIGNE];
            snprintf(tete, sizeof(tete), "%s", l + 3);
            char *p = trim(tete);
            char var[64];
            int k = 0;
            while (*p && *p != ' ' && k < 63) var[k++] = *p++;
            var[k] = '\0';
            p = trim(p);
            if (commence_par(p, "in")) p += 2;

            /* Les valeurs sont expansées une fois : for f in $(list) marche */
            char etendue[MAX_LIGNE];
            expanser_ligne(p, etendue, sizeof(etendue));
            char stock[2 * MAX_LIGNE + 2];
            char *valeurs[MAX_ARGS];
            int nv = decoupe_args(etendue, stock, valeurs, MAX_ARGS);

            for (int v = 0; v < nv; v++) {
                setenv(var, valeurs[v], 1);
                if (executer_bloc(corps, f) < 0) return -1;
            }
            i = f + 1;
            continue;
        }

        /* ---------- mots-clés orphelins ---------- */
        if (strcmp(l, "fi") == 0 || strcmp(l, "done") == 0 ||
            strcmp(l, "else") == 0 || strcmp(l, "then") == 0 || strcmp(l, "do") == 0) {
            fprintf(stderr, "ocsh: '%s' inattendu\n", l);
            return -1;
        }

        /* ---------- commande ordinaire ---------- */
        executer_ligne(l);
        i++;
    }
    return 0;
}

/*
 * Exécute un fichier de commandes (script ou ~/.ocshrc).
 * Retourne le code de la dernière commande.
 */
int executer_fichier(const char *chemin)
{
    FILE *f = fopen(chemin, "r");
    if (!f) {
        perror(chemin);
        return 127;
    }

    /* Sauvegarde : un script peut être lancé pendant qu'un autre tourne */
    char *anciennes[MAX_LIGNES_SCRIPT];
    int ancien_nb = nb_lignes;
    memcpy(anciennes, lignes, sizeof(char *) * ancien_nb);
    nb_lignes = 0;

    char ligne[MAX_LIGNE];
    int premiere = 1;
    while (fgets(ligne, sizeof(ligne), f)) {
        ligne[strcspn(ligne, "\n")] = '\0';
        if (premiere && strncmp(ligne, "#!", 2) == 0) { premiere = 0; continue; }
        premiere = 0;
        ranger_ligne(ligne);
    }
    fclose(f);

    if (executer_bloc(0, nb_lignes) < 0)
        dernier_code = 2;

    for (int i = 0; i < nb_lignes; i++)
        free(lignes[i]);
    nb_lignes = ancien_nb;
    memcpy(lignes, anciennes, sizeof(char *) * ancien_nb);
    return dernier_code;
}
