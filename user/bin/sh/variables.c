// sh : les variables, les alias et les paramètres
#include "sh.h"

// Une même liste sert aux variables et aux alias
struct entry {
    struct entry *next;
    char *name, *value;
    int exported;                       // transmise aux programmes lancés
};
static struct entry *variables, *aliases;   // par ordre alphabétique

char **parameters;
int parameter_count;

static struct entry *find(struct entry *e, const char *name)
{
    while (e && strcmp(e->name, name))
        e = e->next;
    return e;
}

static struct entry *set(struct entry **list, const char *name, const char *value)
{
    struct entry *e = find(*list, name);
    if (!e) {
        while (*list && strcmp((*list)->name, name) < 0)
            list = &(*list)->next;
        e = allocate(sizeof(*e));
        e->name = copy_text(name, strlen(name));
        e->next = *list;
        *list = e;
    }
    char *copy = copy_text(value, strlen(value));   // value est peut-être l'ancienne
    free(e->value);
    e->value = copy;
    return e;
}

static void unset(struct entry **list, const char *name)
{
    while (*list && strcmp((*list)->name, name))
        list = &(*list)->next;
    struct entry *e = *list;
    if (!e)
        return;
    *list = e->next;
    free(e->name);
    free(e->value);
    free(e);
}

int is_name(const char *s, size_t length)
{
    if (!length || (*s >= '0' && *s <= '9'))
        return 0;
    for (size_t i = 0; i < length; i++)
        if (!((s[i] >= 'a' && s[i] <= 'z') || (s[i] >= 'A' && s[i] <= 'Z')
              || (s[i] >= '0' && s[i] <= '9') || s[i] == '_'))
            return 0;
    return 1;
}

void variables_init(void)
{
    for (char **e = environ; *e; e++) {
        const char *equal = strchr(*e, '=');
        if (!equal || !is_name(*e, (size_t)(equal - *e)))
            continue;
        char *name = copy_text(*e, (size_t)(equal - *e));
        set(&variables, name, equal + 1)->exported = 1;
        free(name);
    }
    if (!get_variable("PATH"))
        set_variable("PATH", "/bin", 1);
}

const char *get_variable(const char *name)
{
    const struct entry *e = find(variables, name);
    return e ? e->value : 0;
}

void set_variable(const char *name, const char *value, int export)
{
    struct entry *e = set(&variables, name, value);
    e->exported |= export;
    if (e->exported)
        setenv(name, e->value, 1);
}

void unset_variable(const char *name)
{
    unset(&variables, name);
    unsetenv(name);
}

void export_variable(const char *name)
{
    const char *value = get_variable(name);
    set_variable(name, value ? value : "", 1);
}

// Comme il faudrait le retaper : 'l'\''eau'
static void show(const char *before, const struct entry *e)
{
    printf("%s%s='", before, e->name);
    for (const char *c = e->value; *c; c++)
        printf(*c == '\'' ? "'\\''" : "%c", *c);
    printf("'\n");
}

void show_variables(int exported_only)
{
    for (const struct entry *e = variables; e; e = e->next)
        if (e->exported || !exported_only)
            show(exported_only ? "export " : "", e);
}

const char *get_alias(const char *name)
{
    const struct entry *e = find(aliases, name);
    return e ? e->value : 0;
}

void set_alias(const char *name, const char *value)
{
    if (value)
        set(&aliases, name, value);
    else
        unset(&aliases, name);
}

void show_aliases(void)
{
    for (const struct entry *e = aliases; e; e = e->next)
        show("alias ", e);
}

void list_aliases(struct list *out, const char *start)
{
    for (const struct entry *e = aliases; e; e = e->next)
        if (strncmp(e->name, start, strlen(start)) == 0)
            list_add(out, copy_text(e->name, strlen(e->name)));
}
