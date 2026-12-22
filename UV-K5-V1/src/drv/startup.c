/* SPDX-License-Identifier: Apache-2.0
 *
 * The first steps after a reset: vectors, RAM, main. The boot loader starts the image at address 0.
 */
#include <stdint.h>

extern uint32_t _estack[], _sidata[], _sdata[], _edata[], _sbss[], _ebss[];

int main(void);
void Reset_Handler(void);
void HardFault_Handler(void);
void SysTick_Handler(void);

void Reset_Handler(void)
{
    const uint32_t *from = _sidata;
    for (uint32_t *p = _sdata; p < _edata;)
        *p++ = *from++;
    for (uint32_t *p = _sbss; p < _ebss;)
        *p++ = 0;
    main();
    for (;;) {
    }
}

/* Only the time uses an interrupt: any other is a fault. */
#define F  HardFault_Handler
#define F4 F, F, F, F
__attribute__((section(".isr_vector"), used)) static void (*const vectors[48])(void) = {
    (void (*)(void))_estack, Reset_Handler, F, F,
    0, 0, 0, 0, 0, 0, 0, F, 0, 0, F, SysTick_Handler,
    F4, F4, F4, F4, F4, F4, F4, F4,
};
