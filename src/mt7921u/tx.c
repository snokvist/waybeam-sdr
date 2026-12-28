// SPDX-License-Identifier: BSD-3-Clause-Clear
/* mediatek/driver/sdr_tx.c for a program: what it uses of the kernel, in as much as it uses it, and the calls of tx.h. */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <limits.h>
#include <linux/futex.h>
#include <sched.h>
#include <signal.h>
#include <sys/prctl.h>
#include <sys/syscall.h>
#include <time.h>
#include <unistd.h>

#include "tx.h"
#include "kernel/sdr_fw.h"

/* ---- numbers ---- */
typedef unsigned int uint;
typedef u32 dma_addr_t;
#define SZ_256K 0x40000
#define SZ_1M 0x100000
#define S64_MAX INT64_MAX
#define HZ 1000 /* user_jiffies() counts ms */
#define NSEC_PER_MSEC 1000000LL
#define time_before(a, b) time_after(b, a)
#define GENMASK(h, l) ((~0u << (l)) & (~0u >> (31 - (h))))
#define FIELD_PREP(mask, v) (((u32)(v) << __builtin_ctz(mask)) & (mask))
#define FIELD_GET(mask, v) (((u32)(v) & (mask)) >> __builtin_ctz(mask))
#define min(a, b) ({ __auto_type a_ = (a); __auto_type b_ = (b); a_ < b_ ? a_ : b_; })
#define max(a, b) ({ __auto_type a_ = (a); __auto_type b_ = (b); a_ > b_ ? a_ : b_; })
#define min_t(t, a, b) ({ t a_ = (a), b_ = (b); a_ < b_ ? a_ : b_; })
#define max_t(t, a, b) ({ t a_ = (a), b_ = (b); a_ > b_ ? a_ : b_; })
#define min3(a, b, c) ({ __auto_type c_ = (c); __auto_type d_ = min(a, b); c_ < d_ ? c_ : d_; })
#define clamp(v, lo, hi) ({ __auto_type v_ = (v); __typeof__(v_) lo_ = (lo), hi_ = (hi); v_ < lo_ ? lo_ : v_ > hi_ ? hi_ : v_; })
#define round_down(x, n) ((x) & ~((__typeof__(x))(n) - 1)) /* n: a power of two */
#define round_up(x, n) round_down((x) + (n) - 1, n)
#define roundup(x, n) (((x) + (n) - 1) / (n) * (n))
#define DIV_ROUND_UP(a, b) (((a) + (b) - 1) / (b))
#define div64_s64(a, b) ((s64)(a) / (s64)(b))
static inline u64 div_u64_rem(u64 a, u32 b, u32 *rem) { *rem = a % b; return a / b; }
#define lower_32_bits(x) ((u32)(x))
#define BUILD_BUG_ON(x) _Static_assert(!(x), #x)
#define container_of(p, t, m) ((t *)((char *)(p) - offsetof(t, m)))

/* ---- time ---- */
static ktime_t ns_of(clockid_t c)
{
	struct timespec t;

	clock_gettime(c, &t);
	return t.tv_sec * 1000000000LL + t.tv_nsec;
}
#define ktime_get() ns_of(CLOCK_MONOTONIC)
#define ktime_get_raw_ns() ns_of(CLOCK_MONOTONIC_RAW)
#define ktime_to_ns(t) (t)
#define ktime_add_ms(t, ms) ((t) + (ms) * NSEC_PER_MSEC)
#define ktime_add_ns(t, ns) ((t) + (s64)(ns))
#define ktime_sub(a, b) ((a) - (b))
#define ktime_us_delta(a, b) (((a) - (b)) / 1000)
#define ktime_before(a, b) ((a) < (b))
#define ktime_after(a, b) ((a) > (b))
#define us_to_ktime(us) ((ktime_t)(us) * 1000)
#define set_current_state(x) do { } while (0)
#define HRTIMER_MODE_ABS 0
static void schedule_hrtimeout(const ktime_t *until, int mode)
{
	const struct timespec t = { *until / 1000000000LL, *until % 1000000000LL };

	(void)mode;
	while (clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &t, NULL) == EINTR)
		;
}
static void cpu_relax(void)
{
#if defined(__x86_64__) || defined(__i386__)
	__builtin_ia32_pause();
#endif
}
static void udelay(unsigned int us)
{
	const ktime_t end = ktime_get() + us * 1000LL;

	while (ktime_get() < end)
		cpu_relax();
}

/* ---- waiting: no lock, so a waiter that is held up never holds up the feeder's thread ---- */
#define DECLARE_WAIT_QUEUE_HEAD(n) wait_queue_head_t n
static long futex_wait(u32 *at, u32 is, s64 ns) /* ns < 0: no limit */
{
	/* The system call's own type: struct timespec may have 64-bit times on a 32-bit machine. Always with a limit (the callers look again): only then
	 * does a signal end it whatever its handler was set with, as it ends the module's waits */
	const long t[2] = { ns < 0 ? 1 : ns / 1000000000LL, ns < 0 ? 0 : ns % 1000000000LL };

	return syscall(SYS_futex, at, FUTEX_WAIT_PRIVATE, is, t, NULL, 0) < 0 ? -errno : 0;
}
static void wake_up(wait_queue_head_t *q)
{
	__atomic_add_fetch(&q->seq, 1, __ATOMIC_SEQ_CST);
	syscall(SYS_futex, &q->seq, FUTEX_WAKE_PRIVATE, INT_MAX, NULL, NULL, 0);
}
#define wake_up_interruptible(q) wake_up(q)
/* 0, or -EINTR after a signal. END: ktime_get() to give up at (-ETIMEDOUT), 0: never */
#define WAIT_(wq, cond, end) ({										\
	const ktime_t end_ = (end);									\
	int r_ = 0;											\
	for (;;) {											\
		const u32 seq_ = __atomic_load_n(&(wq).seq, __ATOMIC_SEQ_CST);				\
		if (cond)										\
			break;										\
		const s64 left_ = end_ ? end_ - ktime_get() : -1;					\
		if (end_ && left_ <= 0) {								\
			r_ = -ETIMEDOUT;								\
			break;										\
		}											\
		if (futex_wait(&(wq).seq, seq_, left_) == -EINTR) {					\
			r_ = -EINTR;									\
			break;										\
		}											\
	}												\
	r_; })
#define wait_event_interruptible(wq, cond) WAIT_(wq, cond, 0)
#define wait_event_interruptible_hrtimeout(wq, cond, t) ((void)WAIT_(wq, cond, ktime_get() + (t)))
#define wait_event(wq, cond) do { } while (WAIT_(wq, cond, 0) == -EINTR)

/* ---- the feeder's thread: made at once, it runs from wake_up_process() on ---- */
struct task_struct {
	pthread_t t;
	int (*fn)(void *arg);
	void *arg;
	u32 ready;	/* it has its priority */
	u32 go;		/* 1: run, 2: end without having run */
};
static void *task_main(void *p)
{
	struct task_struct *k = p;

	prctl(PR_SET_NAME, "sdr_tx");
	prctl(PR_SET_TIMERSLACK, 1000UL); /* (50 us otherwise, at normal priority) */
	user_tx_thread();
	__atomic_store_n(&k->ready, 1, __ATOMIC_RELEASE);
	syscall(SYS_futex, &k->ready, FUTEX_WAKE_PRIVATE, 1, NULL, NULL, 0);
	while (!__atomic_load_n(&k->go, __ATOMIC_ACQUIRE))
		futex_wait(&k->go, 0, -1);
	if (k->go == 1)
		k->fn(k->arg);
	return NULL;
}
static void task_go(struct task_struct *k, u32 go)
{
	__atomic_store_n(&k->go, go, __ATOMIC_RELEASE);
	syscall(SYS_futex, &k->go, FUTEX_WAKE_PRIVATE, 1, NULL, NULL, 0);
}
static struct task_struct *kthread_create(int (*fn)(void *), void *arg, const char *name)
{
	struct task_struct *k = calloc(1, sizeof(*k));
	sigset_t all, old;
	int ret;

	(void)name;
	if (!k)
		return NULL;
	k->fn = fn;
	k->arg = arg;
	sigfillset(&all); /* signals are for the program's own threads */
	pthread_sigmask(SIG_SETMASK, &all, &old);
	ret = pthread_create(&k->t, NULL, task_main, k);
	pthread_sigmask(SIG_SETMASK, &old, NULL);
	if (ret) {
		free(k);
		return NULL;
	}
	while (!__atomic_load_n(&k->ready, __ATOMIC_ACQUIRE)) /* or the first samples might be played before it runs at all */
		futex_wait(&k->ready, 0, -1);
	return k;
}
#define IS_ERR(t) (!(t))
#define PTR_ERR(t) (-ENOMEM)
#define get_task_struct(t) (t)
#define sched_set_fifo(t) do { } while (0) /* (user_tx_thread()) */
#define wake_up_process(k) task_go(k, 1)
static void kthread_stop_put(struct task_struct *k)
{
	pthread_join(k->t, NULL);
	free(k);
}
static void kthread_stop(struct task_struct *k) /* one that has not run */
{
	task_go(k, 2);
	kthread_stop_put(k);
}
struct cpumask { int unused; }; /* a thread runs where the one that made it may */
#define cpumask_copy(to, from) ((void)(to))
#define set_cpus_allowed_ptr(who, cpus) ((void)(cpus))
#define raw_smp_processor_id() sched_getcpu()

/* ---- the queue, one thread at a time ---- */
#define MT_DMA_CTL_SD_LEN1 GENMASK(13, 0)
#define MT_DMA_CTL_LAST_SEC1 BIT(14)
#define MT_DMA_CTL_SD_LEN0 GENMASK(29, 16)
#define MT_DMA_CTL_LAST_SEC0 BIT(30)
#define spin_lock_bh(l) do { } while (0)
#define spin_unlock_bh(l) do { } while (0)
#define readl(reg) mt76_rr(NULL, (u32)(uintptr_t)(reg))
#define writel(v, reg) mt76_wr(NULL, (u32)(uintptr_t)(reg), v)
static void wmb(void) /* memory the chip reads, before the register write that tells it to */
{
#if defined(__aarch64__) || (defined(__ARM_ARCH) && __ARM_ARCH >= 7)
	__asm__ __volatile__("dmb osh" ::: "memory");
#else
	__sync_synchronize();
#endif
}
#define GFP_KERNEL 0
static struct {
	struct mt76_queue q;
	struct mt76_queue_entry entry[256];
	void *buf;
	u32 iova;
	size_t size;
} user_q;
static void *dma_alloc_coherent(void *d, size_t len, dma_addr_t *dma, int flags)
{
	(void)d, (void)flags;
	*dma = user_q.iova;
	return len <= user_q.size ? user_q.buf : NULL;
}
#define dma_free_coherent(d, len, p, dma) ((void)(p))
static void user_cleanup(struct mt76_dev *d, struct mt76_queue *q, bool flush) /* what the chip has taken */
{
	const u32 idx = readl(&q->regs->dma_idx), n = (idx + q->ndesc - q->tail) % q->ndesc;

	(void)d, (void)flush;
	if ((int)n <= q->queued) {
		q->tail = idx;
		q->queued -= n;
	}
}
static const struct mt76_queue_ops user_queue_ops = { user_cleanup };

/* ---- the rest ---- */
struct file { void *private_data; };
static unsigned long copy_from_user(void *to, const void *from, size_t n)
{
	memcpy(to, from, n);
	return 0;
}
#define module_param(name, type, mode) struct mutex
#define MODULE_PARM_DESC(name, text) struct mutex
#define sdr_tx_left(before) user_tx_left(before)

#include "../../mediatek/driver/sdr_tx.c"

_Static_assert(ARRAY_SIZE(sdr_tx_on) + 1 == USER_TX_BEFORE, "USER_TX_BEFORE");

static int user_queue(struct mt792x_dev *dev, const struct user_tx_queue *q)
{
	if (q->n > ARRAY_SIZE(user_q.entry) || q->size < SDR_DPLAY_CHUNK * 4)
		return -EINVAL;
	memset(&user_q, 0, sizeof(user_q));
	user_q.q = (struct mt76_queue){ .regs = (struct mt76_queue_regs *)(uintptr_t)q->regs, .entry = user_q.entry, .desc = q->desc,
					.ndesc = q->n, .head = q->head, .tail = q->head };
	user_q.buf = q->buf;
	user_q.iova = q->iova;
	user_q.size = q->size;
	dev->mt76.q_mcu[MT_MCUQ_FWDL] = &user_q.q;
	dev->mt76.queue_ops = &user_queue_ops;
	sdr_pda_buf = NULL;
	sdr_pda_bad = false;
	return 0;
}

int user_tx_setup(struct mt7921_sdr *s, const struct user_tx_opts *o, const struct user_tx_queue *q)
{
	const int ret = user_queue(s->dev, q);

	if (ret)
		return ret;
	if (!sdr_txs_fifo)
		sdr_txs_fifo = calloc(SDR_TXS_FIFO, sizeof(u32));
	if (!sdr_txs_fifo)
		return -ENOMEM;
	sdr_dplay_words = s->chip->ring;
	sdr_dplay_arm = s->chip->arm;
	sdr_tx = sdr_tx_mt7921 = o->on;
	sdr_tx_fast = o->fast;
	sdr_tx_dry = o->dry;
	sdr_tx_mt7921_power = o->power;
	s->tx_power = 0; /* as sdr_fopen(): a program that doesn't ask sends at the lowest */
	s->tx_ahead = SDR_TXS_FIFO;
	s->tx_lead = 0;
	return 0;
}

static int user_finish(struct mt792x_dev *dev);

bool user_tx_busy(void)
{
	return sdr_txs_task;
}

/* A transfer broke off (the module does no more then): end it, or nothing could be sent before the next start of the card */
static void user_mend(struct mt7921_sdr *s)
{
	int ret;

	if (!sdr_pda_bad)
		return;
	ret = user_finish(s->dev);
	sdr_pda_bad = ret < 0;
	dev_warn(s->dev->mt76.dev, "sdr: tx: a transfer broke off; %d bytes sent after it\n", ret);
}

void user_tx_close(struct mt7921_sdr *s, bool queue)
{
	mutex_lock(&s->lock);
	sdr_txs_stop(s, false);
	if (queue && s->dev->mt76.q_mcu[MT_MCUQ_FWDL]) {
		sdr_pda_drain(s->dev);
		user_mend(s);
	}
	mutex_unlock(&s->lock);
}

/* As in sdr_fioctl() */
int user_tx_ctl(struct mt7921_sdr *s, unsigned long cmd, void *arg)
{
	const bool num = cmd == MT7921_SDR_TX_GAIN || cmd == MT7921_SDR_TX_AHEAD || cmd == MT7921_SDR_TX_LEAD || cmd == MT7921_SDR_TX_START;
	const u32 v = num ? *(const u32 *)arg : 0;
	int ret = 0;

	mutex_lock(&s->lock);
	switch (cmd) {
	case MT7921_SDR_TX_GAIN:
		if (v > min_t(u32, sdr_tx_mt7921_power, SDR_TX_POWER_MAX))
			ret = -EINVAL;
		else
			s->tx_power = v;
		break;
	case MT7921_SDR_TX_NULL: {
		const struct mt7921_sdr_tx_null *null = arg;

		if (sdr_txs_task)
			ret = -EBUSY;
		else if (s->band < 0 || s->band >= (int)ARRAY_SIZE(s->tx_null))
			ret = -ERANGE;
		else if (abs(null->i) > 128 * 64 || abs(null->q) > 128 * 64)
			ret = -EINVAL;
		else
			s->tx_null[s->band] = *null;
		break;
	}
	case MT7921_SDR_TX_AHEAD:
		if (v < SDR_DPLAY_CHUNK || v > SDR_TXS_FIFO)
			ret = -EINVAL;
		else
			WRITE_ONCE(s->tx_ahead, v);
		break;
	case MT7921_SDR_TX_LEAD:
		if (v && (v < 512 || v > 8192))
			ret = -EINVAL;
		else
			WRITE_ONCE(s->tx_lead, v);
		break;
	case MT7921_SDR_TX_START:
		ret = sdr_txs_task ? -EBUSY : sdr_txs_start(s, v);
		if (!sdr_txs_task && !s->dead)
			user_mend(s);
		break;
	case MT7921_SDR_TX_STOP:
		ret = sdr_txs_stop(s, true);
		if (!s->dead)
			user_mend(s);
		if (ret != -EPIPE)
			memcpy(arg, &sdr_txs.res, sizeof(sdr_txs.res));
		break;
	default:
		ret = -ENOTTY;
	}
	mutex_unlock(&s->lock);
	return ret;
}

ssize_t user_tx_write(struct mt7921_sdr *s, const void *iq, size_t bytes)
{
	struct file f = { &s->misc };

	return sdr_fwrite(&f, iq, bytes, NULL);
}

int user_tx_wait(struct mt7921_sdr *s, int ms)
{
	const int ret = WAIT_(sdr_txs_wq, !READ_ONCE(sdr_txs.on) || sdr_txs_room(s, SDR_TXS_FIFO / 2), ktime_get() + max(ms, 0) * NSEC_PER_MSEC + 1);

	return ret == -ETIMEDOUT ? 0 : ret ?: 1;
}

/* (0x54000808: 25 done; 04 it has an address but no data yet; xxxxxx20 so many bytes missing. Measured on an MT7921; an MT7922 has 08, 0a, 0c and more below the
 * count: mediatek/evidence/2026-12-25-bus-clock/pda.txt.)
 * The loader waits for as many bytes as it was told to expect, also through a reset, and then the next driver's commands are never read (cold boot):
 * so what is in the queue goes through, and then what is missing. It is written to the ring in data RAM, which nobody plays any more. */
static int user_finish(struct mt792x_dev *dev)
{
	struct mt76_queue *k = &user_q.q;
	u32 st, left;
	int ret, i;

	sdr_pda_bad = false;
	if (readl(&k->regs->dma_idx) == k->head) { /* nothing to do: then its direction stays as it is, for a stream may run that doesn't answer */
		usleep_range(1000, 2000);
		if (mt76_rr(dev, 0x54000808) == 0x25)
			return 0;
	}
	mt76_wr(dev, 0x54000208, mt76_rr(dev, 0x54000208) | BIT(2));
	for (i = 0; i < 400 && readl(&k->regs->dma_idx) != k->head; i++)
		usleep_range(500, 1000);
	if (readl(&k->regs->dma_idx) != k->head)
		return -ETIMEDOUT;
	usleep_range(1000, 2000);
	st = mt76_rr(dev, 0x54000808);
	left = st >> 8;
	if ((st & 0xff) == 0x25 && !left)
		return 0;
	if ((st & 0xff) == 0x04 && !left) { /* it has an address, and perhaps a length, but no data yet: anew, and short */
		left = 128;
		mt76_wr(dev, 0x54000800, SDR_DPLAY_RING);
		mt76_wr(dev, 0x54000804, left);
	}
	if (!left || left > SDR_DPLAY_CHUNK * 4 || left % 4)
		return -EIO;
	sdr_pda_buf = dma_alloc_coherent(NULL, SDR_DPLAY_CHUNK * 4, &sdr_pda_dma, GFP_KERNEL);
	ret = sdr_pda_queue(dev, 0, left) ?: sdr_pda_idle(dev);
	return ret ?: (int)left;
}

int user_tx_finish_download(struct mt792x_dev *dev, const struct user_tx_queue *q)
{
	return user_queue(dev, q) ?: user_finish(dev);
}

int user_tx_off(struct mt7921_sdr *s, const u32 *before)
{
	u32 b[USER_TX_BEFORE];

	memcpy(b, before, sizeof(b));
	if (b[USER_TX_BEFORE - 1] == SDR_TX_RSTOFF)
		b[USER_TX_BEFORE - 1] = 0;
	return sdr_tx_off(s, b);
}
