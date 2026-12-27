/* Attune, a Q2 Pod card app that moved to Ear Lab: its page only says so. It reads and writes nothing
 * on the card, where Ear Lab copies the profiles from. */
#ifndef ATTUNE_H
#define ATTUNE_H
#include <stddef.h>

#define REQ_MAX 8192   /* Q2SPOT/1: a request at most */
#define REPLY_MAX 1024 /* the page, or an error */

/* Answers Q2SPOT/1 on /tmp/q2-attune.browse.sock (on the host, in $ATTUNE_TMP) until TERM, or ten
 * minutes without a request. Its exit status is the process's: 0 ends run's loop, anything else
 * restarts it. */
int serve_main(void);
/* One request's reply, into out (REPLY_MAX); its length. */
size_t serve_reply(const char *req, size_t len, char *out);

#endif
