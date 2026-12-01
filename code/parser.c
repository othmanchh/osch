/*
 * parser.c - Analyse de la ligne de commande
 *
 * Une ligne passe par trois étapes avant d'être exécutée :
 *   1. decoupe_pipeline()  : découpage en segments séparés par  ->
 *   2. expanser_ligne()    : $VAR, ${VAR}, $?, $!, $$, $(...) et `...`
 *                            (sur chaque segment)
 *   3. decoupe_args()      : découpage d'un segment en arguments (argv)
 * On découpe sur -> AVANT d'expanser : un "->" qui sort d'un $(...)
 * est donc du texte, pas un pipe (comme "|" dans bash).
 *
 * Les guillemets sont respectés partout :
 *   '...'  : texte littéral, aucune expansion
 *   "..."  : les espaces sont gardés, mais $VAR est remplacé
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <unistd.h>
#include <sys/wait.h>
#include "ocsh.h"

/* Jetons de redirection (voir ocsh.h) */
const char REDIR_SORTIE[] = ">";
const char REDIR_AJOUT[]  = ">>";
const char REDIR_ENTREE[] = "<";
const char REDIR_ERREUR[]    = "2>";
const char REDIR_ERR_AJOUT[] = "2>>";
const char REDIR_ERR_OUT[]   = "2>&1";

/* L'argument est-il un jeton de redirection (et non du texte) ? */
int est_redirection(const char *arg)
{
    return arg == REDIR_SORTIE || arg == REDIR_AJOUT || arg == REDIR_ENTREE ||
           arg == REDIR_ERREUR || arg == REDIR_ERR_AJOUT || arg == REDIR_ERR_OUT;
}

/* Supprime les espaces en début et en fin de chaîne (modifie s) */
char *trim(char *s)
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

/*
 * Ajoute à dst un caractère PRODUIT PAR UNE EXPANSION. Les caractères
 * spéciaux (> < " ') sont précédés du marqueur LITTERAL : comme dans bash,
 * le résultat d'une expansion n'est jamais relu comme une redirection ou
 * un guillemet.
 */
static void ajouter_car_expanse(char *dst, int *j, int dst_size, char c)
{
    if (c == '>' || c == '<' || c == '"' || c == '\'') {
        if (*j < dst_size - 2) {
            dst[(*j)++] = LITTERAL;
            dst[(*j)++] = c;
        }
    } else if (*j < dst_size - 1) {
        dst[(*j)++] = c;
    }
}

/* Ajoute la valeur d'une variable s à dst (position *j) */
static void ajouter(char *dst, int *j, int dst_size, const char *s)
{
    while (*s != '\0')
        ajouter_car_expanse(dst, j, dst_size, *s++);
}

/*
 * Substitution de commande : exécute cmd dans un processus fils et
 * récupère sa sortie standard grâce à un pipe.
 *
 *   parent                         fils
 *   ------                         ----
 *   pipe(tube)
 *   fork()  ---------------------> dup2(tube[1], 1)   (stdout -> pipe)
 *   read(tube[0]) <--------------- executer_ligne(cmd)
 *   waitpid()                      exit(code)
 *
 * Le fils exécute la commande avec ocsh lui-même : les alias (list, show...)
 * et les pipes -> fonctionnent donc aussi à l'intérieur de $(...).
 */
static void capturer_sortie(const char *cmd, char *dst, int *j, int dst_size)
{
    int tube[2];
    if (pipe(tube) < 0) {
        perror("pipe");
        return;
    }

    fflush(stdout);                  /* évite que le fils recopie le tampon */
    pid_t pid = fork();
    if (pid < 0) {
        perror("fork");
        close(tube[0]);
        close(tube[1]);
        return;
    }

    if (pid == 0) {
        /* --- Fils : sa sortie standard devient l'entrée du pipe --- */
        close(tube[0]);
        dup2(tube[1], STDOUT_FILENO);
        close(tube[1]);
        shell_interactif = 0;        /* pas de contrôle du terminal ici */
        executer_ligne(cmd);
        fflush(stdout);
        exit(dernier_code);
    }

    /* --- Parent : lit tout ce que le fils écrit --- */
    close(tube[1]);
    char buf[256];
    ssize_t lus;
    int debut = *j;
    while ((lus = read(tube[0], buf, sizeof(buf))) > 0) {
        for (ssize_t k = 0; k < lus; k++)
            /* comme bash : les retours à la ligne deviennent des espaces */
            ajouter_car_expanse(dst, j, dst_size, (buf[k] == '\n') ? ' ' : buf[k]);
    }
    close(tube[0]);

    int status;
    waitpid(pid, &status, 0);
    if (WIFEXITED(status))
        dernier_code = WEXITSTATUS(status);

    /* supprime les espaces de fin (venant des '\n' finaux) */
    while (*j > debut && dst[*j - 1] == ' ')
        (*j)--;
}

/*
 * Remplace dans src : $VAR, ${VAR}, $? (dernier code), $! (dernier PID en
 * arrière-plan), $$ (PID du shell), $(cmd) et `cmd`.
 * Les guillemets de src sont recopiés tels quels : decoupe_args() les retirera.
 * Dans le texte PRODUIT par une expansion, > < " et ' sont marqués LITTERAL
 * pour ne pas être relus comme des opérateurs (voir ajouter_car_expanse).
 */
void expanser_ligne(const char *src, char *dst, int dst_size)
{
    int i = 0, j = 0;
    char guillemet = 0;          /* 0, '\'' ou '"' : où en est-on ? */
    char tmp[MAX_LIGNE];

    while (src[i] != '\0' && j < dst_size - 1) {
        char c = src[i];

        /* --- Entre apostrophes : aucune expansion --- */
        if (guillemet == '\'') {
            if (c == '\'') guillemet = 0;
            dst[j++] = src[i++];
            continue;
        }
        if (c == '\'' && guillemet == 0) { guillemet = '\''; dst[j++] = src[i++]; continue; }
        if (c == '"') { guillemet = guillemet ? 0 : '"'; dst[j++] = src[i++]; continue; }

        /* --- $(commande) : on cherche la parenthèse fermante --- */
        if (c == '$' && src[i + 1] == '(') {
            i += 2;
            int k = 0, profondeur = 1;
            while (src[i] != '\0') {
                if (src[i] == '(') profondeur++;
                if (src[i] == ')' && --profondeur == 0) break;
                if (k < MAX_LIGNE - 1) tmp[k++] = src[i];
                i++;
            }
            if (src[i] == ')') i++;
            tmp[k] = '\0';
            capturer_sortie(tmp, dst, &j, dst_size);
            continue;
        }

        /* --- `commande` (backticks) --- */
        if (c == '`') {
            i++;
            int k = 0;
            while (src[i] != '\0' && src[i] != '`') {
                if (k < MAX_LIGNE - 1) tmp[k++] = src[i];
                i++;
            }
            if (src[i] == '`') i++;
            tmp[k] = '\0';
            capturer_sortie(tmp, dst, &j, dst_size);
            continue;
        }

        /* --- Caractère normal --- */
        if (c != '$') {
            dst[j++] = src[i++];
            continue;
        }

        /* --- Variables : on est sur un '$' --- */
        i++;
        char nombre[32];
        if (src[i] == '?') {                       /* $? */
            snprintf(nombre, sizeof(nombre), "%d", dernier_code);
            ajouter(dst, &j, dst_size, nombre);
            i++;
        } else if (src[i] == '!') {                /* $! */
            snprintf(nombre, sizeof(nombre), "%d", (int)dernier_bg_pid);
            ajouter(dst, &j, dst_size, nombre);
            i++;
        } else if (src[i] == '$') {                /* $$ */
            snprintf(nombre, sizeof(nombre), "%d", (int)getpid());
            ajouter(dst, &j, dst_size, nombre);
            i++;
        } else {                                   /* $NOM ou ${NOM} */
            char nom[64];
            int k = 0;
            int accolade = (src[i] == '{');
            if (accolade) i++;
            while ((isalnum((unsigned char)src[i]) || src[i] == '_') && k < 63)
                nom[k++] = src[i++];
            nom[k] = '\0';
            if (accolade && src[i] == '}') i++;

            if (k == 0 && !accolade) {
                dst[j++] = '$';                    /* '$' seul : on le garde */
            } else {
                char *val = getenv(nom);           /* variable inconnue = "" */
                if (val) ajouter(dst, &j, dst_size, val);
            }
        }
    }
    dst[j] = '\0';
}

/*
 * Découpe une commande en arguments, à la manière de argv.
 *   - les mots sont séparés par des espaces ou tabulations
 *   - "..." et '...' regroupent plusieurs mots et les guillemets sont retirés
 *   - >, >> et < (hors guillemets) deviennent des jetons séparés, même
 *     collés au mot :  say hi>f.txt  ==  say hi > f.txt
 *   - 2>, 2>> et 2>&1 (en début de mot) redirigent stderr
 *   - LITTERAL + c (posé par l'expansion) donne le caractère c tel quel
 * Les mots sont recopiés dans 'stock' (taille >= 2 * strlen(ligne) + 2).
 * Retourne le nombre d'arguments ; args[n] vaut NULL (exigé par execvp).
 */
int decoupe_args(const char *ligne, char *stock, char *args[], int max_args)
{
    int n = 0;
    const char *r = ligne;   /* position de lecture  */
    char *w = stock;         /* position d'écriture  */

    while (n < max_args - 1) {
        while (*r == ' ' || *r == '\t') r++;
        if (*r == '\0') break;

        /* Redirections de stderr (descripteur 2) : seulement en début de
           mot, pour que "say a2>f" reste "a2" suivi de ">" */
        if (r[0] == '2' && r[1] == '>') {
            if (r[2] == '&' && r[3] == '1') { args[n++] = (char *)REDIR_ERR_OUT;   r += 4; continue; }
            if (r[2] == '>')                { args[n++] = (char *)REDIR_ERR_AJOUT; r += 3; continue; }
            args[n++] = (char *)REDIR_ERREUR; r += 2; continue;
        }

        /* Opérateurs de redirection */
        if (r[0] == '>' && r[1] == '>') { args[n++] = (char *)REDIR_AJOUT;  r += 2; continue; }
        if (r[0] == '>')                { args[n++] = (char *)REDIR_SORTIE; r++;    continue; }
        if (r[0] == '<')                { args[n++] = (char *)REDIR_ENTREE; r++;    continue; }

        /* Un mot (qui peut contenir des parties entre guillemets) */
        args[n++] = w;
        char guillemet = 0;
        while (*r != '\0') {
            if (*r == LITTERAL && r[1] != '\0') {      /* texte venant d'une expansion */
                *w++ = r[1];
                r += 2;
            } else if (guillemet) {
                if (*r == guillemet) guillemet = 0;   /* fin du texte quoté */
                else *w++ = *r;
                r++;
            } else if (*r == '"' || *r == '\'') {
                guillemet = *r++;                      /* début du texte quoté */
            } else if (*r == ' ' || *r == '\t' || *r == '>' || *r == '<') {
                break;                                 /* fin du mot */
            } else {
                *w++ = *r++;
            }
        }
        *w++ = '\0';
    }
    args[n] = NULL;
    return n;
}

/*
 * Découpe une ligne en segments séparés par l'opérateur de pipe "->".
 * Un "->" entre guillemets, dans $(...) ou dans `...` n'est pas un pipe
 * du niveau courant : il appartient à la sous-commande. Modifie 'ligne'.
 *
 * Ce découpage se fait AVANT l'expansion : ainsi un "->" produit par la
 * sortie de $(...) reste du simple texte et ne crée pas de pipe.
 */
int decoupe_pipeline(char *ligne, char *segments[], int max_seg)
{
    int n = 0;
    char *p = ligne;
    char *debut = ligne;
    char guillemet = 0;
    int  parentheses = 0;    /* profondeur dans $( ... ) */
    int  backtick = 0;       /* dans ` ... ` ?           */

    /* Mêmes règles que expanser_ligne() : dans $(...) on ne fait que
       compter les parenthèses, dans `...` on cherche le ` fermant. */
    while (*p != '\0' && n < max_seg - 1) {
        if (parentheses > 0) {
            if (*p == '(') parentheses++;
            if (*p == ')') parentheses--;
            p++;
        } else if (backtick) {
            if (*p == '`') backtick = 0;
            p++;
        } else if (guillemet == '\'') {          /* '...' : tout est littéral */
            if (*p == '\'') guillemet = 0;
            p++;
        } else if (p[0] == '$' && p[1] == '(') { /* aussi dans "..." */
            parentheses = 1;
            p += 2;
        } else if (*p == '`') {
            backtick = 1;
            p++;
        } else if (guillemet == '"') {
            if (*p == '"') guillemet = 0;
            p++;
        } else if (*p == '"' || *p == '\'') {
            guillemet = *p++;
        } else if (p[0] == '-' && p[1] == '>') {
            *p = '\0';                        /* coupe la chaîne ici */
            segments[n++] = trim(debut);
            p += 2;
            debut = p;
        } else {
            p++;
        }
    }
    segments[n++] = trim(debut);
    return n;
}
