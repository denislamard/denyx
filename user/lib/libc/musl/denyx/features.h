// Pour compiler le code de musl dans denyx : les mots que musl définit dans son propre
// src/include/features.h. Ce fichier n'est pas de musl.
#ifndef FEATURES_H
#define FEATURES_H

#define weak __attribute__((__weak__))
#define hidden __attribute__((__visibility__("hidden")))
#define weak_alias(old, new) \
	extern __typeof(old) new __attribute__((__weak__, __alias__(#old)))

#endif
