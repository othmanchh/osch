#!/bin/sh
# tests.sh - Tests automatiques d'ocsh (lancer avec : make test)
# Chaque test envoie des commandes à ocsh et compare la sortie attendue.

OCSH="$(pwd)/ocsh"
TMP=$(mktemp -d)
cd "$TMP" || exit 1
ok=0; ko=0

verifier() {   # verifier "nom" "commandes" "sortie attendue"
    obtenu=$(printf '%s\n' "$2" | "$OCSH" 2>&1)
    if [ "$obtenu" = "$3" ]; then
        ok=$((ok + 1)); echo "  OK   $1"
    else
        ko=$((ko + 1)); echo "  ECHEC $1"
        echo "       attendu : $(printf '%s' "$3" | tr '\n' '|')"
        echo "       obtenu  : $(printf '%s' "$obtenu" | tr '\n' '|')"
    fi
}

echo "Tests ocsh"
verifier "say"                  'say hello world'                    'hello world'
verifier "osinfo"               'osinfo'                             "Systèmes d'Exploitation -- UIR/ESIN"
verifier "go + path"            "go /
path"                                                                 '/'
verifier "redirection >"        'say hello > f.txt
show f.txt'                                                           'hello'
verifier "redirection >>"       'say a > g.txt
say b >> g.txt
show g.txt'                                                           'a
b'
verifier "redirection <"        'say xyz > h.txt
cat < h.txt'                                                          'xyz'
verifier "pipe ->"              'say hello > f.txt
show f.txt -> wc -l -> tr -d " "'                                     '1'
verifier "alias newfile/list"   'newfile zz.txt
list zz.txt'                                                          'zz.txt'
verifier "\$? succès/échec"     'true
say $?
false
say $?'                                                               '0
1'
verifier "\$? builtin go"       'go /inexistant
say $?'                                                               'go: No such file or directory
1'
verifier "commande inconnue"    'blabla
say $?'                                                               'ocsh: commande introuvable: blabla
127'
verifier "export \$VAR \${VAR}" 'export X=42
say $X ${X}'                                                          '42 42'
verifier "apostrophes"          "say '\$HOME'"                        '$HOME'
verifier "guillemets + ->"      'say "a -> b"'                        'a -> b'
verifier "\$(...) avec alias"   'newdir vide
go vide
newfile a1
say n=$(list -> wc -l -> tr -d " ")'                                  'n=1'
verifier "backticks"            'say `echo hi`'                       'hi'
verifier "builtin dans un pipe" 'osinfo -> wc -l -> tr -d " "'      '1'

# Le texte issu d'une expansion n'est jamais relu comme -> ou > (comme bash)
verifier "-> dans \$(...)"      'say $(say "a -> b")'                'a -> b'
verifier "-> dans backticks"    'say `say "p -> q"`'                 'p -> q'
verifier "-> dans une variable" 'export P="1 -> 2"
say $P'                                                               '1 -> 2'
verifier "pas de fichier créé"  'newdir propre
go propre
say $(say "x > y")
list -> wc -l -> tr -d " "'                                           'x > y
0'

# Redirection de stderr (descripteur 2)
verifier "redirection 2>"       'list /inexistant 2> e.txt
show e.txt -> wc -l -> tr -d " "'                                     '1'
verifier "redirection 2>>"      'list /inexistant 2> e.txt
list /inexistant 2>> e.txt
show e.txt -> wc -l -> tr -d " "'                                     '2'
verifier "redirection 2>&1"     'list /inexistant > t.txt 2>&1
show t.txt -> wc -l -> tr -d " "'                                     '1'
verifier "builtin + 2>"         'go /inexistant 2> g.txt
say ok'                                                               'ok'

# Arrière-plan : "[1] PID" doit afficher le même PID que $!
obtenu=$(printf 'sleep 0 &\nsay pid=$!\n' | "$OCSH")
pid1=$(echo "$obtenu" | sed -n 's/^\[1\] \([0-9]*\)$/\1/p')
if [ -n "$pid1" ] && echo "$obtenu" | grep -q "^pid=$pid1\$"; then
    ok=$((ok+1)); echo "  OK   arrière-plan & et \$!"
else
    ko=$((ko+1)); echo "  ECHEC arrière-plan: $obtenu"
fi

# Mode script
echo 'for i in a b; do
  say $i
done
if [ -f nope ]; then
  say oui
else
  say non
fi' > s.ocsh
obtenu=$("$OCSH" s.ocsh)
if [ "$obtenu" = "a
b
non" ]; then ok=$((ok+1)); echo "  OK   script for/if/else"; else ko=$((ko+1)); echo "  ECHEC script: $obtenu"; fi

cd / && rm -rf "$TMP"
echo "Résultat : $ok OK, $ko échec(s)"
[ "$ko" -eq 0 ]
