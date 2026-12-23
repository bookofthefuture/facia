/*
 * ve_lock: share the Cedar video engine between processes.
 *
 * facia-aa (Android Auto's H.264 decoder) and facia-cam (the dashcam's H.264 encoder) are separate
 * processes on one video engine. libVE (binary only) was written for one process: its lock is a
 * pthread mutex, it resets the whole engine when a codec starts, and it switches the engine's clock
 * off when one is released. Run side by side, Android Auto's picture went green (2026-12-22): the
 * encoder's start-up reset wiped top-level settings that the decoder writes only once, its next
 * frame timed out, and the decoder reset itself and lost the stream headers that Android Auto sends
 * only at the start.
 *
 * Every user of the engine gets libVE's function table from GetVeOpsS() (libvideoengine for the
 * decoders, libvencoder for the encoder, libMemAdapter). Linked into a program with -rdynamic,
 * this file's GetVeOpsS comes first; the copy of the table it hands out:
 *  - holds a process-shared lock (in /tmp/cedar-ve.lock, shared through the userland chroot) as
 *    well as libVE's own around lock/unlock and init/release, so only one process drives the
 *    engine at a time;
 *  - saves this process's top-level settings (0xb0, 0xb4, 0xc4, 0xc8, 0xec) when it lets go of
 *    the engine, and puts them back if another process changed them in between.
 * Also exported, ioctl() sees libVE's calls to the driver (through its PLT) and drops "clock off"
 * while another process is using the engine.
 *
 * Test bench: cedar-play decodes a file through the same path as facia-aa; touch /tmp/cedar-dump (in
 * the chroot) and cedar_video saves the next decoded picture as /tmp/cedar-frame.pgm.
 */
#define _GNU_SOURCE
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <signal.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <unistd.h>

#include <cedarc/veInterface.h>

#define LOCK_FILE "/tmp/cedar-ve.lock"
#define NTYPES 8
#define MAXUSERS 8

/* The lock is a robust, process-shared pthread mutex in a small shared file (this kernel has no
 * flock: CONFIG_FILE_LOCKING is off). Robust: if a process dies holding it, the next one to take it
 * gets EOWNERDEAD and carries on. A recursive mutex inside each process lets libVE nest. */
struct shared {
	pthread_mutex_t m;
	volatile int ready;
	volatile pid_t users[MAXUSERS];	/* processes using the engine, under m */
	volatile pid_t last;		/* the last process to hold the engine, under m */
};

static pthread_mutex_t mu = PTHREAD_RECURSIVE_MUTEX_INITIALIZER_NP;
static struct shared *sh;
static int depth, failed;

static struct shared *shared_open(void)
{
	int fd, creator = 1;
	struct shared *p;

	fd = open(LOCK_FILE, O_RDWR | O_CREAT | O_EXCL | O_CLOEXEC, 0666);
	if (fd < 0) {
		creator = 0;
		fd = open(LOCK_FILE, O_RDWR | O_CLOEXEC);
	}
	if (fd < 0)
		return NULL;
	if ((creator || lseek(fd, 0, SEEK_END) < (off_t)sizeof(struct shared)) &&
	    ftruncate(fd, sizeof(struct shared)) < 0) {
		close(fd);
		return NULL;
	}
	p = mmap(NULL, sizeof(struct shared), PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
	close(fd);
	if (p == MAP_FAILED)
		return NULL;
	if (creator) {
		pthread_mutexattr_t a;
		pthread_mutexattr_init(&a);
		pthread_mutexattr_setpshared(&a, PTHREAD_PROCESS_SHARED);
		pthread_mutexattr_setrobust(&a, PTHREAD_MUTEX_ROBUST);
		pthread_mutex_init(&p->m, &a);
		__sync_synchronize();
		p->ready = 1;
	} else {
		for (int i = 0; i < 200 && !p->ready; i++)	/* the creator is a moment away */
			usleep(5000);
		if (!p->ready) {
			munmap(p, sizeof(struct shared));
			return NULL;
		}
	}
	return p;
}

static void xlock(void)
{
	pthread_mutex_lock(&mu);
	if (depth++ == 0) {
		if (!sh && !failed && !(sh = shared_open())) {
			failed = 1;
			fprintf(stderr, "ve_lock: can't open " LOCK_FILE ": the engine is not shared safely\n");
		}
		if (sh && pthread_mutex_lock(&sh->m) == EOWNERDEAD) {
			fprintf(stderr, "ve_lock: the last holder died; carrying on\n");
			pthread_mutex_consistent(&sh->m);
		}
	}
}

static void xunlock(void)
{
	if (--depth == 0 && sh)
		pthread_mutex_unlock(&sh->m);
	pthread_mutex_unlock(&mu);
}

/* ---------- processes using the engine ---------- */

static void users_update(int add)
{
	pid_t me = getpid();
	xlock();
	if (sh)
		for (int i = 0; i < MAXUSERS; i++) {
			if (add && (sh->users[i] == 0 || (sh->users[i] != me && kill(sh->users[i], 0) < 0))) {
				sh->users[i] = me;
				break;
			}
			if (!add && sh->users[i] == me)
				sh->users[i] = 0;
		}
	xunlock();
}

static void users_drop(void)
{
	users_update(0);
}

/* Another live process using the engine? Call with the lock held. */
static int others_active(void)
{
	pid_t me = getpid();
	if (!sh)
		return 0;
	for (int i = 0; i < MAXUSERS; i++) {
		pid_t p = sh->users[i];
		if (p && p != me) {
			if (kill(p, 0) == 0)
				return 1;
			sh->users[i] = 0;	/* died without cleaning up */
		}
	}
	return 0;
}

/* ---------- libVE's driver calls ---------- */

#define VE_IOCTL_DISABLE 0x106	/* IOCTL_DISABLE_VE: the engine's clock off */

static int is_cedar_fd(int fd)
{
	static int cedar_fd = -2;
	char path[64], link[64];
	ssize_t n;

	if (fd == cedar_fd)
		return 1;
	snprintf(path, sizeof(path), "/proc/self/fd/%d", fd);
	n = readlink(path, link, sizeof(link) - 1);
	if (n <= 0)
		return 0;
	link[n] = 0;
	if (strstr(link, "cedar_dev")) {
		cedar_fd = fd;
		return 1;
	}
	return 0;
}

int ioctl(int fd, unsigned long req, ...)
{
	static int (*real_ioctl)(int, unsigned long, ...);
	va_list ap;
	void *arg;
	int ret;

	va_start(ap, req);
	arg = va_arg(ap, void *);
	va_end(ap);
	if (!real_ioctl)
		real_ioctl = (int (*)(int, unsigned long, ...))dlsym(RTLD_NEXT, "ioctl");
	if (req == VE_IOCTL_DISABLE && is_cedar_fd(fd)) {
		xlock();
		ret = others_active() ? 0 : real_ioctl(fd, req, arg);
		xunlock();
		return ret;
	}
	return real_ioctl(fd, req, arg);
}

/* ---------- the function table ---------- */

/* libVE's table layout depends on a build option (CEDARC_DEBUG adds slots in the middle), so it's
 * copied as raw slots, more than either layout has; only the first four, the same in both, change:
 * init, release, lock, unlock. */
#define SLOTS 48

typedef void *(*init_fn)(VeConfig *);
typedef void (*release_fn)(void *);
typedef int (*lock_fn)(void *);

static void *wrapped[NTYPES][SLOTS];
static int have[NTYPES], registered;
static init_fn real_init;
static release_fn real_release;
static lock_fn real_lock, real_unlock;
static pthread_mutex_t table_mu = PTHREAD_MUTEX_INITIALIZER;

/* Top-level (VETOP) settings that a codec writes once, at start-up, and that a reset of the whole
 * engine (libVE does one whenever a codec starts) clears: this process's values, as it last left
 * the engine. */
static const int keep[] = { 0xb0, 0xb4, 0xc4, 0xc8, 0xec };
#define NKEEP (sizeof(keep) / sizeof(keep[0]))
static uint32_t saved[NKEEP];
static int have_saved;

static volatile uint32_t *top_regs(void *p)
{
	static void *(*get)(void *, int);
	if (!get)
		get = (void *(*)(void *, int))dlsym(RTLD_DEFAULT, "VeGetGroupRegAddr");
	return get ? (volatile uint32_t *)get(p, 0) : NULL;
}

static void *w_init(VeConfig *c)
{
	void *p;
	xlock();
	p = real_init(c);
	xunlock();
	return p;
}

static void w_release(void *p)
{
	xlock();
	real_release(p);
	xunlock();
}

static int w_lock(void *p)
{
	int ret = real_lock(p);	/* libVE's own mutex first, then the cross-process lock */
	volatile uint32_t *r;

	xlock();
	if (depth == 1 && sh && sh->last != getpid() && have_saved && (r = top_regs(p))) {
		static int logged;
		for (unsigned k = 0; k < NKEEP; k++)
			if (r[keep[k] / 4] != saved[k]) {
				if (logged++ < 3)
					fprintf(stderr, "ve_lock: put back %02x (%08x, was %08x)\n", keep[k],
						saved[k], r[keep[k] / 4]);
				r[keep[k] / 4] = saved[k];
			}
	}
	return ret;
}

static int w_unlock(void *p)
{
	volatile uint32_t *r;
	if (depth == 1 && (r = top_regs(p))) {
		for (unsigned k = 0; k < NKEEP; k++)
			saved[k] = r[keep[k] / 4];
		have_saved = 1;
		if (sh)
			sh->last = getpid();
	}
	xunlock();
	return real_unlock(p);
}

VeOpsS *GetVeOpsS(int type)
{
	static VeOpsS *(*next)(int);
	VeOpsS *t;

	if (!next)
		next = (VeOpsS *(*)(int))dlsym(RTLD_NEXT, "GetVeOpsS");
	if (!next)
		return NULL;
	t = next(type);
	if (!t || type < 0 || type >= NTYPES)
		return t;
	pthread_mutex_lock(&table_mu);
	if (!have[type]) {
		memcpy(wrapped[type], t, sizeof(wrapped[type]));
		if (!real_init) {	/* every type shares libVE's functions */
			real_init = t->init;
			real_release = t->release;
			real_lock = t->lock;
			real_unlock = t->unlock;
		}
		wrapped[type][0] = (void *)w_init;
		wrapped[type][1] = (void *)w_release;
		wrapped[type][2] = (void *)w_lock;
		wrapped[type][3] = (void *)w_unlock;
		have[type] = 1;
		if (!registered) {
			registered = 1;
			users_update(1);
			atexit(users_drop);
		}
		fprintf(stderr, "ve_lock: engine type %d shared through " LOCK_FILE "\n", type);
	}
	pthread_mutex_unlock(&table_mu);
	return (VeOpsS *)wrapped[type];
}
