#pragma once
/* Pipes are an in-process devoptab on the Switch: libnx's poll() and
 * fcntl() only know sockets, so pipe ends answer these directly. */
int port_pipe_is(int fd);
/* Android event bits: 1 in, 4 out, 8 err, 16 hup. Returns -1 if fd is no pipe. */
int port_pipe_ready(int fd,int events);
/* F_GETFL / F_SETFL on a pipe end; returns -2 if fd is no pipe. */
int port_pipe_getfl(int fd);
int port_pipe_setfl(int fd,int nonblock);
