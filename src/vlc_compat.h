#ifndef VLC_COMPAT_H
#define VLC_COMPAT_H

#include <assert.h>

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#endif

#ifndef MODULE_STRING
#define MODULE_STRING "vlcord"
#endif

#ifndef N_
#define N_(str) str
#endif

#ifndef _
#define _(str) str
#endif

#if defined(_WIN32) && !defined(HAVE_POLL)
struct pollfd;
static inline int poll(struct pollfd *fds, unsigned int nfds, int timeout)
{
    return WSAPoll((LPWSAPOLLFD)fds, (ULONG)nfds, timeout);
}
#endif

#endif /* VLC_COMPAT_H */
