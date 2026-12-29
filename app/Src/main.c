#include "stm32l4xx.h"
#include "boot_core.h"

extern uint32_t __app_start__;

static void uart_init(void)
{
    RCC->AHB2ENR |= RCC_AHB2ENR_GPIOAEN;
    RCC->APB1ENR1 |= RCC_APB1ENR1_USART2EN;
    GPIOA->MODER = (GPIOA->MODER & ~(3U << 4)) | (2U << 4);
    GPIOA->AFR[0] = (GPIOA->AFR[0] & ~(15U << 8)) | (7U << 8);
    USART2->CR1 = 0;
    USART2->BRR = 35U;
    USART2->CR1 = USART_CR1_TE | USART_CR1_UE;
}

static void uart_puts(const char *s)
{
    while (*s) {
        while (!(USART2->ISR & USART_ISR_TXE)) {}
        USART2->TDR = (uint8_t)*s++;
    }
}

int main(void)
{
    uint32_t origin = (uint32_t)&__app_start__;
    SCB->VTOR = origin;
    __DSB();
    __ISB();
    uart_init();
    RCC->AHB2ENR |= RCC_AHB2ENR_GPIOBEN;
    GPIOB->MODER = (GPIOB->MODER & ~(3U << 6)) | (1U << 6);
    if (origin == SLOT_B_ADDR && !boot_confirm(origin)) uart_puts("Confirmation failed\r\n");
    for (;;) {
        uart_puts(origin == 0x08006800U ? "Factory Slot A running\r\n" : "Updated Slot B running\r\n");
        GPIOB->ODR ^= 1U << 3;
        for (volatile uint32_t i = 0; i < 240000U; i++) {}
    }
}

