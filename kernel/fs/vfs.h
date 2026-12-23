// kernel/fs/vfs.h : une seule arborescence pour tous les systèmes de fichiers
//
// Le VFS (Virtual File System) ne sait rien ranger lui-même. Il suit les chemins
// et confie le travail à celui qui possède l'endroit : tmpfs pour les fichiers
// en mémoire, devfs pour /dev, procfs pour /proc, et plus tard la clé USB.
//
// Un « nœud » est un fichier, un dossier ou un périphérique. Chacun porte une
// table de fonctions : le VFS les appelle sans savoir ce qu'il y a derrière.
#ifndef VFS_H
#define VFS_H

#include <stdint.h>

#include "fs/errors.h"
#include "syscall.h"

#define AT_END (~0ull)              // pour write : à la fin, où qu'elle soit

struct node {
    const struct node_operations *operations;
    enum node_type type;
    uint64_t size;                  // en octets, pour un fichier
    uint32_t mode, uid, gid;        // ses droits, s'il n'a pas de fonction info ; mode 0 :
                                    // ceux qui conviennent d'habitude
    int references;                 // combien s'en servent : 0 = à effacer
    void *data;                     // au système de fichiers
};

// Ce que sera un nouveau fichier
struct new_file {
    enum node_type type;
    uint32_t mode, uid, gid;
};

// Ce que `change` doit prendre dans la struct file_info
enum { CHANGE_TIME = 1, CHANGE_MODE = 2, CHANGE_OWNER = 4 };

// Ce qu'un système de fichiers sait faire. Une fonction absente (0) veut dire
// « impossible ici ». Toutes renvoient une erreur négative en cas d'échec.
struct node_operations {
    // Renvoient le nombre d'octets lus ou écrits ; 0 à la lecture = la fin
    int64_t (*read)(struct node *n, void *buffer, uint64_t offset, uint64_t count);
    int64_t (*write)(struct node *n, const void *buffer, uint64_t offset, uint64_t count);
    int (*truncate)(struct node *n);                // vide un fichier
    // Pour un dossier. find et create donnent un nœud de plus à rendre.
    int (*find)(struct node *directory, const char *name, struct node **found);
    int (*create)(struct node *directory, const char *name, const struct new_file *new,
                  struct node **created);
    int (*link)(struct node *directory, const char *name, struct node *n);   // un nom de plus
    int (*remove)(struct node *directory, const char *name);
    // Le contenu n° `position` : renvoie 1, ou 0 après le dernier
    int (*list)(struct node *directory, uint64_t position, struct directory_entry *e);
    // Déplace un nom. `target` peut exister : il est alors remplacé.
    int (*rename)(struct node *directory, const char *name, struct node *target_directory,
                  const char *target);
    void (*info)(struct node *n, struct file_info *info);   // complète vfs_node_info
    int (*change)(struct node *n, const struct file_info *info, int what);  // CHANGE_...
    int (*disk_info)(struct node *n, struct disk_info *info);
    // Ce qu'on peut en faire tout de suite, sans attendre d'événement : POLL_... Ceux
    // qui changent cette réponse appellent poll_notify (fs/poll.h). Absente : un fichier
    // ordinaire, qu'on peut toujours lire et écrire.
    int (*poll)(struct node *n);
    void (*release)(struct node *n);                // plus personne ne s'en sert
};

// Chaque nœud obtenu doit être rendu avec node_put
void node_get(struct node *n);
void node_put(struct node *n);

// Installe un système de fichiers à cet endroit : le dossier `path`, créé s'il
// manque, montre désormais le contenu de `root`. Le premier est « / ».
int vfs_mount(const char *path, struct node *root, const char *name);

// Toutes vérifient les droits du programme en cours sur les dossiers, mais pas sur le
// fichier lui-même : voir rights.h
int vfs_find(const char *path, struct node **found);
int vfs_create(const char *path, enum node_type type, struct node **created);
int vfs_create_mode(const char *path, enum node_type type, uint32_t mode, struct node **created);
int vfs_remove(const char *path);
int vfs_rename(const char *from, const char *to);       // dans le même système de fichiers
int vfs_link(const char *from, const char *to);         // idem
int vfs_info(const char *path, struct file_info *info);
void vfs_node_info(struct node *n, struct file_info *info);

// Le n° i-ème système de fichiers installé, ou 0 (pour /proc/mounts)
int vfs_mount_info(int i, const char **path, const char **name);

#endif
