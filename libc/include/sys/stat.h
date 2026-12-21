// sys/stat.h : ce qu'on sait d'un fichier, et ses droits
#ifndef _SYS_STAT_H
#define _SYS_STAT_H

#include <sys/types.h>

struct stat {
    dev_t st_dev;               // le disque (0 : denyx ne les distingue pas encore)
    ino_t st_ino;               // son numéro, le même pour deux noms du même fichier
    mode_t st_mode;             // son type (S_IFDIR...) et ses droits (0755...)
    nlink_t st_nlink;           // combien de noms il a
    uid_t st_uid;               // son propriétaire
    gid_t st_gid;               // son groupe
    dev_t st_rdev;
    off_t st_size;              // octets du contenu
    blksize_t st_blksize;       // la taille d'écriture conseillée
    blkcnt_t st_blocks;         // la place prise sur le disque, en morceaux de 512 octets
    time_t st_atime;            // dernière lecture (denyx ne la garde pas : st_mtime)
    time_t st_mtime;            // dernière modification du contenu ; 0 = inconnue
    time_t st_ctime;            // dernier changement de ses droits ou de son nom
};

// Le type, dans st_mode
#define S_IFMT   0170000
#define S_IFSOCK 0140000        // une socket (réseau)
#define S_IFLNK  0120000        // un lien symbolique (pas encore dans denyx)
#define S_IFREG  0100000        // un fichier ordinaire
#define S_IFDIR  0040000        // un dossier
#define S_IFCHR  0020000        // un périphérique (/dev/null, la console...)
#define S_IFIFO  0010000        // un tube
#define S_ISREG(m)  (((m) & S_IFMT) == S_IFREG)
#define S_ISDIR(m)  (((m) & S_IFMT) == S_IFDIR)
#define S_ISCHR(m)  (((m) & S_IFMT) == S_IFCHR)
#define S_ISFIFO(m) (((m) & S_IFMT) == S_IFIFO)
#define S_ISSOCK(m) (((m) & S_IFMT) == S_IFSOCK)
#define S_ISLNK(m)  (((m) & S_IFMT) == S_IFLNK)

// Les droits : pour son propriétaire (USR), son groupe (GRP), les autres (OTH)
#define S_ISUID  04000          // lancé, il agit au nom de son propriétaire (su)
#define S_ISGID  02000          // ... et de son groupe
#define S_ISVTX  01000          // dossier où chacun n'efface que ce qui est à lui
#define S_IRWXU  0700
#define S_IRUSR  0400
#define S_IWUSR  0200
#define S_IXUSR  0100
#define S_IRWXG  070
#define S_IRGRP  040
#define S_IWGRP  020
#define S_IXGRP  010
#define S_IRWXO  07
#define S_IROTH  04
#define S_IWOTH  02
#define S_IXOTH  01

int stat(const char *path, struct stat *s);
int lstat(const char *path, struct stat *s);    // comme stat : pas de liens symboliques
int fstat(int fd, struct stat *s);              // un fichier ouvert
int mkdir(const char *path, mode_t mode);       // mode : 0755... moins umask
int chmod(const char *path, mode_t mode);
mode_t umask(mode_t mask);                      // droits à ne jamais donner ; rend l'ancien

#endif
