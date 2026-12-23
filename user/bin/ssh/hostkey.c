// ssh : vérifier la signature du serveur
//
// Pendant l'échange des clés, le serveur signe avec sa clé secrète un nombre que seuls
// lui et nous connaissons (transport.c). La signature se vérifie avec sa clé publique :
// si elle est bonne, celui qui nous parle possède la clé secrète, et personne ne s'est
// glissé entre lui et nous. Reste à savoir si cette clé publique est bien celle du
// serveur voulu : c'est le travail de known.c.
//
// Trois familles de clés existent. Chacune voyage dans un « blob », dont le début dit
// le type :
//   ssh-ed25519           la plus courante aujourd'hui (ed25519.c)
//   ecdsa-sha2-nistp256   et ses grandes sœurs nistp384 et nistp521 (BearSSL)
//   ssh-rsa               la plus ancienne (BearSSL) ; la signature dit avec quel
//                         hachage elle est faite : rsa-sha2-256 ou rsa-sha2-512.
//                         L'ancienne façon, avec SHA-1, n'est plus sûre : on la refuse.
#include <string.h>
#include <bearssl.h>
#include "ssh.h"

#define RSA_MIN_BYTES 128           // 1024 bits : en dessous, comme OpenSSH, on refuse
#define RSA_MAX_BYTES 512           // 4096 bits : le plus que BearSSL sache calculer

// Le hachage de `data` par la fonction voulue ; renvoie sa taille
static size_t digest(const br_hash_class *class, const void *data, size_t length, uint8_t *out)
{
    br_hash_compat_context context;
    class->init(&context.vtable);
    class->update(&context.vtable, data, length);
    class->out(&context.vtable, out);
    return class->desc >> BR_HASHDESC_OUT_OFF & BR_HASHDESC_OUT_MASK;
}

// Un grand nombre tel qu'il voyage, sans ses zéros de tête
static const uint8_t *get_big_number(struct reader *r, size_t *length)
{
    const uint8_t *p = get_string(r, length);
    while (*length && !*p)
        p++, (*length)--;
    return p;
}

static int verify_ecdsa(const char *algorithm, struct reader *key, const uint8_t *signature,
                        size_t signature_length, const void *data, size_t length)
{
    static const struct {
        const char *name;
        int curve;
        const br_hash_class *hash;
        size_t size;                    // octets d'une coordonnée
    } curves[] = {
        { "nistp256", BR_EC_secp256r1, &br_sha256_vtable, 32 },
        { "nistp384", BR_EC_secp384r1, &br_sha384_vtable, 48 },
        { "nistp521", BR_EC_secp521r1, &br_sha512_vtable, 66 },
    };
    char name[32];
    size_t point_length;
    get_text(key, name, sizeof(name));
    const uint8_t *point = get_string(key, &point_length);
    if (key->failed || key->position != key->length || strcmp(name, algorithm + 11))
        return 0;
    for (size_t i = 0; i < sizeof(curves) / sizeof(curves[0]); i++) {
        if (strcmp(name, curves[i].name))
            continue;
        // La signature : deux nombres, r et s. BearSSL les veut collés, chacun sur la
        // taille exacte de la courbe.
        size_t size = curves[i].size, r_length, s_length;
        struct reader numbers = { signature, signature_length, 0, 0 };
        const uint8_t *r = get_big_number(&numbers, &r_length);
        const uint8_t *s = get_big_number(&numbers, &s_length);
        if (numbers.failed || numbers.position != numbers.length || r_length > size
            || s_length > size)
            return 0;
        uint8_t raw[2 * 66] = { 0 }, hash[64];
        memcpy(raw + size - r_length, r, r_length);
        memcpy(raw + 2 * size - s_length, s, s_length);
        size_t hash_length = digest(curves[i].hash, data, length, hash);
        br_ec_public_key public = { curves[i].curve, (unsigned char *)point, point_length };
        return br_ecdsa_i31_vrfy_raw(br_ec_get_default(), hash, hash_length, &public, raw,
                                     2 * size) == 1;
    }
    return 0;
}

static int verify_rsa(const char *algorithm, struct reader *key, const uint8_t *signature,
                      size_t signature_length, const void *data, size_t length)
{
    int sha512 = !strcmp(algorithm, "rsa-sha2-512");
    size_t e_length, n_length;
    const uint8_t *e = get_big_number(key, &e_length);
    const uint8_t *n = get_big_number(key, &n_length);
    if (key->failed || key->position != key->length)
        return 0;
    if (n_length < RSA_MIN_BYTES || n_length > RSA_MAX_BYTES) {
        debug("RSA key of %zu bits: only %d to %d are accepted", n_length * 8,
              RSA_MIN_BYTES * 8, RSA_MAX_BYTES * 8);
        return 0;
    }
    // La signature est un nombre de la taille de la clé ; certains serveurs lui ôtent
    // ses zéros de tête
    while (signature_length && !*signature)
        signature++, signature_length--;
    if (signature_length > n_length)
        return 0;
    uint8_t padded[RSA_MAX_BYTES] = { 0 }, hash[64], signed_hash[64];
    memcpy(padded + n_length - signature_length, signature, signature_length);
    size_t hash_length = digest(sha512 ? &br_sha512_vtable : &br_sha256_vtable, data, length, hash);
    br_rsa_public_key public = { (unsigned char *)n, n_length, (unsigned char *)e, e_length };
    // BearSSL défait la signature et rend le hachage qu'elle contenait
    br_rsa_pkcs1_vrfy verify = br_rsa_pkcs1_vrfy_get_default();
    return verify(padded, n_length, sha512 ? BR_HASH_OID_SHA512 : BR_HASH_OID_SHA256, hash_length,
                  &public, signed_hash) == 1
        && same_bytes(hash, signed_hash, hash_length);
}

int hostkey_verify(const char *algorithm, const uint8_t *blob, size_t blob_length,
                   const uint8_t *signature, size_t signature_length,
                   const void *data, size_t length)
{
    struct reader key = { blob, blob_length, 0, 0 }, sig = { signature, signature_length, 0, 0 };
    char key_type[64], signature_type[64];
    size_t value_length;
    get_text(&key, key_type, sizeof(key_type));
    get_text(&sig, signature_type, sizeof(signature_type));
    const uint8_t *value = get_string(&sig, &value_length);
    // La signature doit être faite avec l'algorithme convenu, pas un autre plus faible
    if (key.failed || sig.failed || sig.position != sig.length || strcmp(signature_type, algorithm))
        return 0;

    if (!strcmp(algorithm, "ssh-ed25519")) {
        size_t public_length;
        const uint8_t *public = get_string(&key, &public_length);
        return !strcmp(key_type, algorithm) && !key.failed && key.position == key.length
            && public_length == 32 && value_length == 64
            && ed25519_verify(public, value, data, length);
    }
    if (!strncmp(algorithm, "ecdsa-sha2-", 11))
        return !strcmp(key_type, algorithm)
            && verify_ecdsa(algorithm, &key, value, value_length, data, length);
    if (!strcmp(algorithm, "rsa-sha2-256") || !strcmp(algorithm, "rsa-sha2-512"))
        return !strcmp(key_type, "ssh-rsa")
            && verify_rsa(algorithm, &key, value, value_length, data, length);
    return 0;
}

const char *hostkey_type(const uint8_t *blob, size_t length, char *type, size_t size)
{
    struct reader key = { blob, length, 0, 0 };
    get_text(&key, type, size);
    return key.failed || !type[0] ? 0 : type;
}

// L'empreinte : le SHA-256 du blob, en base64 sans les « = » de la fin. C'est elle
// qu'on compare à l'œil avec celle que donne l'administrateur du serveur
// (ssh-keygen -lf /etc/ssh/ssh_host_ed25519_key.pub).
void hostkey_fingerprint(const uint8_t *blob, size_t length, char text[FINGERPRINT_SIZE])
{
    uint8_t hash[32];
    digest(&br_sha256_vtable, blob, length, hash);
    memcpy(text, "SHA256:", 7);
    size_t n = 7 + base64_encode(text + 7, hash, sizeof(hash));
    while (text[n - 1] == '=')
        n--;
    text[n] = 0;
}
