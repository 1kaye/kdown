#ifndef KDOWN_TOR_H
#define KDOWN_TOR_H

#include "kdown.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <sys/types.h>

/* On-demand managed Tor client subprocess.
 * Only runs while kdown is active in PRIV_TOR mode (unless an external Tor
 * listener is already reachable on the configured endpoint), and terminates
 * cleanly when kdown exits or switches away from Tor mode. */
typedef struct {
    pid_t pid;                 /* >0 when managed tor child is running */
    int pipe_fd;               /* non-blocking stdout/stderr pipe (-1 if closed) */
    bool ready;                /* true once Bootstrapped 100% or external ready */
    bool external;             /* true if an external Tor listener is being reused */
    int bootstrap_pct;         /* 0..100 */
    char host[256];            /* configured host (e.g. "127.0.0.1") */
    uint16_t port;             /* configured port (e.g. 9050) */
    char last_err[KDOWN_MAX_TITLE];
    char line_buf[1024];
    size_t line_len;
} kdown_tor_t;

void tor_mgr_init(kdown_tor_t *tor);
bool tor_mgr_is_loopback_host(const char *host);

/* Pure line parser for Tor "--Log notice stdout" output (unit-testable).
 * Returns true if line updated bootstrap percentage, ready flag, or error. */
bool tor_mgr_parse_line(const char *line, int *pct_out, bool *ready_out,
                        char *err_out, size_t err_cap);

/* Ensures managed Tor matches the current privacy config:
 * - Stops managed Tor immediately when mode != PRIV_TOR.
 * - Reuses an already-listening external Tor if reachable on host:port.
 * - Otherwise spawns a per-user managed Tor child bound to host:port
 *   (loopback only) with PR_SET_PDEATHSIG(SIGTERM). */
bool tor_mgr_sync(kdown_tor_t *tor, const kdown_privacy_t *priv);

/* Non-blocking pipe poll. Returns true if state changed. */
bool tor_mgr_poll(kdown_tor_t *tor, bool *just_ready, bool *exited);

/* Stops and synchronously reaps managed Tor child (no-op for external Tor). */
void tor_mgr_stop(kdown_tor_t *tor);

bool tor_mgr_is_starting(const kdown_tor_t *tor);
bool tor_mgr_is_ready(const kdown_tor_t *tor);

#endif /* KDOWN_TOR_H */
