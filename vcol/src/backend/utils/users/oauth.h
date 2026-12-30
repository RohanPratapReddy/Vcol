/* oauth.h: signing in at a provider (OpenID Connect: authorization code with PKCE, RFC 6749, 7636, 8252, 9207). Internal, not installed.
 *
 * The browser of the user goes to the provider and comes back to this computer with a code; this program changes the code into an ID token over TLS. Only who it is (issuer and subject) is taken out of
 * it; no token is kept. The token comes straight from the provider over a connection whose certificate and name were checked: OpenID Connect Core 3.1.3.7 lets that stand for the signature, which is not
 * looked at. Everything else is: issuer, audience, authorized party, times and nonce.
 *
 * TLS is that of OpenSSL 3 (libssl), looked for when somebody signs in this way for the first time; nothing is linked with it. Nobody else is asked on the way: no proxies, no redirects. */
#ifndef VCOL_OAUTH_H
#define VCOL_OAUTH_H
#include "ucred.h"

typedef struct { char state[65], nonce[65], verifier[65], provider[65], back[80]; char *token; } VoaFlow;      /* one attempt. token: where the code is changed */
/* asks the provider where its pages are and makes *url (free it) for the browser. back: http://127.0.0.1:PORT/oauth. The network is used, 15 seconds at most */
int voa_begin(const VucProvider *v, const char *back, VoaFlow *f, char **url, char *err, size_t errlen);
/* code: what the browser brought, with the state of f (compared by the caller). VU_E_PERM: it proves nothing */
int voa_finish(const VucProvider *v, const VoaFlow *f, const char *code, char subject[256], char *err, size_t errlen);
void voa_end(VoaFlow *f);
#endif
