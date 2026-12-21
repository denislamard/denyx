// shelltest : les commandes du shell lui-même
#include "shelltest.h"

const struct test_case shell_cases[] = {
    // Les variables et les guillemets
    { "A=1; echo $A \"$A\" '$A' \\$A ${A}b", "1 1 $A $A 1b\n", 0 },
    { "A='a  b'; echo $A; echo \"$A\"", "a b\na  b\n", 0 },
    { "A=; echo x$A$NOTHING\"\"y $A z", "xy z\n", 0 },
    { "A=1; sh -c 'echo [$A]'; export A; sh -c 'echo [$A]'", "[]\n[1]\n", 0 },
    { "A=2 sh -c 'echo $A'; echo [$A]", "2\n[]\n", 0 },
    { "export A=1; A=2 true; echo $A; unset A; sh -c 'echo [$A]'", "1\n[]\n", 0 },
    { "false; echo $?; nosuchprogram 2> /dev/null; echo $?", "1\n127\n", 0 },
    { "echo a\\ b 'c \"d' \"e 'f\" g#h # i", "a b c \"d e 'f g#h\n", 0 },
    { "cd /bin; cd /tmp; cd -; cd; pwd", "/bin\n/home\n", 0 },
    { "echo 'a  b c' > l; read x y < l; echo \"$x,$y\"", "a,b c\n", 0 },
    // * et ?
    { "echo > b1; echo > b2; echo > .b3; echo b? *2 'b*' z* */", "b1 b2 b2 b* z* */\n", 0 },
    { "mkdir d; echo > d/x; echo > 'd/y z'; for f in d/*; do echo $f.; done", "d/x.\nd/y z.\n", 0 },
    { "A='*1'; echo $A \"$A\" /bin/shellt*", "b1 *1 /bin/shelltest\n", 0 },
    // Enchaîner
    { "true && echo a || echo b; false && echo c || echo d", "a\nd\n", 0 },
    { "! true || ! false && echo a", "a\n", 0 },
    { "echo a | cat | cat; false | true; echo $?; true | false", "a\n0\n", 1 },
    { "echo a > f; echo b >> f; cat < f; ls /no 2> f; cat f",
      "a\nb\nls: /no: no such file or directory\n", 0 },
    { "ls /no > f 2>&1; echo $?; wc < f", "1\n      1       7      35 \n", 0 },
    { "cat < /no || echo non", "sh: /no: no such file or directory\nnon\n", 0 },
    { "(sleep 1", "sh: (sleep: command not found (try help)\n", 127 },
    // if, while, for
    { "if false; then echo a; elif true; then echo b; else echo c; fi", "b\n", 0 },
    { "if false\nthen echo a\nelse\n\necho c\nfi", "c\n", 0 },
    { "if false; then echo a; fi; echo $?", "0\n", 0 },
    { "for i in 1 2 3 4; do if [ $i = 2 ]; then continue; fi; "
      "if [ $i = 4 ]; then break; fi; echo $i; done", "1\n3\n", 0 },
    { "for i in 1 2; do for j in a b; do if [ $j = b ]; then continue 2; fi; echo $i$j; done; done",
      "1a\n2a\n", 0 },
    { "for i in 1 2; do while true; do break 2; done; done; echo $i", "1\n", 0 },
    { "for i in a b; do echo $i; done | wc", "      2       2       4 \n", 0 },
    { "for i in a b; do echo $i; done > f; while read l; do echo -$l; done < f", "-a\n-b\n", 0 },
    { "i=x; until [ $i = xxx ]; do i=x$i; done; echo $i", "xxx\n", 0 },
    { "echo if then; for if in fi; do echo $if; done", "if then\nfi\n", 0 },
    // Les conditions
    { "[ 2 -lt 10 ] && [ ! 2 -gt 10 ] && [ a != b ] && [ -d /bin ] && [ ! -f /bin ] && echo a",
      "a\n", 0 },
    { "[ -z '' ] && [ -n a ] && [ ! = ! ] && test a && ! test '' && echo a", "a\n", 0 },
    // Les scripts
    { "echo 'echo $0 $# $1; shift; echo \"$@\"' > s; sh s a b 'c  d'; ./s; chmod +x s; ./s",
      "s 3 a\nb c  d\nsh: ./s: permission denied\n./s 0\n\n", 0 },
    { "echo 'for p; do echo -$p; done' > s; sh s 'a b' c", "-a b\n-c\n", 0 },
    { "echo 'A=source; exit 3' > s; sh s; echo $?$A; source s; echo no", "3\n", 3 },
    { "echo 'for p in \"$@\"; do echo -$p; done' > s; sh s 'a b' c; sh s", "-a b\n-c\n", 0 },
    { "break 2> /dev/null; echo a", "a\n", 0 },
    // Les alias, remplacés à partir de la ligne suivante, sans tourner en rond
    { "alias e='echo a' echo='echo b'\ne; echo c; unalias e echo\necho d", "b a\nb c\nd\n", 0 },
    { "alias two='echo 1; echo 2'\ntwo && two | cat", "1\n2\n1\n2\n", 0 },
    { "type cd ls if", "cd is a command of the shell itself\nls is /bin/ls\n"
                       "if is a word of the shell language\n", 0 },
    // En arrière-plan
    { "sh -c 'sleep 1; exit 4' & wait $!; echo $?", "4\n", 0 },
    { "sleep 1 && echo a & echo b; wait; echo c", "b\na\nc\n", 0 },
    // Les signaux
    { "trap 'echo got it' USR1 TERM; kill -USR1 $$; kill $$; trap - TERM; trap; echo end",
      "got it\ngot it\ntrap -- 'echo got it' USR1\nend\n", 0 },
    { "trap 'echo bye' EXIT; sh -c 'trap \"echo inside\" EXIT; exit 3'; echo $?; (exit 1) 2> /dev/null; exit 4",
      "inside\n3\nbye\n", 4 },
    { "trap '' TERM; sh -c 'kill $$; echo still here'; trap - TERM; sh -c 'kill $$; echo no'; echo $?",
      "still here\nsh: stopped by signal 15\n143\n", 0 },
    { "trap 'echo one' USR1; (sleep 0); sleep 5 & kill -USR1 $$; kill -10 $!; wait $!; echo $?; trap x KILL",
      "sh: (sleep: command not found (try help)\none\n138\ntrap: KILL: not possible with this signal\n", 1 },
    { "P=$$; trap 'echo now' ALRM; sh -c \"sleep 1; kill -ALRM $P\" & sleep 3 & wait; echo $?",
      "now\n142\n", 0 },
    { "timeout 1 sleep 5; echo $?; timeout 5 sh -c 'exit 3'; echo $?; timeout 1 nope; kill -l | head -n 2",
      "124\n3\ntimeout: nope: no such file or directory\n 1 HUP\n 2 INT\n", 0 },
    // Ce qui est mal écrit
    { "echo a; | b", "sh: cannot understand this line, near: | b\n", 2 },
    { "done", "sh: cannot understand this line, near: done\n", 2 },
    { "if true; fi", "sh: cannot understand this line, near: fi\n", 2 },
    { "echo 'a", "sh: the end of the command is missing\n", 2 },
    { "while true; do", "sh: the end of the command is missing\n", 2 },
    { "echo a >", "sh: cannot understand this line, near its end\n", 2 },
    { 0, 0, 0 },
};
