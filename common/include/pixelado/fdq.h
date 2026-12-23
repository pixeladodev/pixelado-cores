/* The file descriptors that ride on a channel's stream (SCM_RIGHTS), kept until the line they belong to is read.
 * Party sends a line with its fd on the line's first byte; a stream socket delivers that fd with the call that
 * returns that byte. That call may return earlier lines as well (Linux joins plain data that was waiting with the
 * message that has the fd, and stops after it), so what is known is the stretch of the stream the fd came with: the
 * line it belongs to starts inside it. Only a line that wants an fd asks for one (pxfdq_take); an fd whose stretch
 * has been read without one asking is closed.
 *
 * Use pxfdq_recv in place of recv(), keep the px_rx's pos equal to fed (both start at 0 on a new channel), and call
 * pxfdq_clear when the channel closes or resets. Every fd is close-on-exec. At most PXFDQ_MAX are kept; the rest is
 * closed at once. C99 and POSIX; no allocation. Not thread-safe: the channel's reader owns it. */
#ifndef PIXELADO_FDQ_H
#define PIXELADO_FDQ_H

#include <stddef.h>
#include <stdint.h>
#include <sys/types.h>

#ifdef __cplusplus
extern "C" {
#endif

#define PXFDQ_MAX 4

typedef struct pxfdq {
    int fd[PXFDQ_MAX];
    size_t at[PXFDQ_MAX];   /* the stretch of the stream the fd arrived with: from at... */
    size_t end[PXFDQ_MAX];  /* ...to just before end */
    int n;
    size_t fed;             /* bytes received through pxfdq_recv so far */
    int dropped;            /* fds closed for want of room or a truncated control message */
} pxfdq;

/* recv() with the fds: at most cap bytes into buf (MSG_DONTWAIT, plus flags). Returns what recvmsg returned (bytes, 0
 * for the end, -1 with errno). Any fd is queued, closed if the queue is full. */
ssize_t pxfdq_recv(pxfdq *q, int sock, void *buf, size_t cap, int flags);
/* a line that starts at offset start has been read. want 1: it carries an fd; the oldest one whose stretch holds start
 * is taken out (1; *fd set), 0 when there is none. want 0: never takes one. Either way the fds whose stretch ends at
 * or before start belong to no line any more: closed */
int pxfdq_take(pxfdq *q, size_t start, int want, int *fd);
/* closes every fd queued (the channel closes or resets) */
void pxfdq_clear(pxfdq *q);
int pxfdq_count(const pxfdq *q);

#ifdef __cplusplus
}
#endif
#endif /* PIXELADO_FDQ_H */
