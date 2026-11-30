/* sysdiag.c - reset cause, crash capture and watchdog. See sysdiag.h. */
#include "sysdiag.h"

#include <stdio.h>

#include "main.h"

#define FAULT_MAGIC 0xFA17C0DEU

/* Lives in .noinit: the startup code neither loads nor zeroes it, so it keeps
 * its value across a reset (not across a power cycle, where it is random; the
 * magic and the check word tell the two apart).
 */
typedef struct
{
    uint32_t magic, pc, lr, cfsr, hfsr, bfar, pending, faults, check;
} fault_rec_t;
__attribute__((section(".noinit"))) static volatile fault_rec_t fault_rec;

static char reset_text[96];
static uint32_t fault_count;

static uint32_t Check(void)
{
    return fault_rec.magic ^ fault_rec.faults ^ 0x5A5A5A5AU;
}

void SysDiag_Init(void)
{
    uint8_t pin = __HAL_RCC_GET_FLAG(RCC_FLAG_PINRST) != 0U;
    uint8_t bor = __HAL_RCC_GET_FLAG(RCC_FLAG_BORRST) != 0U;
    uint8_t sft = __HAL_RCC_GET_FLAG(RCC_FLAG_SFTRST) != 0U;
    uint8_t iwdg = __HAL_RCC_GET_FLAG(RCC_FLAG_IWDGRST) != 0U;
    uint8_t wwdg = __HAL_RCC_GET_FLAG(RCC_FLAG_WWDGRST) != 0U;
    __HAL_RCC_CLEAR_RESET_FLAGS();

    uint8_t valid = fault_rec.magic == FAULT_MAGIC && fault_rec.check == Check();
    if (!valid || bor)
    {
        /* Power-up: start counting from zero. */
        fault_rec.magic = FAULT_MAGIC;
        fault_rec.faults = 0;
        fault_rec.pending = 0;
    }
    if (iwdg)
        fault_rec.faults++;

    if (valid && fault_rec.pending && sft)
        (void)snprintf(reset_text, sizeof reset_text,
                       "CRASH (hard fault at 0x%08lX, from 0x%08lX, CFSR 0x%08lX)",
                       (unsigned long)fault_rec.pc, (unsigned long)fault_rec.lr,
                       (unsigned long)fault_rec.cfsr);
    else if (iwdg)
        (void)snprintf(reset_text, sizeof reset_text, "WATCHDOG (the firmware hung for over 1 s)");
    else if (wwdg)
        (void)snprintf(reset_text, sizeof reset_text, "window watchdog");
    else if (bor)
        (void)snprintf(reset_text, sizeof reset_text, "power-up (or the supply dipped)");
    else if (sft)
        (void)snprintf(reset_text, sizeof reset_text, "software reset");
    else if (pin)
        (void)snprintf(reset_text, sizeof reset_text, "reset button (RST) or debugger");
    else
        (void)snprintf(reset_text, sizeof reset_text, "unknown");
    fault_rec.pending = 0;
    fault_count = fault_rec.faults;
    fault_rec.check = Check();
}

const char *SysDiag_ResetText(void)
{
    return reset_text;
}

uint32_t SysDiag_FaultCount(void)
{
    return fault_count;
}

void SysDiag_WatchdogStart(void)
{
    __HAL_DBGMCU_FREEZE_IWDG(); /* do not reset while stopped at a breakpoint */
    IWDG->KR = 0xCCCCU;         /* start (LSI 32 kHz switches on by itself) */
    IWDG->KR = 0x5555U;         /* unlock PR / RLR */
    IWDG->PR = 3U;              /* 32 kHz / 32 = 1 kHz */
    IWDG->RLR = 999U;           /* 1000 ticks = 1 s */
    uint32_t start = HAL_GetTick();
    while (IWDG->SR != 0U && (uint32_t)(HAL_GetTick() - start) < 50U)
    {
    }
    IWDG->KR = 0xAAAAU;
}

void SysDiag_WatchdogKick(void)
{
    IWDG->KR = 0xAAAAU;
}

/* Called from HardFault_Handler with the stacked exception frame. */
void SysDiag_Fault(uint32_t *frame);
void SysDiag_Fault(uint32_t *frame)
{
    fault_rec.pc = frame[6];
    fault_rec.lr = frame[5];
    fault_rec.cfsr = SCB->CFSR;
    fault_rec.hfsr = SCB->HFSR;
    fault_rec.bfar = SCB->BFAR;
    fault_rec.pending = 1;
    fault_rec.faults++;
    fault_rec.magic = FAULT_MAGIC;
    fault_rec.check = Check();
    NVIC_SystemReset();
}

/* Replaces the endless loop ST's template had. The frame is on the main or
 * process stack depending on bit 2 of LR (EXC_RETURN).
 */
__attribute__((naked)) void HardFault_Handler(void)
{
    __asm volatile("tst lr, #4      \n"
                   "ite eq          \n"
                   "mrseq r0, msp   \n"
                   "mrsne r0, psp   \n"
                   "b SysDiag_Fault \n");
}
