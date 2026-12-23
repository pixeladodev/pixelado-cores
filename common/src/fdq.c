/* See pixelado/fdq.h. */
#include "pixelado/fdq.h"

#include <errno.h>
#include <fcntl.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/uio.h>
#include <unistd.h>

#ifndef MSG_CMSG_CLOEXEC
#define MSG_CMSG_CLOEXEC 0
#endif
#ifndef MSG_CTRUNC
#define MSG_CTRUNC 0
#endif

static void put_cloexec(int fd)
{
    if (!MSG_CMSG_CLOEXEC) {   /* (macOS: no flag for recvmsg; set after the fact, as early as it is seen) */
        const int f = fcntl(fd, F_GETFD);
        if (f >= 0) fcntl(fd, F_SETFD, f | FD_CLOEXEC);
    }
}

ssize_t pxfdq_recv(pxfdq *q, int sock, void *buf, size_t cap, int flags)
{
    union {
        char b[CMSG_SPACE(PXFDQ_MAX * sizeof(int))];
        struct cmsghdr align;
    } cm;
    struct iovec io;
    struct msghdr mh;
    struct cmsghdr *c;
    ssize_t k;
    memset(&cm, 0, sizeof cm);
    memset(&mh, 0, sizeof mh);
    io.iov_base = buf;
    io.iov_len = cap;
    mh.msg_iov = &io;
    mh.msg_iovlen = 1;
    mh.msg_control = cm.b;
    mh.msg_controllen = sizeof cm.b;
    k = recvmsg(sock, &mh, flags | MSG_DONTWAIT | MSG_CMSG_CLOEXEC);
    if (k < 0) return k;
    if (mh.msg_flags & MSG_CTRUNC) q->dropped++;
    for (c = CMSG_FIRSTHDR(&mh); c; c = CMSG_NXTHDR(&mh, c)) {
        if (c->cmsg_level != SOL_SOCKET || c->cmsg_type != SCM_RIGHTS) continue;
        const size_t nfd = (c->cmsg_len - CMSG_LEN(0)) / sizeof(int);
        size_t i;
        for (i = 0; i < nfd; i++) {
            int fd;
            memcpy(&fd, (char *)CMSG_DATA(c) + i * sizeof(int), sizeof fd);
            put_cloexec(fd);
            if (q->n >= PXFDQ_MAX) {
                close(fd);
                q->dropped++;
                continue;
            }
            q->fd[q->n] = fd;
            q->at[q->n] = q->fed;
            q->end[q->n] = q->fed + (size_t)k;
            q->n++;
        }
    }
    if (k > 0) q->fed += (size_t)k;
    return k;
}

static void drop_at(pxfdq *q, int i)
{
    const size_t rest = (size_t)(q->n - i - 1);
    memmove(&q->fd[i], &q->fd[i + 1], rest * sizeof q->fd[0]);
    memmove(&q->at[i], &q->at[i + 1], rest * sizeof q->at[0]);
    memmove(&q->end[i], &q->end[i + 1], rest * sizeof q->end[0]);
    q->n--;
}

int pxfdq_take(pxfdq *q, size_t start, int want, int *fd)
{
    int i;
    for (i = 0; i < q->n;) {   /* what came wholly before this line belongs to lines already read */
        if (q->end[i] <= start) {
            close(q->fd[i]);
            q->dropped++;
            drop_at(q, i);
        } else
            i++;
    }
    if (!want) return 0;
    for (i = 0; i < q->n; i++) {
        if (q->at[i] <= start) {
            *fd = q->fd[i];
            drop_at(q, i);
            return 1;
        }
    }
    return 0;
}

void pxfdq_clear(pxfdq *q)
{
    int i;
    for (i = 0; i < q->n; i++) close(q->fd[i]);
    q->n = 0;
}

int pxfdq_count(const pxfdq *q) { return q->n; }
