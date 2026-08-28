#pragma once
// timer.h — ARM 通用定时器（Generic Timer，EL1 物理定时器）

void timer_init(unsigned int ms); // 以毫秒为周期
unsigned long timer_get_freq(void);
void timer_reload(unsigned int ms);
