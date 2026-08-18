#ifndef KIWI_CLIENT_H
#define KIWI_CLIENT_H

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>
#include <openssl/ssl.h>

//
// Connection handle
//
typedef struct {

	//
	// Transport
	//
	int          sock_fd;
	SSL_CTX      *ssl_ctx;
	SSL          *ssl;
	bool         use_tls;      // false: plain TCP/WS, no TLS handshake

	//
	// Target
	//
	char         host[128];
	uint16_t     port;

} kiwi_client_t;

//
// Demodulator modes as accepted by the Kiwi SND "SET mod=" message.
// Filter-width sign convention: low_cut/high_cut are Hz offsets from
// the tuned carrier frequency, sideband-aware (e.g. LSB uses negative
// edges). See kiwi_set_freq_mode().
//
typedef enum {
	KIWI_MODE_AM,
	KIWI_MODE_AMN,
	KIWI_MODE_USB,
	KIWI_MODE_LSB,
	KIWI_MODE_CW,
	KIWI_MODE_CWN,
	KIWI_MODE_NBFM,
	KIWI_MODE_IQ,
} kiwi_mode_t;

//
// Connection lifecycle
//
// use_tls selects wss:// (TLS, the historical default -- kiwisdr.kixs.org
// requires it on port 443) vs ws:// (plain TCP, common on Kiwi installs
// exposed directly on a custom port such as 8073/8077 without a TLS
// front-end proxy).
//

int  kiwi_connect(kiwi_client_t *client, const char *host, uint16_t port, bool use_tls);
void kiwi_close(kiwi_client_t *client);

//
// Tuning control
//

int  kiwi_send_auth(kiwi_client_t *client, const char *password);
int  kiwi_send_ident_user(kiwi_client_t *client, const char *user);
int  kiwi_set_freq_mode(kiwi_client_t *client, double freq_khz, kiwi_mode_t mode, int32_t low_cut, int32_t high_cut);

//
// Low-level WebSocket frame I/O (exposed for the receive loop / debugging)
//

int  kiwi_send_text(kiwi_client_t *client, const char *text);
int  kiwi_recv_text(kiwi_client_t *client, char *buf, size_t buf_len);

//
// Generic frame receive, exposing the WS opcode (0x1 text, 0x2 binary)
// so callers can tell audio/SND frames apart from MSG text frames.
//

int  kiwi_recv_frame(kiwi_client_t *client, int *opcode, unsigned char *buf, size_t buf_len);

#endif // KIWI_CLIENT_H
