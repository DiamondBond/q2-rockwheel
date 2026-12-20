/* tests/atawait: what the ATA drivers' waits call, played by the test
   (test_atawait.c): a clock that moves a microsecond each time it or the
   drive is looked at, a drive that is busy until a time the test sets, and
   a scheduler of one thread at a time, whose switches the test counts */
#ifndef SIM_H
#define SIM_H

#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>

#define HZ 100
#define HAVE_PRIORITY_SCHEDULING
#define HAVE_ATA_DMA
#define PRIORITY_BUFFERING        15
#define PRIORITY_USER_INTERFACE   16
#define PRIORITY_BACKGROUND       20
#define ICODE_ATTR
#define INIT_ATTR
#define MIN(a, b) ((a) < (b) ? (a) : (b))
#define TIME_AFTER(a, b)  ((long)(b) - (long)(a) < 0)
#define TIME_BEFORE(a, b) TIME_AFTER(b, a)
#define DRAM_START 0x10000000

unsigned long sim_usec(void);
long sim_tick(void);
#define USEC_TIMER   (sim_usec())
#define current_tick (sim_tick())

/* the kernel's */
unsigned int thread_self(void);
int thread_get_priority(unsigned int thread_id);
unsigned long thread_running_usec(void);
void yield(void);
void sleep(int ticks);
/* button_queue.c's */
unsigned int button_ui_thread(void);

/* the PortalPlayer's IDE controller */
unsigned long *sim_ide0_cfg(void);
#define IDE0_CFG (*sim_ide0_cfg())
extern unsigned long IDE_DMA_CONTROL, IDE_DMA_LENGTH, IDE_DMA_ADDR;
void commit_dcache(void);
void commit_discard_dcache(void);

/* the ATA registers ata.c reads */
uint8_t sim_ata_in8(int reg);
#define ATA_IN8(reg)   sim_ata_in8(reg)
#define ATA_STATUS     7
#define ATA_ALT_STATUS 0x16
#define STATUS_BSY     0x80
#define STATUS_RDY     0x40
void keep_ata_active(void);
void ata_keep_active(void);
struct sim_counters { unsigned int bsy_timeouts, rdy_timeouts; };
extern struct sim_counters counters;
int ata_disk_isssd(void);

/* the classic's, and its macros as they are */
#include "mmcdefs-target.h"
extern volatile uint32_t sim_csd;
#define ATA_PIO_CSD sim_csd
uint8_t ata_read_cbr(uint32_t volatile *reg);
int mmc_fastio_read(uint32_t addr, uint32_t *data);

/* ata.h's, both BASE's and the tree's */
void ata_spin_waits(bool on);
unsigned long ata_wait_begin(void);
void ata_wait_yield(unsigned long begun);
void ata_wait_done(void);
void ata_dma_yield_always(bool on);
bool ata_wait_may_keep(void);
bool ata_dma_setup(void *addr, unsigned long bytes, bool write);
bool ata_dma_finish(void);

#endif
