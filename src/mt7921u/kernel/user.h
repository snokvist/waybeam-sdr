/* SPDX-License-Identifier: BSD-3-Clause-Clear */
/* What mediatek/driver/sdr_mcu.c and sdr_rf.c use of the kernel and of mt76, for a program: the MT7921AU over USB runs them unchanged
 * (tuning, gain and bring-up are the PCIe card's). The functions are in ../card.cpp. */
#ifndef WSDR_MT7921U_USER_H
#define WSDR_MT7921U_USER_H

#include <errno.h>
#include <linux/types.h>
#include <pthread.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

typedef uint8_t u8;
typedef uint16_t u16;
typedef uint32_t u32;
typedef uint64_t u64;
typedef int16_t s16;
typedef int32_t s32;
typedef int64_t s64;
typedef s64 ktime_t;

#define __user
#define BIT(n) (1u << (n))
#define SZ_8K 0x2000
#define SZ_64M 0x4000000
#define ARRAY_SIZE(a) (sizeof(a) / sizeof((a)[0]))
#define WARN_ON(x) (x)
#define cpu_to_le32(x) (x) /* (every host here is little-endian) */
#define EXPORT_SYMBOL_GPL(x)
#define READ_ONCE(x) __atomic_load_n(&(x), __ATOMIC_RELAXED)
#define WRITE_ONCE(x, v) __atomic_store_n(&(x), (v), __ATOMIC_RELAXED)
#define smp_load_acquire(p) __atomic_load_n(p, __ATOMIC_ACQUIRE)
#define smp_store_release(p, v) __atomic_store_n(p, v, __ATOMIC_RELEASE)
#define div_u64(a, b) ((u64)(a) / (u32)(b))
#define div_s64(a, b) ((s64)(a) / (s32)(b))
#define DIV_ROUND_CLOSEST_ULL(a, b) (((u64)(a) + (b) / 2) / (b))
#ifndef __cplusplus
#define abs(x) ({ __typeof__(x) x_ = (x); x_ < 0 ? -x_ : x_; })
#define clamp_t(t, v, lo, hi) ({ t v_ = (v), lo_ = (lo), hi_ = (hi); v_ < lo_ ? lo_ : v_ > hi_ ? hi_ : v_; })
#endif

struct mutex { pthread_mutex_t m; };
#ifdef __cplusplus
extern "C"
#endif
void user_lock(struct mutex *m); /* sdr_mcu.c's one, as mt7921e_sdr_boot() starts */
#define mutex_init(l) (pthread_mutex_init(&(l)->m, NULL), user_lock(l))
#define mutex_lock(l) pthread_mutex_lock(&(l)->m)
#define mutex_unlock(l) pthread_mutex_unlock(&(l)->m)
struct miscdevice { int unused; };
struct sk_buff;
typedef struct { u32 seq; } wait_queue_head_t; /* a futex: counted up by every wake_up() (tx.c) */

/* The queue to the chip's loader, for sdr_tx.c: entries in memory the chip reads. REGS are addresses on the chip's bus, for readl() and writel() only */
struct mt76_queue_regs { u32 desc_base, ring_size, cpu_idx, dma_idx; };
struct mt76_desc { u32 buf0, ctrl, buf1, info; };
struct mt76_queue_entry { bool skip_buf0, skip_buf1; u16 wcid; };
struct mt76_queue {
	struct mt76_queue_regs *regs;
	struct mt76_queue_entry *entry;
	struct mt76_desc *desc;
	int ndesc, queued;
	u16 head, tail;
};
struct mt76_dev;
struct mt76_queue_ops { void (*tx_cleanup)(struct mt76_dev *d, struct mt76_queue *q, bool flush); };
enum { MT_MCUQ_FWDL };
struct mt76_dev { void *dev, *dma_dev; struct mt76_queue *q_mcu[1]; const struct mt76_queue_ops *queue_ops; };
struct mt792x_dev { struct mt76_dev mt76; };

#ifdef __cplusplus
extern "C" {
#endif

unsigned long user_jiffies(void); /* ms */
#define jiffies user_jiffies()
#define msecs_to_jiffies(ms) ((unsigned long)(ms))
#define time_after(a, b) ((long)((b) - (a)) < 0)
void msleep(unsigned int ms);
void usleep_range(unsigned long lo, unsigned long hi);
void get_random_bytes(void *p, size_t n);

void user_log(char level, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
#define dev_err(d, ...) ((void)(d), user_log('E', __VA_ARGS__))
#define dev_warn(d, ...) ((void)(d), user_log('W', __VA_ARGS__))
#define dev_info(d, ...) ((void)(d), user_log('I', __VA_ARGS__))
#define dev_dbg(d, ...) do { if (0) user_log('D', __VA_ARGS__); } while (0) /* (its arguments read registers) */

u32 mt76_rr(struct mt792x_dev *dev, u32 addr); /* all ones: failed, as from a PCIe card that is gone */
void mt76_wr(struct mt792x_dev *dev, u32 addr, u32 val);
bool mt76_poll(struct mt792x_dev *dev, u32 addr, u32 mask, u32 val, int us);
#define mt76_poll_msec(dev, addr, mask, val, ms) mt76_poll(dev, addr, mask, val, (ms) * 1000)

/* mt7921e_sdr_boot()'s steps, by devourer's mt7921u */
unsigned int user_chip(void);
#define mt76_chip(d) ((void)(d), user_chip())
#define MT_CONN_ON_MISC 0x7c0600f0
#define MT_TOP_MISC_FW_STATE 7
#define MT_TOP_MISC2_FW_PWR_ON 1
#define PATCH_NOT_DL_SEM_SUCCESS 2
#define PATCH_REL_SEM_SUCCESS 3
#define FW_START_OVERRIDE 1
#define DL_MODE_NEED_RSP BIT(31)
#define MCU_CMD(x) USER_CMD_##x
enum { USER_CMD_FW_SCATTER, USER_CMD_FW_START_REQ };
int mt76_connac_mcu_restart(struct mt76_dev *d);
int mt76_connac_mcu_patch_sem_ctrl(struct mt76_dev *d, bool get);
int mt76_connac_mcu_init_download(struct mt76_dev *d, u32 addr, u32 len, u32 mode);
int mt76_mcu_send_firmware(struct mt76_dev *d, int cmd, const void *data, int len);
int mt76_mcu_send_msg(struct mt76_dev *d, int cmd, const void *data, int len, bool wait);

#ifdef __cplusplus
}
#endif

#endif
