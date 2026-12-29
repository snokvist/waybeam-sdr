/* SPDX-License-Identifier: BSD-3-Clause-Clear */
/* The PCIe cards' transmitter without the kernel module: the module's own mediatek/driver/sdr_tx.c, compiled into the program (tx.c). */
#ifndef WSDR_MT7921U_TX_H
#define WSDR_MT7921U_TX_H

#include "../../mediatek/driver/sdr_internal.h"

#define USER_TX_BEFORE 22 /* words of sdr_tx_on[] and one: what switches the transmitter off again */

struct user_tx_opts {
	bool on;		/* may the transmitter be switched on? */
	bool fast;		/* the module's sdr_tx_fast */
	bool dry;		/* everything but the transmitter */
	unsigned int power;	/* the most TX_GAIN takes, 0 to 80 */
};
struct user_tx_queue { /* the chip's loader's: its registers, its entries (512 KiB behind it: BUF), and the next one to fill */
	u32 regs;
	void *desc;
	u32 n, head;
	void *buf;
	u32 iova;
	size_t size;
};

#ifdef __cplusplus
extern "C" {
#endif

int user_tx_setup(struct mt7921_sdr *s, const struct user_tx_opts *o, const struct user_tx_queue *q);
void user_tx_close(struct mt7921_sdr *s, bool queue);	/* cut off a stream that runs; QUEUE: and leave nothing in the loader's */
bool user_tx_busy(void);			/* a stream runs, or ended by itself and TX_STOP hasn't come */
int user_tx_ctl(struct mt7921_sdr *s, unsigned long cmd, void *arg);	/* the module's TX commands but MT7921_SDR_TX; -ENOTTY: none of them */
ssize_t user_tx_write(struct mt7921_sdr *s, const void *iq, size_t bytes);
int user_tx_wait(struct mt7921_sdr *s, int ms);	/* poll() for POLLOUT: 1, 0 or -EINTR */

/* For another process, once the one that transmitted is dead and the chip's program waits for a command (or doesn't answer, then not the second one) */
int user_tx_finish_download(struct mt792x_dev *dev, const struct user_tx_queue *q);
int user_tx_off(struct mt7921_sdr *s, const u32 *before);

void user_tx_left(const u32 *before);	/* card.cpp: keep it for that process; NULL: the transmitter is off */
void user_tx_thread(void);		/* card.cpp: the feeder's thread begins: its priority */

#ifdef __cplusplus
}
#endif

#endif
