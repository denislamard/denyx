// assert.h : vérifier ce qui doit être vrai
//   assert(count > 0);
// Si c'est faux, le programme affiche la condition, le fichier et la ligne, puis
// s'arrête avec abort(). Avec -DNDEBUG, assert ne fait plus rien.
#undef assert
#ifdef NDEBUG
#define assert(condition) ((void)0)
#else
__attribute__((noreturn))
void __assert_fail(const char *condition, const char *file, int line, const char *function);
#define assert(condition) \
    ((condition) ? (void)0 : __assert_fail(#condition, __FILE__, __LINE__, __func__))
#endif
