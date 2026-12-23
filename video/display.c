// SPDX-License-Identifier: GPL-2.0-only
/* Single trusted session. stdin is a private SOCK_SEQPACKET socket. */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>
#include <wayland-client.h>
#include "xdg-shell.h"
#include "linux-dmabuf-v1.h"

#define NV12 0x3231564eU
static struct wl_display *d;
static struct wl_compositor *comp;
static struct xdg_wm_base *wm;
static struct zwp_linux_dmabuf_v1 *dma;
static int linear, configured, closed, released, submitted;

static void global(void *p, struct wl_registry *r, uint32_t id, const char *name, uint32_t ver)
{
	if (!strcmp(name, "wl_compositor"))
		comp = wl_registry_bind(r, id, &wl_compositor_interface, 1);
	if (!strcmp(name, "xdg_wm_base"))
		wm = wl_registry_bind(r, id, &xdg_wm_base_interface, 1);
	if (!strcmp(name, "zwp_linux_dmabuf_v1") && ver >= 3)
		dma = wl_registry_bind(r, id, &zwp_linux_dmabuf_v1_interface, 3);
}
static void removed(void *p, struct wl_registry *r, uint32_t id) {}
static void ping(void *p, struct xdg_wm_base *w, uint32_t s) { xdg_wm_base_pong(w, s); }
static void format(void *p, struct zwp_linux_dmabuf_v1 *b, uint32_t f) {}
static void modifier(void *p, struct zwp_linux_dmabuf_v1 *b, uint32_t f, uint32_t hi, uint32_t lo)
{
	if (f == NV12 && !hi && !lo)
		linear = 1;
}
static void configure(void *p, struct xdg_surface *x, uint32_t serial)
{
	xdg_surface_ack_configure(x, serial);
	configured = 1;
}
static void resize(void *p, struct xdg_toplevel *t, int32_t w, int32_t h, struct wl_array *a) {}
static void close_window(void *p, struct xdg_toplevel *t) { closed = 1; }
static void release(void *p, struct wl_buffer *b)
{
	*(int *)p = 1;
	wl_buffer_destroy(b);
	released++;
}
static const struct wl_registry_listener registry_ops = { global, removed };
static const struct xdg_wm_base_listener wm_ops = { ping };
static const struct xdg_surface_listener surface_ops = { configure };
static const struct xdg_toplevel_listener top_ops = { resize, close_window };
static const struct zwp_linux_dmabuf_v1_listener dma_ops = { format, modifier };
static const struct wl_buffer_listener buffer_ops = { release };

static int receive(void)
{
	char tag;
	struct iovec io = { &tag, 1 };
	union { struct cmsghdr align; char data[CMSG_SPACE(sizeof(int))]; } control;
	struct msghdr msg = { .msg_iov = &io, .msg_iovlen = 1,
		.msg_control = control.data, .msg_controllen = sizeof(control.data) };
	if (recvmsg(0, &msg, MSG_CMSG_CLOEXEC) != 1 || tag != 'F' || msg.msg_flags & MSG_CTRUNC)
		return -1;
	struct cmsghdr *c = CMSG_FIRSTHDR(&msg);
	if (!c || c->cmsg_level != SOL_SOCKET || c->cmsg_type != SCM_RIGHTS ||
	    c->cmsg_len != CMSG_LEN(sizeof(int)))
		return -1;
	int fd;
	memcpy(&fd, CMSG_DATA(c), sizeof(fd));
	return fd;
}
int main(int argc, char **argv)
{
	if (argc != 6 || !getuid())
		return 2;
	int w = atoi(argv[1]), h = atoi(argv[2]), n = atoi(argv[3]);
	long num = atol(argv[4]), den = atol(argv[5]);
	if (w < 1 || w > 3840 || h < 1 || h > 2160 || n < 1 || n > 432000 ||
	    num < 1 || num > 1001 || den < 1 || den > 60000)
		return 2;
	alarm(12);
	d = wl_display_connect(NULL);
	if (!d)
		return 3;
	struct wl_registry *r = wl_display_get_registry(d);
	wl_registry_add_listener(r, &registry_ops, NULL);
	if (wl_display_roundtrip(d) < 0 || !comp || !wm || !dma)
		return 4;
	xdg_wm_base_add_listener(wm, &wm_ops, NULL);
	zwp_linux_dmabuf_v1_add_listener(dma, &dma_ops, NULL);
	if (wl_display_roundtrip(d) < 0 || !linear)
		return 5;
	struct wl_surface *s = wl_compositor_create_surface(comp);
	struct xdg_surface *x = xdg_wm_base_get_xdg_surface(wm, s);
	xdg_surface_add_listener(x, &surface_ops, NULL);
	struct xdg_toplevel *t = xdg_surface_get_toplevel(x);
	xdg_toplevel_add_listener(t, &top_ops, NULL);
	xdg_toplevel_set_title(t, "Cannon VDEC");
	wl_surface_commit(s);
	while (!configured)
		if (wl_display_dispatch(d) < 0 || closed)
			return 6;
	int done[2] = {0};
	struct timespec start;
	for (int i = 0; i <= n; i++) {
		struct wl_buffer *buf = NULL;
		if (i < n) {
			int fd = receive();
			if (fd < 0)
				return 7;
			struct zwp_linux_buffer_params_v1 *p = zwp_linux_dmabuf_v1_create_params(dma);
			zwp_linux_buffer_params_v1_add(p, fd, 0, 0, w, 0, 0);
			zwp_linux_buffer_params_v1_add(p, fd, 1, w*h, w, 0, 0);
			buf = zwp_linux_buffer_params_v1_create_immed(p, w, h, NV12, 0);
			zwp_linux_buffer_params_v1_destroy(p);
			close(fd);
			done[i % 2] = 0;
			wl_buffer_add_listener(buf, &buffer_ops, &done[i % 2]);
			submitted++;
		}
		if (!i)
			clock_gettime(CLOCK_MONOTONIC, &start);
		int64_t ns = start.tv_nsec + (int64_t)i * num * 1000000000 / den;
		struct timespec target = { start.tv_sec + ns / 1000000000, ns % 1000000000 };
		clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &target, NULL);
		wl_surface_attach(s, buf, 0, 0);
		wl_surface_damage(s, 0, 0, w, h);
		wl_surface_commit(s);
		if (wl_display_roundtrip(d) < 0 || closed)
			return 8;
		while (i && !done[(i-1) % 2])
			if (wl_display_dispatch(d) < 0 || closed)
				return 9;
		alarm(12);
		if (send(0, "K", 1, MSG_NOSIGNAL) != 1)
			return 10;
	}
	fprintf(stderr, "Wayland NV12 submitted=%d released=%d\n", submitted, released);
	xdg_toplevel_destroy(t);
	xdg_surface_destroy(x);
	wl_surface_destroy(s);
	wl_display_flush(d);
	wl_display_disconnect(d);
	return released != n;
}
