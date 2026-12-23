// SPDX-License-Identifier: GPL-2.0-only
/* Only for the bundled ARM32 vpud ABI. Its event_wait treats a spurious
 * pthread_cond_wait return as a new job. Keep the producer's mutex and flag. */
extern int pthread_mutex_lock(void *);
extern int pthread_mutex_unlock(void *);
extern int pthread_cond_wait(void *, void *);
extern long syscall(long, ...);
extern int *__errno(void);
extern long write(int, const void *, unsigned long);

struct event {
	unsigned int cond, mutex;
	unsigned char signalled, pad[3];
	unsigned int flags;
};
static int no_time32;

__attribute__((constructor)) static void check_time32(void)
{
	unsigned int probe = 0;
	/* ARM EABI futex(FUTEX_WAKE_PRIVATE), no actual waiters. */
	if (syscall(240, &probe, 129, 1, 0, 0, 0) == -1 && *__errno() == 38) {
		static const char msg[] =
			"vpud: ARM futex_time32 unavailable, using time64 wait\n";
		no_time32 = 1;
		write(2, msg, sizeof(msg) - 1);
	}
}

int event_wait(struct event *e)
{
	int ret = pthread_mutex_lock(&e->mutex);
	while (!ret && !e->signalled) {
		if (no_time32) {
			const long long delay[2] = { 0, 125000 };
			pthread_mutex_unlock(&e->mutex);
			syscall(407, 1, 0, delay, 0);
			ret = pthread_mutex_lock(&e->mutex);
		} else {
			ret = pthread_cond_wait(&e->cond, &e->mutex);
			if (ret) {
				pthread_mutex_unlock(&e->mutex);
				return ret;
			}
		}
	}
	if (ret)
		return ret;
	if (e->flags & 1)
		e->signalled = 0;
	return pthread_mutex_unlock(&e->mutex);
}

/* The vendor AVC MV page stays shadowed. Notify the kernel at precisely
 * the destination write, after reset and before triggering the decode. */
extern int VPUD_VDEC_fd;
extern int ioctl(int, int, ...);
extern void _exit(int) __attribute__((noreturn));
extern char *getenv(const char *);
extern void *dlopen(const char *, int);
extern void *dlsym(void *, const char *);

int H264_HAL_WriteAVCMV(void *hw, unsigned int reg, unsigned int value)
{
	static int (*original)(void *, unsigned int, unsigned int);

	if (!original) {
		void *handle = dlopen("libvcodecdrv.so", 2);
		if (!handle)
			_exit(121);
		original = dlsym(handle, "H264_HAL_WriteAVCMV");
		if (!original || original == H264_HAL_WriteAVCMV)
			_exit(122);
	}
	if (reg == 0x20c && getenv("CANNON_MV") &&
	    ioctl(VPUD_VDEC_fd, 0x76f0, 0)) {
		static const char msg[] = "vpud: AVC MV setup failed\n";
		write(2, msg, sizeof(msg) - 1);
		_exit(123);
	}
	return original(hw, reg, value);
}

/* Request ordinary MT21 for this test. UFO compressed surfaces require
 * extra metadata planes and a different output path. The vendor callback
 * receives a pointer to picinfo.layout and returns its real status. */
int eVDecDrvSetParam(void *handle, unsigned int op, void *in, void *out)
{
	static int (*original)(void *, unsigned int, void *, void *);

	if (!original) {
		void *lib = dlopen("libvcodecdrv.so", 2);
		if (!lib)
			_exit(121);
		original = dlsym(lib, "eVDecDrvSetParam");
		if (!original || original == eVDecDrvSetParam)
			_exit(122);
	}
	if (op == 0x13 && in && getenv("CANNON_MV"))
		*(unsigned int *)in &= ~7U;
	return original(handle, op, in, out);
}
