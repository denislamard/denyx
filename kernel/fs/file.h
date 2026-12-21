// kernel/fs/file.h : les fichiers ouverts
//
// Ouvrir un fichier donne un petit numéro, le « descripteur ». On s'en sert pour
// lire et écrire, et le noyau retient où on en est. Ces numéros sont rangés dans
// une table : chaque processus a la sienne, et le noyau a kernel_files.
#ifndef FILE_H
#define FILE_H

#include "fs/vfs.h"
#include "sync/mutex.h"

#define MAX_OPEN_FILES 32

struct open_file {
    struct node *node;
    int flags;
    int references;
    struct mutex lock;              // protège la position
    uint64_t position;
};

struct file_table {
    struct spinlock lock;
    struct open_file *files[MAX_OPEN_FILES];
};

extern struct file_table kernel_files;

// Toutes renvoient une erreur négative en cas d'échec (fs/errors.h)
int file_open(struct file_table *t, const char *path, int flags);
int file_open_mode(struct file_table *t, const char *path, int flags, uint32_t mode);
int file_close(struct file_table *t, int fd);
int64_t file_read(struct file_table *t, int fd, void *buffer, uint64_t count);
int64_t file_write(struct file_table *t, int fd, const void *buffer, uint64_t count);
int64_t file_seek(struct file_table *t, int fd, int64_t offset, int from);
// Le prochain contenu d'un dossier : 1, ou 0 à la fin
int file_list(struct file_table *t, int fd, struct directory_entry *e);

// Le nœud d'un fichier ouvert, à rendre avec node_put, et comment il a été ouvert
int file_node(struct file_table *t, int fd, struct node **n, int *flags);
int file_type(struct file_table *t, int fd);
int file_is_console(struct file_table *t, int fd);

// Donne un descripteur à un nœud déjà obtenu, qui appartient ensuite à la table,
// même en cas d'échec
int file_add(struct file_table *t, struct node *n, int flags);
// `to` devient un autre numéro pour le même fichier ouvert : même position
int file_duplicate(struct file_table *t, int from, int to);
// Pour fork : les mêmes fichiers ouverts, dans une table vide
void file_share_all(struct file_table *from, struct file_table *to);
void file_close_all(struct file_table *t);
// Une ligne par fichier ouvert, pour /proc. Sans dormir.
int file_describe(struct file_table *t, char *text, int size);

#endif
