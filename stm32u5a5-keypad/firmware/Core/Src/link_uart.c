/* link_uart.c - USART2 ring-buffered driver for the nRF52840 link.
 *
 * Clock: USART2 runs from PCLK1 (160 MHz, the reset default kernel clock), so
 * BRR = 160 MHz / baud with 16x oversampling: 160 for 1 Mbaud.
 * The buffers are single-producer, single-consumer rings: the main loop is the
 * only writer of tx_head and reader of rx_tail, the interrupt is the only
 * writer of rx_head and reader of tx_tail, so no lock is needed for the data.
 * Only the CR1 interrupt-enable change is done with interrupts masked, because
 * the interrupt also writes CR1.
 */
#include "link_uart.h"

#include "main.h"

#define TX_SIZE 256U /* power of two */
#define RX_SIZE 128U /* power of two */

static uint8_t tx_buf[TX_SIZE], rx_buf[RX_SIZE];
static volatile uint32_t tx_head, tx_tail, rx_head, rx_tail;
volatile uint32_t link_uart_rx_dropped, link_uart_rx_errors, link_uart_tx_refused;

void LinkUart_Init(uint32_t baud)
{
    GPIO_InitTypeDef g = {0};
    __HAL_RCC_GPIOA_CLK_ENABLE();
    __HAL_RCC_USART2_CLK_ENABLE();
    g.Pin = GPIO_PIN_2 | GPIO_PIN_3;
    g.Mode = GPIO_MODE_AF_PP;
    g.Pull = GPIO_PULLUP; /* RX idles high when the nRF is not connected */
    g.Speed = GPIO_SPEED_FREQ_HIGH;
    g.Alternate = GPIO_AF7_USART2;
    HAL_GPIO_Init(GPIOA, &g);

    USART2->CR1 = 0; /* disabled while configuring */
    USART2->CR2 = 0; /* 1 stop bit */
    USART2->CR3 = 0; /* no flow control */
    USART2->PRESC = 0;
    USART2->BRR = (HAL_RCC_GetPCLK1Freq() + baud / 2U) / baud;
    USART2->ICR = 0xFFFFFFFFU;
    USART2->CR1 = USART_CR1_TE | USART_CR1_RE | USART_CR1_RXNEIE_RXFNEIE | USART_CR1_UE;

    HAL_NVIC_SetPriority(USART2_IRQn, 6, 0); /* below USB (5) */
    HAL_NVIC_EnableIRQ(USART2_IRQn);
}

uint8_t LinkUart_Write(const uint8_t *data, uint32_t n)
{
    uint32_t head = tx_head;
    uint32_t used = head - tx_tail;
    if (n > TX_SIZE - used)
    {
        link_uart_tx_refused++;
        return 0;
    }
    for (uint32_t i = 0; i < n; i++)
        tx_buf[(head + i) & (TX_SIZE - 1U)] = data[i];
    __DMB(); /* data before the new head is visible to the interrupt */
    tx_head = head + n;

    uint32_t mask = __get_PRIMASK();
    __disable_irq();
    USART2->CR1 |= USART_CR1_TXEIE_TXFNFIE;
    __set_PRIMASK(mask);
    return 1;
}

int32_t LinkUart_Read(void)
{
    uint32_t tail = rx_tail;
    if (tail == rx_head)
        return -1;
    uint8_t b = rx_buf[tail & (RX_SIZE - 1U)];
    rx_tail = tail + 1U;
    return b;
}

void USART2_IRQHandler(void)
{
    uint32_t isr = USART2->ISR;
    if (isr & (USART_ISR_ORE | USART_ISR_FE | USART_ISR_NE | USART_ISR_PE))
    {
        USART2->ICR = USART_ICR_ORECF | USART_ICR_FECF | USART_ICR_NECF | USART_ICR_PECF;
        link_uart_rx_errors++;
    }
    if (isr & USART_ISR_RXNE_RXFNE)
    {
        uint8_t b = (uint8_t)USART2->RDR; /* reading RDR clears RXNE */
        uint32_t head = rx_head;
        if (head - rx_tail < RX_SIZE)
        {
            rx_buf[head & (RX_SIZE - 1U)] = b;
            rx_head = head + 1U;
        }
        else
        {
            link_uart_rx_dropped++;
        }
    }
    if ((USART2->CR1 & USART_CR1_TXEIE_TXFNFIE) && (isr & USART_ISR_TXE_TXFNF))
    {
        uint32_t tail = tx_tail;
        if (tail != tx_head)
        {
            USART2->TDR = tx_buf[tail & (TX_SIZE - 1U)];
            tx_tail = tail + 1U;
        }
        else
        {
            USART2->CR1 &= ~USART_CR1_TXEIE_TXFNFIE; /* nothing left to send */
        }
    }
}
