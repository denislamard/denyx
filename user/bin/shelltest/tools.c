// shelltest : les programmes de /bin
#include <denyx/version.h>
#include "shelltest.h"

const struct test_case tool_cases[] = {
    // Déplacer
    { "echo a > a; mv a b; cat b; find .", "a\n.\n./b\n", 0 },
    { "echo a > a; echo b > b; mv a b; cat b; mv b b; cat b; find .", "a\na\n.\n./b\n", 0 },
    { "mkdir d e; touch e/x; echo b > b; mv b d; mv d e; find . | sort; cat e/d/b",
      ".\n./e\n./e/d\n./e/d/b\n./e/x\nb\n", 0 },
    { "mkdir d d/e; mv d d/e/f; mv d d/f; find . | sort",
      "mv: d: not possible here\nmv: d: not possible here\n.\n./d\n./d/e\n", 0 },
    { "mkdir d d/e; touch d/e/x; mv d/e .; cd e; cd ..; pwd > /dev/null; rmdir d; find . | sort",
      ".\n./e\n./e/x\n", 0 },
    { "mkdir a b b/a b/a/x; mv a b 2>&1 | cut -d : -f 3; rmdir b/a/x; mv a b; find . | sort",
      " directory not empty\n.\n./b\n./b/a\n", 0 },
    { "mkdir a; touch b; mkdir c c/b; mv b c; touch c/a; mv a c; find . | sort",
      "mv: b: is a directory\nmv: a: not a directory\n.\n./a\n./b\n./c\n./c/a\n./c/b\n", 0 },
    { "touch a b c; mkdir d; mv a b c d; ls d | wc; mv x y; mv d/a d/b c",
      "      3       6     126 \nmv: x: no such file or directory\nmv: c: no such file or directory\n", 1 },
    { "mv /dev/null x; mv /dev y; echo $?", "mv: /dev/null: only files can go to another disk\n"
                                           "mv: /dev: in use\n1\n", 0 },
    { "echo one > a; mv a /run/shelltest.x; mv /run/shelltest.x b; cat b; find .; ls /run/sh*",
      "one\n.\n./b\nls: /run/sh*: no such file or directory\n", 1 },
    { "for i in 1 2 3 4 5 6 7 8 9; do for j in 1 2 3 4 5 6 7 8 9; do echo $i$j > $i$j; done; done; "
      "mkdir d; mv ?? d; cat d/* | sort -n | uniq | wc; mv d/99 d/a_much_longer_name; ls d | wc -l",
      "     81      81     243 \nwc: -l: no such file or directory\n", 1 },
    { "echo long > a; cat < a > b; (exit); sh -c 'sleep 1; cat' < a & sleep 0; mv b a; wait; cat a",
      "sh: (exit): command not found (try help)\nlong\nlong\n", 0 },
    // Trois à la fois déplacent les mêmes dossiers : aucun ne doit se perdre. Chacun a
    // un fichier, car un dossier vide peut être remplacé : c'est la règle sous Unix.
    { "mkdir a b c; touch a/1 b/2 c/3; L='for i in 1 2 3 4 5 6 7 8 9 10; do'; "
      "sh -c \"$L mv a b; mv b c; mv c/b .; mv b/a .; done\" 2> /dev/null & "
      "sh -c \"$L mv b a; mv c b; mv a/b .; mv b/c .; done\" 2> /dev/null & "
      "sh -c \"$L mv c a; mv a b; mv b/a .; mv a/c .; done\" 2> /dev/null & "
      "wait; find . -type f | grep -c .; find . -type d | grep -c .", "3\n4\n", 0 },
    // Les détails
    { "touch a; stat a | head -n 3; ls -l a | cut -c 1-27; mkdir d; ls -l | cut -c 1-10",
      "a\n  type      file\n  size      0 bytes, 0 on the disk\n-rw-r--r--   1 root     roo\n"
      "-rw-r--r--\ndrwxr-xr-x\n", 0 },
    { "touch a; find . -name '?'; find . -type d; find /etc -name '*.conf' -type f; find -x",
      ".\n./a\n.\n/etc/init.conf\nusage: find [PATH...] [-name PATTERN] [-type f or d]\n"
      "       (quote the pattern: find / -name '*.conf')\n", 2 },
    { "rmdir x; mkdir x; rmdir x; rmdir /etc; touch /proc/x; du /nope",
      "rmdir: x: no such file or directory\nrmdir: /etc: directory not empty\n"
      "touch: /proc/x: read-only\ndu: /nope: no such file or directory\n", 1 },
    { "df / | cut -c 1-6; df /proc > /dev/null", "DISK  \nusb0p2\ndf: /proc: not on a disk\n", 1 },
    // Le texte
    { "echo '1\n2\n3\n4' > a; head -n 2 a; tail -n 2 a; tail -n1 a; head -n 0 a; tail -n 0 a",
      "1\n2\n3\n4\n4\n", 0 },
    { "for i in 1 2 3 4 5 6 7 8 9 10 11 12; do echo $i; done > a; head < a | tail -n 1; cat a | tail | head -n 1",
      "10\n3\n", 0 },
    { "echo a > a; echo b > b; head a b; head -n x a", "==> a <==\na\n\n==> b <==\nb\n"
                                                    "usage: head [-n LINES] [FILE...]\n", 2 },
    { "echo 'b 10\na 9\nc -1\na 9\nd 1.5\ne 1.25' > a; sort a; echo; sort -u a; echo; sort -n -k 2 a; echo; sort -rnk2 a | head -n 2",
      "a 9\na 9\nb 10\nc -1\nd 1.5\ne 1.25\n\na 9\nb 10\nc -1\nd 1.5\ne 1.25\n\n"
      "c -1\ne 1.25\nd 1.5\na 9\na 9\nb 10\n\nb 10\na 9\n", 0 },
    { "echo '-5\n-10\n007\n7\n0\n-0\nx\n123456789012345678901234567890' | sort -n",
      "-10\n-5\n-0\n0\nx\n007\n7\n123456789012345678901234567890\n", 0 },
    { "echo 'a\na\nb\na' > a; uniq a; echo; uniq -c a; uniq -d a; uniq < /dev/null",
      "a\nb\na\n\n      2 a\n      1 b\n      1 a\na\n", 0 },
    { "echo 'a:b:c:d\n:x\nnone' > a; cut -d : -f 1,3- a; cut -d: -f2 a; echo 'été,x' | cut -c 2-3,5",
      "a:c:d\n\nnone\nb\nx\nnone\ntéx\n", 0 },
    { "cut a; cut -f 0x a", "usage: cut [-d SEPARATOR] -f LIST [FILE...]   or   cut -c LIST [FILE...]\n"
      "       LIST: 2   1,3   2-4   3-\nusage: cut [-d SEPARATOR] -f LIST [FILE...]   or   cut -c LIST [FILE...]\n"
      "       LIST: 2   1,3   2-4   3-\n", 2 },
    { "echo 'Bonjour  été' | tr a-zé A-ZÉ; echo aabbcc | tr -s ab; echo aabbcc | tr -d b; "
      "echo 'a b c' | tr ' ' '\\n'; echo abc | tr a-c x; echo aaa | tr -s a é",
      "BONJOUR  ÉTÉ\nabcc\naacc\na\nb\nc\nxxx\né\n", 0 },
    { "echo a | tee b c; echo b | tee -a b > /dev/null; cat b c", "a\na\nb\na\n", 0 },
    { "echo '0123456789abcdefé' > a; hexdump a; hexdump -s 14 -n 2 a; cat a | hexdump -s 17 -n 9",
      "00000000  30 31 32 33 34 35 36 37  38 39 61 62 63 64 65 66  0123456789abcdef\n"
      "00000010  c3 a9 0a                                          ...\n"
      "0000000e  65 66                                             ef\n"
      "00000011  a9 0a                                             ..\n", 0 },
    // file : le type d'après le contenu. e contient un octet de commande : ce n'est pas du
    // texte. /bin/su est « setuid », libc.a est une archive de .o.
    { "echo hello > a; echo 'été' > b; touch c; mkdir d; echo '#!/bin/sh' > s; echo '\1' > e; "
      "file a b c d s e /dev/null; file -b /bin/ls /bin/su /usr/lib/libc.a /usr/lib/crt1.o - < s; "
      "file nope; file",
      "a:         ASCII text\nb:         UTF-8 text\nc:         empty\nd:         directory\n"
      "s:         POSIX shell script, ASCII text executable\ne:         data\n/dev/null: device\n"
      "ELF 64-bit LSB executable, x86-64, statically linked, stripped\n"
      "setuid ELF 64-bit LSB executable, x86-64, statically linked, stripped\n"
      "current ar archive\nELF 64-bit LSB relocatable, x86-64, not stripped\n"
      "POSIX shell script, ASCII text executable\nfile: nope: no such file or directory\n"
      "usage: file [-b] FILE...\n       -b: without the name   -: reads the input\n", 2 },
    // screenshot : dans un fichier, puis dans un tube. La taille de l'image, qui est celle
    // de l'écran, est coupée par cut.
    { "screenshot -q s.png; file -b s.png | cut -d , -f 1,3; screenshot - | file -b - | cut -d , -f 1; "
      "screenshot nope/s.png; screenshot -c 7",
      "PNG image data, 8-bit/color RGB\nPNG image data\n"
      "screenshot: nope/s.png: no such file or directory\n"
      "usage: screenshot [-d SECONDS] [-c CONSOLE] [-q] [FILE]\n"
      "       FILE is a PNG image; - writes it to the output\n", 2 },
    // Les motifs
    { "echo 'abc\nABC\nxaabc\na.c\nÉté\n\nab' > a; grep abc a; grep -i ABC a; grep -c . a; grep -n '^a' a; grep -v '[a-z]' a",
      "abc\nxaabc\nabc\nABC\nxaabc\n6\n1:abc\n4:a.c\n7:ab\nABC\n\n", 0 },
    { "echo 'abc\nABC\nxaabc\na.c\nÉté\n\nab' > a; grep 'a\\.c' a; grep -F a.c a; grep -i 'éT.$' a; grep -i '^[é]' a; grep '^$' a; grep '^xa+bc?$' a; grep '^ab?c*$' a; grep 'a*abc' a",
      "a.c\na.c\nÉté\nÉté\n\nxaabc\nabc\nab\nabc\nxaabc\n", 0 },
    { "echo 'a-b\na]b\n5\n$x' > a; grep '[^a-z0-9$-]' a; grep '[]]' a; grep '^.-' a; grep '\\$x' a; grep -q 5 a; echo $?; grep -q 6 a; echo $?; grep -- -b a",
      "a]b\na]b\na-b\n$x\n0\n1\na-b\n", 0 },
    { "mkdir d; echo x > d/a; echo y > b; grep -r x . ; grep x d; grep x nope; echo $?; grep y b d/a",
      "./d/a:x\ngrep: d: is a directory\ngrep: nope: no such file or directory\n2\nb:y\n", 0 },
    // Le système
    { "date -u +%Y | grep '^20[2-9][0-9]$' > a; wc a; date +%Z%% | grep -c 'CES*T%'; date -u | wc",
      "      1       1       5 a\n1\n      1       6      29 \n", 0 },
    { "uname; uname -m; uname -r; uname -a; env -x",
      "denyx\nx86_64\n" DENYX_VERSION "\ndenyx " DENYX_VERSION " x86_64\n"
                                          "env: -x: no such file or directory\n", 127 },
    { "env ZZ=1 | grep ZZ; env ZZ=2 sh -c 'echo $ZZ'; env nope", "ZZ=1\n2\nenv: nope: no such file or directory\n", 127 },
    { "free | wc; uptime | grep -c 'up 0:'; /bin/true && ! /bin/false && /bin/test 1 -lt 2 && echo a; /bin/test a b",
      "      2       9      66 \n1\na\nusage: test -f FILE   (or -d -e -s -r -w -x -z -n)   test A = B   (or !=)   "
      "test 1 -lt 2   (or -le -gt -ge -eq -ne)\n", 2 },
    // Les droits. « su denis » ne demande rien à root.
    { "echo a > a; for m in 640 u=rw,go= a+x,g-x 4755 u-s,o+w 0 +r; do chmod $m a; ls -l a | cut -c 1-10; done; "
      "chmod u+q a; chmod 888 a; chmod 644 nope",
      "-rw-r-----\n-rw-------\n-rwx-----x\n-rwsr-xr-x\n-rwxr-xrwx\n----------\n-r--r--r--\n"
      "usage: chmod [-R] RIGHTS FILE...   RIGHTS is like 644, 755, u+x or go-w\n"
      "usage: chmod [-R] RIGHTS FILE...   RIGHTS is like 644, 755, u+x or go-w\n"
      "chmod: nope: no such file or directory\n", 1 },
    { "echo one > a; chmod 600 a; su denis -c 'cat a; echo x >> a; rm a; mv a b; touch a; chmod 666 a; echo x > b'; "
      "chown denis a; su denis -c 'cat a; chown root a; chown :admin a; chown :root a'; ls -l a | cut -c 1-33",
      "cat: a: permission denied\nsh: a: permission denied\nrm: a: permission denied\n"
      "mv: a: permission denied\ntouch: a: permission denied\nchmod: a: not permitted\n"
      "sh: b: permission denied\none\nchown: a: not permitted\nchown: a: not permitted\n"
      "-rw-------   1 denis    admin    \n", 0 },
    { "mkdir d; chmod 1777 d; echo > d/r; su denis -c 'echo > d/a; rm d/r; mv d/r d/x; rm d/a; ls d; ln d/r d/l'; "
      "chmod 700 d; su denis -c 'ls d; cat d/r; cd d; test -x d; echo $?'",
      "rm: d/r: not permitted\nmv: d/r: not permitted\n  r                                     1\n"
      "ln: d/l: not permitted\nls: d: permission denied\ncat: d/r: permission denied\n"
      "cd: d: permission denied\n1\n", 0 },
    { "mkdir d; touch d/a d/b; chown -R denis:denis d; chmod -R go-rwx d; "
      "ls -l d | cut -c 1-32; chown nobody d; chown :nothing d; chown d",
      "-rw-------   1 denis    denis   \n-rw-------   1 denis    denis   \nchown: nobody: no such user\n"
      "chown: nothing: no such group\nusage: chown [-R] USER FILE...   or USER:GROUP   or :GROUP\n", 2 },
    { "umask; umask 027; touch a; mkdir d; ls -l | cut -c 1-10; umask; umask 9; su denis -c umask; umask 22; umask",
      "022\n-rw-r-----\ndrwxr-x---\n027\nusage: umask [022]\n022\n022\n", 0 },
    { "echo one > a; ln a b; echo two >> b; cat a; stat a | grep -c 'names: 2'; rm a; cat b; ls -l b | cut -c 1-14; "
      "mkdir d; ln b d; ls d | wc; ln b b; ln d e; ln nope x; ln b /proc/x; ln -s b c",
      "one\ntwo\n1\none\ntwo\n-rw-r--r--   1\n      1       2      42 \nln: b: already exists\n"
      "ln: d: is a directory\nln: nope: no such file or directory\n"
      "ln: /proc/x: not on the same disk\nln: symbolic links do not exist here yet\n", 1 },
    { "cp /bin/true t; ./t; echo $?; chmod 600 t; ./t; chmod 0 t; test -r t; echo $?; su denis -c 'test -r t; echo $?'",
      "0\nsh: ./t: permission denied\n0\n1\n", 0 },
    // Les utilisateurs
    { "id; whoami; id denis; id nobody; su denis -c 'id; whoami; echo $HOME $USER; cat /etc/shadow; ls /root'",
      "uid=0(root) gid=0(root) groups=0(root)\nroot\n"
      "uid=1000(denis) gid=1000(denis) groups=1000(denis),10(admin)\nid: nobody: no such user\n"
      "uid=1000(denis) gid=1000(denis) groups=1000(denis),10(admin)\ndenis\n/home/denis denis\n"
      "cat: /etc/shadow: permission denied\nls: /root: permission denied\n", 1 },
    { "adduser test-1; adduser test-1; adduser Anne; adduser admin; echo '1234\n1234' | passwd test-1; "
      "su test-1 -c 'id -un; echo 1234 | su test-1 -c whoami; echo 123 | su test-1 -c whoami; "
      "echo \"1234\n12345\n12345\" | passwd; echo 12345 | su test-1 -c whoami; passwd root; adduser x'; "
      "adduser -d test-1; rm -r /home/test-1; id test-1; grep -c test-1 /etc/shadow; su test-1",
      "test-1 is ready. Now choose a password: passwd test-1\nadduser: test-1: already exists\n"
      "adduser: Anne: only a-z, then also 0-9, - and _\nadduser: admin: already exists\n"
      "new password: again: The password of test-1 has changed.\ntest-1\npassword: test-1\n"
      "password: su: wrong name or password\ncurrent password: new password: again: "
      "The password of test-1 has changed.\npassword: test-1\npasswd: root: not permitted\n"
      "adduser: x: not permitted\ntest-1 is removed. The files in /home/test-1 are still there.\n"
      "id: test-1: no such user\n0\nsu: test-1: no such file or directory\n", 1 },
    // sudo. root n'a pas de mot de passe à donner. La commande reçoit des variables neuves,
    // n'hérite pas du fichier n° 5, et un script passe par le shell.
#define SUDO_USAGE "usage: sudo [-u NAME] [-S] COMMAND [ARGUMENT...]\n" \
                   "       -u: as this user, not root   -S: the password comes from the input\n"
    { "sudo; sudo -x id; sudo -u; sudo id -u; sudo -u denis id -un; sudo -u nobody id; "
      "sudo -- sh -c 'echo $USER $HOME $SUDO_USER'; echo 'id -u' > s; chmod +x s; sudo ./s; "
      "cat /proc/self/files 5< /etc/motd | grep -c .; sudo cat /proc/self/files 5< /etc/motd | grep -c .; "
      "sudo -u denis cat /etc/shadow; sudo nope",
      SUDO_USAGE SUDO_USAGE SUDO_USAGE "0\ndenis\nsudo: nobody: no such user\nroot /root root\n0\n5\n4\n"
      "cat: /etc/shadow: permission denied\nsudo: nope: no such file or directory\n", 127 },
    // denis est du groupe admin : son propre mot de passe suffit. test-2 n'en est pas. Ni
    // $PATH ni une variable inconnue ne passent, ni un fuseau horaire douteux.
    { "echo '1234\n1234' | passwd denis; adduser test-2; echo '1234\n1234' | passwd test-2; echo secret > a; "
      "chmod 600 a; su denis -c 'cat a; echo 1234 | sudo -S cat a; echo 123 | sudo -S cat a; echo $?; "
      "export EVIL=1 PATH=/tmp; /bin/echo 1234 | /bin/sudo -S env; export TZ=\"a b\"; "
      "/bin/echo 1234 | /bin/sudo -S env | /bin/grep -c TZ'; "
      "su test-2 -c 'echo 1234 | sudo -S cat a; echo $?'; adduser -d test-2; rm -r /home/test-2",
      "new password: again: The password of denis has changed.\n"
      "test-2 is ready. Now choose a password: passwd test-2\n"
      "new password: again: The password of test-2 has changed.\n"
      "cat: a: permission denied\nsecret\nsudo: wrong password\n1\n"
      "PATH=/bin\nHOME=/root\nUSER=root\nSHELL=/bin/sh\nTZ=CET-1CEST\nSUDO_USER=denis\nSUDO_UID=1000\n"
      "SUDO_GID=1000\n0\nsudo: test-2 is not in the group admin: not permitted\n1\n"
      "test-2 is removed. The files in /home/test-2 are still there.\n", 0 },
    { "su denis -c 'kill 1; sleep 5 & cat /dev/usb0; kill $!; "
      "kill '$$' 2>&1 | grep -c \"not permitted\"'",
      "kill: 1: not possible here\ncat: /dev/usb0: permission denied\n1\n", 0 },
    // /proc et /dev
    { "cat /proc/self/cmdline; cat /proc/self/cwd | grep -c shelltest; grep -c stack /proc/self/maps; "
      "grep Uid /proc/1/status; su denis -c 'cat /proc/1/maps'; cat /proc/self/files | wc; ps | grep -c PARENT; cat /proc/99999/status",
      "cat /proc/self/cmdline\n1\n1\nUid:      0, started by 0\ncat: /proc/1/maps: permission denied\n"
      "      4      22     168 \n1\ncat: /proc/99999/status: no such file or directory\n", 1 },
    { "echo a | cat /dev/stdin; echo b > /dev/stdout; echo c 2>&1 > /dev/null; echo d > /dev/stderr; cat /etc/passwd > /dev/full",
      "a\nb\nd\ncat: output: no space left\n", 1 },
    { "lspci | grep graphics > a; test -s a && echo ok; "
      "lsusb | grep storage > c; test -s c && echo ok; lspci -x; lsusb x",
      "ok\nok\nlspci: unknown option -x\nusage: lspci [-n]\nusage: lsusb\n", 2 },
    { 0, 0, 0 },
};
