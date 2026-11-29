#include "stm32l4xx.h"

static void uart_init(void){
    RCC->AHB2ENR  |= RCC_AHB2ENR_GPIOAEN;
    RCC->APB1ENR1 |= RCC_APB1ENR1_USART2EN;
    GPIOA->MODER = (GPIOA->MODER & ~(3U<<4)) | (2U<<4);
    GPIOA->AFR[0] = (GPIOA->AFR[0] & ~(0xFU<<8)) | (7U<<8);
    USART2->BRR  = 0x0023U;
    USART2->CR1  = USART_CR1_TE | USART_CR1_UE;
}
static void uart_putc(char c){ while(!(USART2->ISR & USART_ISR_TXE)); USART2->TDR = c; }
static void uart_puts(const char *s){ while(*s) uart_putc(*s++); }
static void spin(uint32_t n){ while(n--) __NOP(); }

int main(void){
    SCB->VTOR = 0x08023000UL;
    __enable_irq();
    uart_init();
    RCC->AHB2ENR |= RCC_AHB2ENR_GPIOBEN;
    GPIOB->MODER = (GPIOB->MODER & ~(3U<<6)) | (1U<<6);
    for(;;){
        uart_puts("App v2 running from Slot B (OTA!)\r\n");
        GPIOB->ODR ^= (1U<<3);
        spin(240000U);
    }
}
