// SPDX-License-Identifier: GPL-2.0-only
// Test adapter for the Cannon Android MNL ABI. No direct device access.
extern int mtk_gps_mnl_run(void *, void *), socketpair(int, int, int, int *),
    dprintf(int, const char *, ...), sleep(int), read(int, void *, int),
    pthread_create(unsigned long *, void *, void *(*)(void *), void *);
extern void _exit(int);
_Alignas(8) static unsigned char a[116], b[1076];
static int fd[2];
int ioctl(int f, int op, void *arg) {

  if (f != fd[0])
    return -1;
  if (op == 7 || op == 8) {
    *(unsigned *)arg = 0x8a00;
    return 0;
  }
  return op == 9 ? 0 : -1;
}
static void *run(void *p) {
  int rc = mtk_gps_mnl_run(a, b);
  dprintf(2, "result %d\n", rc);
  return 0;
}
static int sink(void) { return 0; }
extern int mtk_gps_sys_function_register(void *);
static int output(const char *p, unsigned n) {
  if (n > 4096)
    return 0;
  for (unsigned i = 0; i + 5 < n; i++)
    if (p[i] == 36 && p[i + 1] == 71)
      dprintf(2, "NMEA candidate\n");
  return 0;
}
void _start(void) {
  unsigned long t;
  if (socketpair(1, 1, 0, fd))
    _exit(2);
  *(unsigned *)(a + 0x34) = 0xffff6853;
  *(unsigned *)(a + 0x38) = 0;
  *(unsigned *)(a + 0x2c) = 0x220;
  a[0] = 1;
  b[4] = 1;
  __builtin_memcpy(b + 0xfd, "UseCallback", 12);
  *(int *)(b + 640) = fd[0];
  *(int *)(b + 644) = -1;
  dprintf(2, "fd %d\n", fd[0]);
  static void *callbacks[64];
  for (int j = 0; j < 64; j++)
    callbacks[j] = sink;
  callbacks[1] = output;
  callbacks[12] = output;
  mtk_gps_sys_function_register(callbacks);
  extern int mtk_gps_get_mnl_info(void *);
  static char info[256];
  mtk_gps_get_mnl_info(info);
  pthread_create(&t, 0, run, 0);
  unsigned char x[8192];
  extern int recv(int, void *, int, int);
  extern long write(int, const void *, unsigned long);
  struct {
    int f;
    short events, revents;
  } pf[2] = {{0, 1, 0}, {fd[1], 1, 0}};
  extern int poll(void *, unsigned long, int);
  while (poll(pf, 2, 4000) > 0) {
    for (int i = 0; i < 2; i++)
      if (pf[i].revents) {
        int n = read(pf[i].f, x, sizeof x), dst = i ? 1 : fd[1];
        if (n <= 0)
          _exit(0);
        for (int j = 0; j < n;) {
          int z = write(dst, x + j, n - j);
          if (z <= 0)
            _exit(7);
          j += z;
        }
      }
  }
  _exit(0);
}
int property_get(const char *k, char *v, const char *d) {
  int i = 0;
  while (d && d[i] && i < 91) {
    v[i] = d[i];
    i++;
  }
  v[i] = 0;
  return i;
}
int mtk_gps_sys_nmea_output_to_app_print(const char *fmt, ...) { return 0; }
int pthread_getschedparam(unsigned long t, int *p, void *s) { return 3; }
int pthread_setschedparam(unsigned long t, int p, void *s) { return 3; }
