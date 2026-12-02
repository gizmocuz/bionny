#include "link.h"

#include <mbedtls/md.h>

static String hmac(const String &key, const String &text) {
  uint8_t digest[32];
  if (mbedtls_md_hmac(mbedtls_md_info_from_type(MBEDTLS_MD_SHA256),
                      reinterpret_cast<const uint8_t *>(key.c_str()), key.length(),
                      reinterpret_cast<const uint8_t *>(text.c_str()), text.length(),
                      digest) != 0) {
    return "";
  }
  char hex[sizeof(digest) * 2 + 1];
  for (size_t i = 0; i < sizeof(digest); i++) snprintf(hex + 2 * i, 3, "%02x", digest[i]);
  return hex;
}

String linkSignRequest(const String &key, const String &body) {
  return hmac(key, "bionny request\n" + body);
}

String linkSignAnswer(const String &key, const String &requestSignature, const String &body) {
  return hmac(key, "bionny answer\n" + requestSignature + "\n" + body);
}

bool linkSame(const String &a, const String &b) {
  if (a.length() != 64 || b.length() != 64) return false;
  uint8_t differ = 0;
  for (size_t i = 0; i < 64; i++) differ |= a[i] ^ b[i];
  return differ == 0;
}
