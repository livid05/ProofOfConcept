/* link_uart.h - USART2 to the nRF52840 radio board, interrupt driven.
 * PA2 = TX (to the nRF's RX), PA3 = RX (from the nRF's TX), 8N1.
 * Transmit and receive go through ring buffers, so LinkUart_Write never waits
 * for the wire: a full buffer refuses the whole frame instead of sending part.
 */
#ifndef LINK_UART_H
#define LINK_UART_H

#include <stdint.h>

void LinkUart_Init(uint32_t baud);
/* Queue n bytes. Returns 1 if all were queued, 0 (nothing queued) if there is no room. */
uint8_t LinkUart_Write(const uint8_t *data, uint32_t n);
/* Next received byte, or -1 if none is waiting. */
int32_t LinkUart_Read(void);

extern volatile uint32_t link_uart_rx_dropped; /* receive buffer was full */
extern volatile uint32_t link_uart_rx_errors;  /* framing, noise or overrun */
extern volatile uint32_t link_uart_tx_refused; /* frames refused, buffer full */

#endif
