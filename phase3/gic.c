/* gic.c — GICv2 驱动（MMIO，极简版） */
/* 教学要点：中断控制器是"总闸"，外设的 IRQ 先到 GIC，再由 GIC 决定送给哪个 CPU */

#define GICD_BASE 0x08000000UL  /* Distributor 基址 */
#define GICC_BASE 0x08010000UL  /* CPU Interface 基址 */

/* GICD 寄存器偏移 */
#define GICD_CTLR       0x000
#define GICD_ISENABLER(n) (0x100 + (n)*4)
#define GICD_IPRIORITYR(n) (0x400 + (n)*4)
#define GICD_ITARGETSR(n)  (0x800 + (n)*4)
#define GICD_ICFGR(n)      (0xC00 + (n)*4)
/* GICC 寄存器偏移 */
#define GICC_CTLR 0x00
#define GICC_PMR  0x04
#define GICC_IAR  0x0C
#define GICC_EOIR 0x10

static inline void mmio_write(unsigned long addr, unsigned int val) {
    *(volatile unsigned int *)addr = val;
}
static inline unsigned int mmio_read(unsigned long addr) {
    return *(volatile unsigned int *)addr;
}

void gic_init(void) {
/* 1) 关闭 Distributor，方便配置 */
    mmio_write(GICD_BASE + GICD_CTLR, 0);

/* 2) 使能定时器中断：PPI 27（虚拟定时器 CNTV）与 PPI 30（物理定时器 CNTP） */
/* PPI 30 属于 ISENABLER0 的 bit30，PPI 27 是 bit27 */
    mmio_write(GICD_BASE + GICD_ISENABLER(0), (1u << 30) | (1u << 27));

/* 3) 设置优先级（越小越高，0xA0 为中等） */
/* IPriorityR7 对应 IRQ 28-31，每个优先级占 1 字节 */
/* 简化：直接写 0（最高优先级，肯定能通过 PMR） */
    mmio_write(GICD_BASE + GICD_IPRIORITYR(7), 0);

/* 4) 开 Distributor（同时使能 Group0 与 Group1，适配 QEMU 安全状态） */
    mmio_write(GICD_BASE + GICD_CTLR, 3);

/* 5) CPU Interface：使能 + 优先级掩码设为 0xFF（允许所有） */
    mmio_write(GICC_BASE + GICC_CTLR, 1);
    mmio_write(GICC_BASE + GICC_PMR, 0xFF);
}

void gic_enable_irq(int irq_id) {
    int n = irq_id / 32;
    int bit = irq_id % 32;
    mmio_write(GICD_BASE + GICD_ISENABLER(n), 1u << bit);
}
