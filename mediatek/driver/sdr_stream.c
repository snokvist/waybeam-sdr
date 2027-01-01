// SPDX-License-Identifier: BSD-3-Clause-Clear
/* Copyright (c) 2026 unstablerobotgf */
/* MT7922 / MT7921 SDR mode: /dev/mt7921_sdr and the stream command. */

#include <linux/debugfs.h>
#include <linux/fs.h>
#include <linux/hrtimer.h>
#include <linux/kthread.h>
#include <linux/pagemap.h>
#include <linux/poll.h>
#include <linux/seq_file.h>
#include <linux/uaccess.h>
#include <linux/vmalloc.h>
#include "sdr_internal.h"
#include "sdr_fw.h"
#include "../dma.h"

static struct mt7921_sdr *sdr_svc;	/* for mt7921e_sdr_shutdown(); one device at a time */

#include "sdr_tx.c"

static int sdr_stream_start(struct mt7921_sdr *s, u32 rate, u64 hz)
{
	struct mt7921_sdr_rx *r = &mt7921_sdr_rx_state;
	struct mt792x_dev *dev = s->dev;
	u32 mb = SDR_MAILBOX, wr;
	s64 wait;
	int ret = 0;

	if (s->streaming)
		return -EBUSY;
	if (s->dead)
		return -EIO;
	if (!hz || hz != s->hz)		/* 0: the last tune failed */
		ret = sdr_rf_tune(s, hz);
	if (!ret)			/* after the tune: a band's table resets the analog filter to 20 MHz */
		ret = sdr_rf_rate(s, rate);
	if (ret)
		return ret;
	/* The RST_CTRL pulse after a burst wakes the MAC receiver: up to 0.24 s of wrong level and zero runs (results.txt 113). It can't
	 * stay off instead: no samples then (112). */
	wait = s->tx_end ? 300 - ktime_ms_delta(ktime_get(), s->tx_end) : 0;
	if (wait > 0)
		msleep(wait);
	r->next_seq = 0;
	r->packets = r->bad_len = r->bad_nonce = r->seq_gaps = r->dev_gaps = 0;
	r->ring_seq = ~0;		/* the next payload starts a new piece */
	smp_store_release(&r->ring_tail, smp_load_acquire(&r->ring_head));	/* drop what is unread; only NAPI moves the head */
	r->ring_drops = 0;
	r->stored = 0;
	r->gain_word = 0;
	s->gain_at = (struct mt7921_sdr_gain_at){};
	mt76_wr(dev, SDR_STOPREG, 0);
	mt76_wr(dev, mb + SDR_MB_LIMIT, 0);	/* until STOP */
	/* Poll guard: past it the program can't prove ICAP didn't lap the DMA; ~half a ring (us at
	 * the word rate, twice the sample rate with both chains). */
	wr = rate * (s->chain == 2 ? 2 : 1);
	mt76_wr(dev, mb + SDR_MB_GUARD, wr == 40 ? 750 : wr == 80 ? 375 : wr == 160 ? 190 : wr == 320 ? 95 : 48);
	s->done0 = mt76_rr(dev, mb + SDR_MB_DONE);
	smp_store_release(&s->streaming, true);
	mt76_wr(dev, mb + SDR_MB_CMD, SDR_CMD_STREAM);
	dev_info(dev->mt76.dev, "sdr: stream started, %u MSps at %llu Hz\n", rate, hz);
	return 0;
}

static int sdr_stream_stop(struct mt7921_sdr *s)
{
	struct mt7921_sdr_rx *r = &mt7921_sdr_rx_state;
	struct mt792x_dev *dev = s->dev;
	unsigned long timeout = jiffies + msecs_to_jiffies(3000);
	u32 mb = SDR_MAILBOX, res[8];
	int i;

	if (!s->streaming)
		return 0;
	/* The MCU polls STOPREG between packets; SYSRAM is unreadable until it releases the grant. */
	mt76_wr(dev, SDR_STOPREG, SDR_STOPMAGIC);
	while (mt76_rr(dev, mb + SDR_MB_CANARY) != SDR_CANARY ||
	       mt76_rr(dev, mb + SDR_MB_DONE) != s->done0 + 1) {
		if (time_after(jiffies, timeout)) {
			dev_err(dev->mt76.dev, "sdr: stream did not stop: grant may still be held\n");
			return -EIO;
		}
		msleep(5);
	}
	mt76_wr(dev, SDR_STOPREG, 0);
	smp_store_release(&s->streaming, false);
	wake_up_interruptible(&r->ring_wq);
	for (i = 0; i < 8; i++)
		res[i] = mt76_rr(dev, mb + SDR_MB_RESULT + 4 * i);
	dev_info(dev->mt76.dev,
		 "sdr: stream stopped (state %u): %u packets, %u device gaps, max backlog %u, max poll %u us, %u timer steps, DMA err %#x; host %u packets, %u seq gaps, %llu B dropped\n",
		 res[4], res[0], res[1], res[2], res[3], mt76_rr(dev, mb + SDR_MB_STEPS), res[5], r->packets, r->seq_gaps,
		 r->ring_drops);
	return 0;
}

static int sdr_fopen(struct inode *inode, struct file *f)
{
	struct mt7921_sdr *s = container_of(f->private_data, struct mt7921_sdr, misc);
	int ret = 0;

	mutex_lock(&s->lock);
	if (!s->up)
		ret = -ENODEV;
	else if (s->open)
		ret = -EBUSY;		/* one reader: the ring has a single tail */
	else {
		s->open = true;
		s->tx_power = 0;	/* a program that doesn't ask sends at the lowest */
		s->tx_ahead = SDR_TXS_FIFO;
		s->tx_lead = 0;
	}
	mutex_unlock(&s->lock);
	return ret;
}

static int sdr_frelease(struct inode *inode, struct file *f)
{
	struct mt7921_sdr *s = container_of(f->private_data, struct mt7921_sdr, misc);

	mutex_lock(&s->lock);
	sdr_txs_stop(s, false);
	sdr_stream_stop(s);
	s->open = false;
	mutex_unlock(&s->lock);
	return 0;
}

/* Blocks until samples arrive; returns 0 once a stopped stream is drained. Never crosses a break. */
static ssize_t sdr_fread(struct file *f, char __user *buf, size_t count, loff_t *ppos)
{
	struct mt7921_sdr *s = container_of(f->private_data, struct mt7921_sdr, misc);
	struct mt7921_sdr_rx *r = &mt7921_sdr_rx_state;
	u32 tail, avail, off, first, n, k, brk;
	int ret;

again:
	ret = wait_event_interruptible(r->ring_wq,
				       smp_load_acquire(&r->ring_head) != READ_ONCE(r->ring_tail) ||
				       !smp_load_acquire(&s->streaming));
	if (ret)
		return ret;
	mutex_lock(&s->lock);		/* shutdown frees the ring under the same lock */
	tail = r->ring_tail;
	avail = smp_load_acquire(&r->ring_head) - tail;
	n = min_t(u32, avail, count & ~3u);
	if (!s->up) {
		ret = -ENODEV;
	} else if (n) {
		off = tail & (r->ring_size - 1);
		brk = r->ring_brk[off / SDR_EVT_PAYLOAD];
		for (k = SDR_EVT_PAYLOAD - off % SDR_EVT_PAYLOAD; k < n; k += SDR_EVT_PAYLOAD)
			if (r->ring_brk[((tail + k) & (r->ring_size - 1)) / SDR_EVT_PAYLOAD] != brk)
				n = k;
		first = min(n, r->ring_size - off);
		if (copy_to_user(buf, r->ring + off, first) ||
		    copy_to_user(buf + first, r->ring, n - first))
			ret = -EFAULT;
		else {
			r->read_brk = brk;
			smp_store_release(&r->ring_tail, tail + n);
		}
	} else if (!avail && s->streaming) {	/* restarted meanwhile: wait for the new stream */
		mutex_unlock(&s->lock);
		goto again;
	}
	mutex_unlock(&s->lock);
	return ret ? ret : n;
}

/* Readable: samples wait, or read() returns at once because no stream runs. Writable: half the transmit
 * buffer is free, or write() fails at once because no transmit stream runs. */
static __poll_t sdr_fpoll(struct file *f, poll_table *wait)
{
	struct mt7921_sdr *s = container_of(f->private_data, struct mt7921_sdr, misc);
	struct mt7921_sdr_rx *r = &mt7921_sdr_rx_state;
	__poll_t m = 0;

	poll_wait(f, &r->ring_wq, wait);
	poll_wait(f, &sdr_txs_wq, wait);
	if (smp_load_acquire(&r->ring_head) != r->ring_tail || !smp_load_acquire(&s->streaming))
		m |= EPOLLIN | EPOLLRDNORM;
	if (!READ_ONCE(sdr_txs.on) || sdr_txs_room(s, SDR_TXS_FIFO / 2))
		m |= EPOLLOUT | EPOLLWRNORM;
	return m;
}

static long sdr_fioctl(struct file *f, unsigned int cmd, unsigned long arg)
{
	struct mt7921_sdr *s = container_of(f->private_data, struct mt7921_sdr, misc);
	struct mt7921_sdr_rx *r = &mt7921_sdr_rx_state;
	void __user *uarg = (void __user *)arg;
	struct mt7921_sdr_start st;
	struct mt7921_sdr_gain g;
	struct mt7921_sdr_info info = {};
	struct mt7921_sdr_tx tx;
	struct mt7921_sdr_tx_null null;
	bool was;
	long ret = 0;
	u64 hz;
	u32 chain, power, rate, ahead;

	mutex_lock(&s->lock);
	if (!s->up) {			/* the card is gone, the file still open */
		mutex_unlock(&s->lock);
		return -ENODEV;
	}
	if (sdr_txs_task && (cmd == MT7921_SDR_START || cmd == MT7921_SDR_TUNE || cmd == MT7921_SDR_GAIN || cmd == MT7921_SDR_CHAIN ||
			     cmd == MT7921_SDR_TX || cmd == MT7921_SDR_TX_START || cmd == MT7921_SDR_TX_NULL)) {
		mutex_unlock(&s->lock);
		return -EBUSY;
	}
	switch (cmd) {
	case MT7921_SDR_START:
		if (copy_from_user(&st, uarg, sizeof(st)))
			ret = -EFAULT;
		else
			ret = sdr_stream_start(s, st.rate_msps, (u64)st.freq_mhz * 1000000);
		break;
	case MT7921_SDR_STOP:
		ret = sdr_stream_stop(s);
		break;
	case MT7921_SDR_TUNE:
		/* A-die only, through the host's bridge: safe while the MCU streams. A band
		 * change also writes a PHY word (an MCU op): stop around it, as for gain. */
		if (copy_from_user(&hz, uarg, sizeof(hz))) {
			ret = -EFAULT;
			break;
		}
		was = s->streaming && sdr_rf_band_of(s, hz) >= 0 && (sdr_rf_band_of(s, hz) != s->band || !s->hz);
		if (was)
			ret = sdr_stream_stop(s);
		if (!ret)
			ret = sdr_rf_tune(s, hz);
		if (was && !ret)
			ret = sdr_stream_start(s, s->rate, s->hz);
		break;
	case MT7921_SDR_GAIN:
		/* PHY words need MCU ops, and the MCU is busy streaming: stop around them, but for one manual gain after another */
		if (copy_from_user(&g, uarg, sizeof(g))) {
			ret = -EFAULT;
			break;
		}
		if (g.manual && (g.lna > (s->chip->mt7961 ? 5 : 4) || g.lpf > 9 || g.digital < -32 || g.digital > 31)) {
			ret = -EINVAL;
			break;
		}
		was = s->streaming;
		if (was && g.manual && s->gain_forced) {
			ret = sdr_rf_gain_live(s, &g);
			if (!ret)
				break;
			dev_warn(s->dev->mt76.dev, "sdr: no gain change in the running stream (%ld), starting it anew\n", ret);
		}
		ret = was ? sdr_stream_stop(s) : 0;
		if (!ret)
			ret = sdr_rf_gain(s, &g);
		if (was && !ret)
			ret = sdr_stream_start(s, s->rate, s->hz);
		break;
	case MT7921_SDR_CHAIN:
		if (get_user(chain, (u32 __user *)uarg)) {
			ret = -EFAULT;
			break;
		}
		if (chain > 2 || (s->streaming && s->rate == (chain == 2 ? 320 : 20))) {
			ret = -EINVAL;
			break;
		}
		was = s->streaming;
		if (was)
			ret = sdr_stream_stop(s);
		if (!ret)
			s->chain = chain;	/* the route is written by sdr_rf_rate() at START */
		if (was && !ret)
			ret = sdr_stream_start(s, s->rate, s->hz);
		break;
	case MT7921_SDR_INFO:
		info.packets = r->packets;
		info.bytes = (u64)r->packets * SDR_EVT_PAYLOAD;
		info.drops = r->ring_drops;
		info.seq_gaps = r->seq_gaps;
		info.dev_gaps = r->dev_gaps;
		info.bad_len = r->bad_len;
		info.streaming = s->streaming;
		info.rate_msps = s->rate;
		info.freq_mhz = (u32)DIV_ROUND_CLOSEST_ULL(s->hz, 1000000);
		info.chain = s->chain;
		if (copy_to_user(uarg, &info, sizeof(info)))
			ret = -EFAULT;
		break;
	case MT7921_SDR_TX_GAIN:
		if (get_user(power, (u32 __user *)uarg))
			ret = -EFAULT;
		else if (power > (s->chip->mt7961 ? min_t(u32, sdr_tx_mt7921_power, SDR_TX_POWER_MAX) : SDR_TX_POWER_MAX))
			ret = -EINVAL;
		else
			s->tx_power = power;
		break;
	case MT7921_SDR_TX_NULL:
		if (copy_from_user(&null, uarg, sizeof(null)))
			ret = -EFAULT;
		else if (s->band < 0 || s->band >= ARRAY_SIZE(s->tx_null))
			ret = -ERANGE;
		else if (abs(null.i) > 128 * 64 || abs(null.q) > 128 * 64)
			ret = -EINVAL;
		else
			s->tx_null[s->band] = null;
		break;
	case MT7921_SDR_TX_AHEAD:
		if (get_user(ahead, (u32 __user *)uarg))
			ret = -EFAULT;
		else if (ahead < SDR_DPLAY_CHUNK || ahead > SDR_TXS_FIFO)
			ret = -EINVAL;
		else
			WRITE_ONCE(s->tx_ahead, ahead);
		break;
	case MT7921_SDR_TX_LEAD:
		if (get_user(ahead, (u32 __user *)uarg))
			ret = -EFAULT;
		else if (ahead && (ahead < 512 || ahead > 8192))
			ret = -EINVAL;
		else
			WRITE_ONCE(s->tx_lead, ahead);
		break;
	case MT7921_SDR_GAIN_AT:
		if (copy_to_user(uarg, &s->gain_at, sizeof(s->gain_at)))
			ret = -EFAULT;
		break;
	case MT7921_SDR_LOWEST:
		ret = put_user(s->chip->mt7961 ? 40 : 20, (u32 __user *)uarg);
		break;
	case MT7921_SDR_BREAKS:
		ret = put_user(r->read_brk, (u32 __user *)uarg);
		break;
	case MT7921_SDR_TX:
		if (copy_from_user(&tx, uarg, sizeof(tx))) {
			ret = -EFAULT;
			break;
		}
		tx.played = tx.elapsed_us = tx.end = tx.late = tx.ring_low = tx.restarts = 0;
		ret = sdr_tx_burst(s, &tx);
		if (copy_to_user(uarg, &tx, sizeof(tx)))
			ret = -EFAULT;
		break;
	case MT7921_SDR_TX_START:
		ret = get_user(rate, (u32 __user *)uarg) ? -EFAULT : sdr_txs_start(s, rate);
		break;
	case MT7921_SDR_TX_STOP:
		ret = sdr_txs_stop(s, true);
		if (ret != -EPIPE && copy_to_user(uarg, &sdr_txs.res, sizeof(sdr_txs.res)))
			ret = -EFAULT;
		break;
	default:
		ret = -ENOTTY;
	}
	mutex_unlock(&s->lock);
	return ret;
}

static const struct file_operations sdr_fops = {
	.owner = THIS_MODULE,
	.open = sdr_fopen,
	.release = sdr_frelease,
	.read = sdr_fread,
	.write = sdr_fwrite,
	.poll = sdr_fpoll,
	.unlocked_ioctl = sdr_fioctl,
	.llseek = noop_llseek,
};

/* debugfs mt7921_sdr/: register access for experiments, every write logged for undo.
 *   phy: write "ADDR CLEAR SET" (hex) for a read-modify-write through the program ("ADDR 0 0" only
 *        reads); refused while streaming (the program is busy). Read: "ADDR VALUE" after the op.
 *   rf:  write "PORT REG" or "PORT REG VALUE" (hex; A-die bridge, also while streaming). Port 5 (TOP) only reads. */
static struct dentry *sdr_dbg;
static u32 sdr_dbg_addr, sdr_dbg_val;

static ssize_t sdr_dbg_read(struct file *f, char __user *ub, size_t n, loff_t *pos)
{
	char buf[32];
	int len = scnprintf(buf, sizeof(buf), "%08x %08x\n", sdr_dbg_addr, sdr_dbg_val);

	return simple_read_from_buffer(ub, n, pos, buf, len);
}

static ssize_t sdr_dbg_write(struct file *f, const char __user *ub, size_t n, loff_t *pos,
			     bool phy)
{
	struct mt7921_sdr *s = f->private_data;
	char buf[64] = {};
	u32 a, b, c = 0;
	int k;
	ssize_t ret = n;

	if (n >= sizeof(buf) || copy_from_user(buf, ub, n))
		return -EINVAL;
	k = sscanf(buf, "%x %x %x", &a, &b, &c);
	if (phy ? k != 3 || a & 3 : k < 2 || (a > 1 && (a != 5 || k == 3)) || b > 0xffc || b & 3)
		return -EINVAL;
	mutex_lock(&s->lock);
	if (!s->up || sdr_txs_task || (phy && s->streaming)) {
		ret = -EBUSY;
	} else {
		s->err = 0;
		if (phy) {
			if (b || c)
				sdr_phy_upd(s, a, b, c);
			sdr_dbg_addr = a;
			sdr_dbg_val = sdr_mcu_op(s, a, 0, 0);
		} else {
			if (k == 3)
				sdr_rf_wr(s, a, b, c);
			sdr_dbg_addr = a << 16 | b;
			sdr_dbg_val = sdr_rf_rd(s, a, b);
		}
		if (s->err)
			ret = s->err;
	}
	mutex_unlock(&s->lock);
	return ret;
}

static ssize_t sdr_dbg_phy_write(struct file *f, const char __user *ub, size_t n, loff_t *pos)
{
	return sdr_dbg_write(f, ub, n, pos, true);
}

static ssize_t sdr_dbg_rf_write(struct file *f, const char __user *ub, size_t n, loff_t *pos)
{
	return sdr_dbg_write(f, ub, n, pos, false);
}

static const struct file_operations sdr_dbg_phy_fops = {
	.owner = THIS_MODULE, .open = simple_open, .read = sdr_dbg_read, .write = sdr_dbg_phy_write,
	.llseek = default_llseek,
};

static const struct file_operations sdr_dbg_rf_fops = {
	.owner = THIS_MODULE, .open = simple_open, .read = sdr_dbg_read, .write = sdr_dbg_rf_write,
	.llseek = default_llseek,
};

/* The card's MAC address, for programs to tell cards apart: there is no Wi-Fi interface to ask in SDR mode. Only passed through. */
static char *sdr_mac = "";
module_param(sdr_mac, charp, 0444);
MODULE_PARM_DESC(sdr_mac, "SDR mode: the card's MAC address, set by tools/sdr-up.sh");

/* A packet comes every 26 to 51 us while a stream runs, and an interrupt for each costs more than its samples do: the mask written off twice, the
 * status read and written back, the mask on again, two softirqs. So then the ring is looked at by the clock instead, with its interrupt left off.
 * Not where the kernel's timers only go by its tick (1 to 10 ms): the ring holds 2.6 ms at 320 MB/s. */
static unsigned int sdr_poll_us = 100;
module_param(sdr_poll_us, uint, 0644);
MODULE_PARM_DESC(sdr_poll_us, "while receiving, look for samples every so many us (20 to 500) instead of at interrupts; 0: interrupts (default 100)");

static struct hrtimer sdr_poll_timer;
static struct mt76_driver_ops sdr_drv;			/* the driver's, but for rx_poll_complete */
static void (*sdr_rx_complete)(struct mt76_dev *mdev, enum mt76_rxq_id q);

static enum hrtimer_restart sdr_poll_tick(struct hrtimer *t)
{
	struct mt7921_sdr *s = sdr_svc;

	if (s)
		napi_schedule(&s->dev->mt76.napi[MT_RXQ_MCU]);
	return HRTIMER_NORESTART;
}

/* The ring is empty. Its interrupt is off since the last one; the first look after the stream's end switches it on again. */
static void sdr_poll_complete(struct mt76_dev *mdev, enum mt76_rxq_id q)
{
	struct mt7921_sdr *s = sdr_svc;
	unsigned int us = READ_ONCE(sdr_poll_us);

	if (q == MT_RXQ_MCU && us && hrtimer_resolution <= 20 * NSEC_PER_USEC && s && smp_load_acquire(&s->streaming))
		hrtimer_start(&sdr_poll_timer, us_to_ktime(clamp(us, 20u, 500u)), HRTIMER_MODE_REL);
	else
		sdr_rx_complete(mdev, q);
}

int sdr_service_setup(struct mt7921_sdr *s)
{
	struct mt7921_sdr_rx *r = &mt7921_sdr_rx_state;
	u8 *ring;
	int ret, i;

	sdr_dplay_words = s->chip->ring;
	sdr_dplay_arm = s->chip->arm;
	init_waitqueue_head(&r->ring_wq);
	ring = vzalloc(SDR_RING_SIZE + SDR_RING_SIZE / SDR_EVT_PAYLOAD * sizeof(u32) + SDR_TXS_FIFO * sizeof(u32));
	if (!ring)
		return -ENOMEM;
	r->ring_size = SDR_RING_SIZE;
	r->ring_brk = (u32 *)(ring + SDR_RING_SIZE);
	sdr_txs_fifo = r->ring_brk + SDR_RING_SIZE / SDR_EVT_PAYLOAD;
	smp_wmb();
	WRITE_ONCE(r->ring, ring);

	s->misc.minor = MISC_DYNAMIC_MINOR;
	s->misc.name = "mt7921_sdr";
	s->misc.fops = &sdr_fops;
	s->misc.mode = 0666;
	ret = misc_register(&s->misc);
	if (ret) {
		WRITE_ONCE(r->ring, NULL);
		vfree(ring);
		return ret;
	}
	/* The receive threads refill the card's event ring. At normal priority and under CPU load they ran late, and the
	 * card's program stood still for 1-2.5 ms and lost samples (most likely on a full ring). Until the module goes. */
	mt76_for_each_q_rx(&s->dev->mt76, i)
		if (s->dev->mt76.napi[i].thread)
			sched_set_fifo(s->dev->mt76.napi[i].thread);
	sdr_svc = s;
	hrtimer_setup(&sdr_poll_timer, sdr_poll_tick, CLOCK_MONOTONIC, HRTIMER_MODE_REL);
	sdr_drv = *s->dev->mt76.drv;
	sdr_rx_complete = sdr_drv.rx_poll_complete;
	sdr_drv.rx_poll_complete = sdr_poll_complete;
	smp_store_release(&s->dev->mt76.drv, &sdr_drv);
	s->up = true;
	sdr_dbg = debugfs_create_dir("mt7921_sdr", NULL);
	debugfs_create_file("phy", 0600, sdr_dbg, s, &sdr_dbg_phy_fops);
	debugfs_create_file("rf", 0600, sdr_dbg, s, &sdr_dbg_rf_fops);
	debugfs_create_u32("dplay_chunk", 0600, sdr_dbg, &sdr_dplay_chunk);
	debugfs_create_u32("dplay_batch", 0600, sdr_dbg, &sdr_dplay_batch);
	debugfs_create_u32("dplay_pace", 0600, sdr_dbg, &sdr_dplay_pace);
	debugfs_create_u32("dplay_rearm", 0600, sdr_dbg, &sdr_dplay_rearm);
	debugfs_create_u32("tx_arm", 0600, sdr_dbg, &sdr_tx_arm);
	debugfs_create_bool("tx_dry", 0600, sdr_dbg, &sdr_tx_dry);
	debugfs_create_file("dplay_stat", 0400, sdr_dbg, NULL, &sdr_stat_fops);
	debugfs_create_file("play", 0600, sdr_dbg, s, &sdr_dbg_play_fops);
	dev_info(s->dev->mt76.dev, "sdr: up: /dev/mt7921_sdr\n");
	return 0;
}

/* From mt7921_pci_remove(), before the host DMA rings go away. */
void mt7921e_sdr_shutdown(struct mt792x_dev *dev)
{
	struct mt7921_sdr_rx *r = &mt7921_sdr_rx_state;
	struct mt7921_sdr *s = sdr_svc;
	u8 *ring;

	if (!s || !s->up)
		return;
	debugfs_remove_recursive(sdr_dbg);	/* waits for a write in progress; before the lock */
	sdr_dbg = NULL;
	misc_deregister(&s->misc);
	mutex_lock(&s->lock);
	sdr_txs_stop(s, false);
	sdr_stream_stop(s);
	sdr_pda_drain(dev);
	s->up = false;
	smp_store_release(&s->streaming, false);	/* if the stop timed out: a waiting read() must return */
	ring = r->ring;
	WRITE_ONCE(r->ring, NULL);
	msleep(50);		/* let a NAPI pass still copying a late event finish, and the last look by the clock */
	hrtimer_cancel(&sdr_poll_timer);
	vfree(ring);
	s->dead = false;	/* one more try: the program may have finished since */
	sdr_undo_restore(s);
	mutex_unlock(&s->lock);
	wake_up_interruptible(&r->ring_wq);
	sdr_svc = NULL;
}
