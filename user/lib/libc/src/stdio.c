// libc/src/stdio.c : les FILE, des fichiers ouverts avec un tampon
//
// En écriture, le tampon se remplit, puis part d'un seul coup avec write : quand il
// est plein, à chaque \n pour un FILE « ligne par ligne » (stdout vers la console), ou
// tout de suite s'il n'a pas de tampon (stderr). En lecture, on lit un gros morceau
// d'un coup, puis on le distribue.
//
// Un FILE ne lit pas et n'écrit pas en même temps : passer de l'un à l'autre vide le
// tampon d'abord (en revenant en arrière dans le fichier de ce qui n'a pas été lu).
#include "libc.h"
#include <fcntl.h>

enum { CAN_READ = 1, CAN_WRITE = 2 };
enum { IDLE, READING, WRITING };

struct stream {
    int fd;
    int rights;                         // CAN_...
    int mode;                           // _IOFBF, _IOLBF, _IONBF
    int mode_chosen;                    // stdout choisit à son premier usage
    int state;                          // IDLE, READING, WRITING
    int eof, error;
    int unget;                          // un octet remis par ungetc, ou -1
    unsigned char *buffer;
    size_t size;
    size_t start, end;                  // en lecture : ce qui reste à donner
    size_t filled;                      // en écriture : ce qui attend
    int owns_buffer, is_standard;
    struct stream *next;                // la liste de tous, pour les vider à la fin
};

static unsigned char in_buffer[BUFSIZ], out_buffer[BUFSIZ];
static struct stream standard_error = {
    .fd = 2, .rights = CAN_WRITE, .mode = _IONBF, .mode_chosen = 1, .unget = -1,
    .is_standard = 1,
};
static struct stream standard_output = {
    .fd = 1, .rights = CAN_WRITE, .mode = _IOLBF, .unget = -1, .buffer = out_buffer,
    .size = sizeof(out_buffer), .is_standard = 1, .next = &standard_error,
};
static struct stream standard_input = {
    .fd = 0, .rights = CAN_READ, .mode = _IOFBF, .mode_chosen = 1, .unget = -1,
    .buffer = in_buffer, .size = sizeof(in_buffer), .is_standard = 1, .next = &standard_output,
};
FILE *stdin = &standard_input, *stdout = &standard_output, *stderr = &standard_error;
static struct stream *all = &standard_input;

// stdout : ligne par ligne vers la console, par gros morceaux vers un fichier ou un tube
static void choose_mode(FILE *f)
{
    if (!f->mode_chosen) {
        f->mode = isatty(f->fd) ? _IOLBF : _IOFBF;
        f->mode_chosen = 1;
    }
}

static int send_pending(FILE *f)
{
    if (f->state != WRITING)
        return 0;
    size_t pending = f->filled;
    f->filled = 0;
    f->state = IDLE;
    if (pending && write_all(f->fd, f->buffer, pending) < 0) {
        f->error = 1;
        return EOF;
    }
    return 0;
}

// Ce qui a été lu d'avance n'a pas été donné : on revient en arrière dans le fichier
static void forget_read_ahead(FILE *f)
{
    if (f->state != READING)
        return;
    long ahead = (long)(f->end - f->start) + (f->unget >= 0);
    if (ahead)
        lseek(f->fd, -ahead, SEEK_CUR);     // un tube ne le permet pas : tant pis
    f->start = f->end = 0;
    f->unget = -1;
    f->state = IDLE;
}

int fflush(FILE *f)
{
    if (!f) {
        int result = 0;
        for (struct stream *s = all; s; s = s->next)
            result |= fflush(s);
        return result;
    }
    if (f->state == READING) {
        forget_read_ahead(f);
        return 0;
    }
    return send_pending(f);
}

void libc_flush_all(void)
{
    for (struct stream *s = all; s; s = s->next)
        send_pending(s);
}

void libc_flush_before_waiting(void)
{
    if (stdout->state == WRITING && stdout->filled && stdout->mode != _IOFBF)
        send_pending(stdout);
}

// ── Ouvrir et fermer ──
static int parse_mode(const char *mode, int *rights)
{
    int flags;
    switch (*mode) {
    case 'r': flags = O_RDONLY; *rights = CAN_READ; break;
    case 'w': flags = O_WRONLY | O_CREAT | O_TRUNC; *rights = CAN_WRITE; break;
    case 'a': flags = O_WRONLY | O_CREAT | O_APPEND; *rights = CAN_WRITE; break;
    default: return -1;
    }
    for (mode++; *mode; mode++)
        if (*mode == '+') {
            flags = (flags & ~O_ACCMODE) | O_RDWR;
            *rights = CAN_READ | CAN_WRITE;
        } else if (*mode == 'x')
            flags |= O_EXCL;
    return flags;
}

FILE *fdopen(int fd, const char *mode)
{
    int rights;
    if (parse_mode(mode, &rights) < 0) {
        errno = EINVAL;
        return 0;
    }
    FILE *f = calloc(1, sizeof(*f));
    unsigned char *buffer = malloc(BUFSIZ);
    if (!f || !buffer) {
        free(f);
        free(buffer);
        errno = ENOMEM;
        return 0;
    }
    *f = (struct stream){
        .fd = fd, .rights = rights, .mode = _IOFBF, .mode_chosen = 1, .unget = -1,
        .buffer = buffer, .size = BUFSIZ, .owns_buffer = 1, .next = all,
    };
    all = f;
    return f;
}

FILE *fopen(const char *path, const char *mode)
{
    int rights, flags = parse_mode(mode, &rights);
    if (flags < 0) {
        errno = EINVAL;
        return 0;
    }
    int fd = open(path, flags, 0666);
    if (fd < 0)
        return 0;
    FILE *f = fdopen(fd, mode);
    if (!f)
        close(fd);
    return f;
}

// Le FILE garde son numéro de fichier (0 pour stdin...) : dup2 y met le nouveau fichier
FILE *freopen(const char *path, const char *mode, FILE *f)
{
    int rights, flags = path ? parse_mode(mode, &rights) : -1;
    fflush(f);
    int fd = flags < 0 ? (int)libc_fail(EINVAL) : open(path, flags, 0666);
    if (fd < 0) {
        fclose(f);
        return 0;
    }
    if (fd != f->fd) {
        dup2(fd, f->fd);
        close(fd);
    }
    f->rights = rights;
    f->state = IDLE;
    f->eof = f->error = 0;
    f->unget = -1;
    f->start = f->end = f->filled = 0;
    return f;
}

int fclose(FILE *f)
{
    int result = fflush(f);
    if (close(f->fd) < 0)
        result = EOF;
    if (f->is_standard) {               // stdin, stdout, stderr ne sont pas à libérer
        f->rights = 0;
        return result;
    }
    for (struct stream **p = &all; *p; p = &(*p)->next)
        if (*p == f) {
            *p = f->next;
            break;
        }
    if (f->owns_buffer)
        free(f->buffer);
    free(f);
    return result;
}

int fileno(FILE *f) { return f->fd; }

int setvbuf(FILE *f, char *buffer, int mode, size_t size)
{
    fflush(f);
    if (mode < _IOFBF || mode > _IONBF)
        return (int)libc_fail(EINVAL);
    if (buffer && size) {
        if (f->owns_buffer)
            free(f->buffer);
        f->buffer = (unsigned char *)buffer;
        f->size = size;
        f->owns_buffer = 0;
    }
    f->mode = mode;
    f->mode_chosen = 1;
    return 0;
}

void setbuf(FILE *f, char *buffer) { setvbuf(f, buffer, buffer ? _IOFBF : _IONBF, BUFSIZ); }

// ── Écrire ──
static int start_writing(FILE *f)
{
    if (!(f->rights & CAN_WRITE)) {
        f->error = 1;
        errno = EBADF;
        return 0;
    }
    choose_mode(f);
    forget_read_ahead(f);
    f->state = WRITING;
    return 1;
}

size_t fwrite(const void *data, size_t size, size_t count, FILE *f)
{
    size_t total = size * count;
    const char *bytes = data;
    if (!total || !start_writing(f))
        return 0;
    if (f->mode == _IONBF || !f->buffer || total >= f->size) {
        // Trop gros pour le tampon, ou pas de tampon : directement, après ce qui attend
        if (send_pending(f) < 0 || write_all(f->fd, bytes, total) < 0) {
            f->error = 1;
            return 0;
        }
        return count;
    }
    if (f->filled + total > f->size && send_pending(f) < 0)
        return 0;
    f->state = WRITING;
    memcpy(f->buffer + f->filled, bytes, total);
    f->filled += total;
    if (f->mode == _IOLBF && memchr(bytes, '\n', total) && send_pending(f) < 0)
        return 0;
    return count;
}

int fputc(int c, FILE *f)
{
    unsigned char byte = (unsigned char)c;
    return fwrite(&byte, 1, 1, f) == 1 ? byte : EOF;
}

int putc(int c, FILE *f) { return fputc(c, f); }
int putchar(int c) { return fputc(c, stdout); }

int fputs(const char *s, FILE *f)
{
    size_t n = strlen(s);
    return n == 0 || fwrite(s, 1, n, f) == n ? 0 : EOF;
}

int puts(const char *s)
{
    return fputs(s, stdout) == EOF || fputc('\n', stdout) == EOF ? EOF : 0;
}

// ── Lire ──
// Remplit le tampon. 0 à la fin ou en cas d'erreur.
static int fill(FILE *f)
{
    if (!(f->rights & CAN_READ)) {
        f->error = 1;
        errno = EBADF;
        return 0;
    }
    if (f->state == WRITING)
        send_pending(f);
    f->state = READING;
    ssize_t n = read(f->fd, f->buffer, f->size);
    if (n <= 0) {
        if (n < 0)
            f->error = 1;
        else
            f->eof = 1;
        f->start = f->end = 0;
        return 0;
    }
    f->start = 0;
    f->end = (size_t)n;
    return 1;
}

int fgetc(FILE *f)
{
    if (f->state == READING && f->unget >= 0) {
        int c = f->unget;
        f->unget = -1;
        return c;
    }
    if ((f->state != READING || f->start == f->end) && !fill(f))
        return EOF;
    return f->buffer[f->start++];
}

int getc(FILE *f) { return fgetc(f); }
int getchar(void) { return fgetc(stdin); }

int ungetc(int c, FILE *f)
{
    if (c == EOF || f->unget >= 0)
        return EOF;
    if (f->state != READING) {
        send_pending(f);
        f->state = READING;
        f->start = f->end = 0;
    }
    f->unget = (unsigned char)c;
    f->eof = 0;
    return c;
}

size_t fread(void *data, size_t size, size_t count, FILE *f)
{
    size_t total = size * count, done = 0;
    unsigned char *bytes = data;
    if (!total)
        return 0;
    while (done < total) {
        if (f->state == READING && f->unget >= 0) {
            bytes[done++] = (unsigned char)f->unget;
            f->unget = -1;
            continue;
        }
        if ((f->state != READING || f->start == f->end) && !fill(f))
            break;
        size_t n = f->end - f->start < total - done ? f->end - f->start : total - done;
        memcpy(bytes + done, f->buffer + f->start, n);
        f->start += n;
        done += n;
    }
    return done / size;
}

char *fgets(char *line, int size, FILE *f)
{
    int n = 0, c = 0;
    if (size <= 0)
        return 0;
    while (n + 1 < size && c != '\n' && (c = fgetc(f)) != EOF)
        line[n++] = (char)c;
    line[n] = 0;
    return n ? line : 0;
}

ssize_t getdelim(char **line, size_t *size, int end, FILE *f)
{
    size_t n = 0;
    int c;
    if (!*line)
        *size = 0;
    while ((c = fgetc(f)) != EOF) {
        if (n + 2 > *size) {
            size_t room = *size * 2 + 128;
            char *bigger = realloc(*line, room);
            if (!bigger) {
                f->error = 1;
                return -1;
            }
            *line = bigger;
            *size = room;
        }
        (*line)[n++] = (char)c;
        if (c == end)
            break;
    }
    if (!n)
        return -1;
    (*line)[n] = 0;
    return (ssize_t)n;
}

ssize_t getline(char **line, size_t *size, FILE *f) { return getdelim(line, size, '\n', f); }

// ── Se déplacer ──
int fseek(FILE *f, long offset, int from)
{
    if (from == SEEK_CUR && f->state == READING)    // depuis là où le programme en est
        offset -= (long)(f->end - f->start) + (f->unget >= 0);
    if (fflush(f) == EOF)
        return -1;
    f->state = IDLE;
    f->start = f->end = 0;
    f->unget = -1;
    if (lseek(f->fd, offset, from) < 0)
        return -1;
    f->eof = 0;
    return 0;
}

long ftell(FILE *f)
{
    long at = lseek(f->fd, 0, SEEK_CUR);
    if (at < 0)
        return -1;
    if (f->state == READING)
        return at - (long)(f->end - f->start) - (f->unget >= 0);
    return f->state == WRITING ? at + (long)f->filled : at;
}

int fseeko(FILE *f, off_t offset, int from) { return fseek(f, (long)offset, from); }
off_t ftello(FILE *f) { return ftell(f); }

int fgetpos(FILE *f, fpos_t *position)
{
    long at = ftell(f);
    if (at < 0)
        return -1;
    position->position = at;
    return 0;
}

int fsetpos(FILE *f, const fpos_t *position)
{
    return fseek(f, (long)position->position, SEEK_SET);
}

void rewind(FILE *f)
{
    fseek(f, 0, SEEK_SET);
    f->error = 0;
}

int feof(FILE *f) { return f->eof; }
int ferror(FILE *f) { return f->error; }

void clearerr(FILE *f)
{
    f->eof = 0;
    f->error = 0;
}

int remove(const char *path)
{
    if (unlink(path) == 0)
        return 0;
    return errno == EISDIR ? rmdir(path) : -1;
}
