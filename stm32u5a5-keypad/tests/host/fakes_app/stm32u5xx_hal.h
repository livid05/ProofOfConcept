/* Stand-in for ST's HAL, used ONLY by the PC test of app.c (harness_app.c).
 * Pins are modelled by an IDR (input level) word per port; the test sets it.
 */
#ifndef FAKE_APP_STM32U5XX_HAL_H
#define FAKE_APP_STM32U5XX_HAL_H
#include <stdint.h>

typedef struct { uint32_t IDR; } GPIO_TypeDef;
extern GPIO_TypeDef fake_gpio_a, fake_gpio_b, fake_gpio_c;
#define GPIOA (&fake_gpio_a)
#define GPIOB (&fake_gpio_b)
#define GPIOC (&fake_gpio_c)

#define GPIO_PIN_0 ((uint16_t)0x0001)
#define GPIO_PIN_1 ((uint16_t)0x0002)
#define GPIO_PIN_2 ((uint16_t)0x0004)
#define GPIO_PIN_3 ((uint16_t)0x0008)
#define GPIO_PIN_4 ((uint16_t)0x0010)
#define GPIO_PIN_5 ((uint16_t)0x0020)
#define GPIO_PIN_6 ((uint16_t)0x0040)
#define GPIO_PIN_7 ((uint16_t)0x0080)
#define GPIO_PIN_13 ((uint16_t)0x2000)

typedef enum { GPIO_PIN_RESET = 0, GPIO_PIN_SET = 1 } GPIO_PinState;
typedef struct { uint32_t Pin, Mode, Pull, Speed, Alternate; } GPIO_InitTypeDef;
#define GPIO_MODE_INPUT 0x00000000U
#define GPIO_MODE_OUTPUT_PP 0x00000001U
#define GPIO_MODE_OUTPUT_OD 0x00000011U
#define GPIO_NOPULL 0x00000000U
#define GPIO_PULLUP 0x00000001U
#define GPIO_SPEED_FREQ_LOW 0x00000000U
#define LL_ADC_SAMPLINGTIME_5CYCLES 0U
#define LL_ADC_SAMPLINGTIME_12CYCLES 2U
#define LL_ADC_SAMPLINGTIME_20CYCLES 3U
#define LL_ADC_SAMPLINGTIME_68CYCLES 5U

#define __HAL_RCC_GPIOA_CLK_ENABLE() do { } while (0)
#define __HAL_RCC_GPIOB_CLK_ENABLE() do { } while (0)
#define __HAL_RCC_GPIOC_CLK_ENABLE() do { } while (0)

void HAL_GPIO_Init(GPIO_TypeDef *port, GPIO_InitTypeDef *init);
void HAL_GPIO_WritePin(GPIO_TypeDef *port, uint16_t pins, GPIO_PinState state);
uint32_t HAL_GetTick(void);
uint32_t __get_PRIMASK(void);
void __disable_irq(void);
void __set_PRIMASK(uint32_t mask);
void __WFI(void);
extern uint32_t SystemCoreClock;
#endif
