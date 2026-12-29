#include "stm32l4xx.h"
#include "update.h"
#include <stddef.h>
#include <string.h>
#include <stdbool.h>

#define ACK 0x06U
#define NAK 0x15U
#define CLOCK_HZ 4000000U

static void time_init(void)
{
    CoreDebug->DEMCR |= CoreDebug_DEMCR_TRCENA_Msk;
    DWT->CYCCNT = 0;
    DWT->CTRL |= DWT_CTRL_CYCCNTENA_Msk;
}

static bool expired(uint32_t start, uint32_t ms)
{
    return (uint32_t)(DWT->CYCCNT - start) >= ms * (CLOCK_HZ / 1000U);
}

static void uart_init(void)
{
    RCC->AHB2ENR |= RCC_AHB2ENR_GPIOAEN;
    RCC->APB1ENR1 |= RCC_APB1ENR1_USART2EN;
    GPIOA->MODER = (GPIOA->MODER & ~((3U<<4) | (3U<<30))) | (2U<<4) | (2U<<30);
    GPIOA->AFR[0] = (GPIOA->AFR[0] & ~(15U<<8)) | (7U<<8);
    GPIOA->AFR[1] = (GPIOA->AFR[1] & ~(15U<<28)) | (3U<<28);
    USART2->CR1 = 0;
    USART2->BRR = (CLOCK_HZ + 57600U) / 115200U;
    USART2->CR1 = USART_CR1_TE | USART_CR1_RE | USART_CR1_UE;
}

static void uart_putc(uint8_t c)
{
    uint32_t start = DWT->CYCCNT;
    while (!(USART2->ISR & USART_ISR_TXE))
        if (expired(start, 100U)) return;
    USART2->TDR = c;
}

static void uart_puts(const char *s)
{
    while (*s) uart_putc((uint8_t)*s++);
}

static int uart_getc(uint32_t timeout_ms)
{
    uint32_t start = DWT->CYCCNT;
    do {
        uint32_t flags = USART2->ISR;
        if (flags & (USART_ISR_ORE | USART_ISR_FE | USART_ISR_NE)) {
            if (flags & USART_ISR_RXNE) (void)USART2->RDR;
            USART2->ICR = USART_ICR_ORECF | USART_ICR_FECF | USART_ICR_NCF;
        } else if (flags & USART_ISR_RXNE) {
            return (int)(USART2->RDR & 0xFFU);
        }
    } while (!expired(start, timeout_ms));
    return -1;
}

__attribute__((naked, noreturn))
static void start_app(uint32_t sp, uint32_t rv)
{
    __asm volatile ("msr msp, r0\n"
                    "cpsie i\n"
                    "bx r1\n");
}

/* Silence bootloader interrupts/peripherals, relocate VTOR, then switch MSP
 * and branch to the application reset handler. */
static void jump_to_app(uint32_t addr)
{
    uint32_t sp = *(const uint32_t *)addr;
    uint32_t rv = *(const uint32_t *)(addr + 4U);
    __disable_irq();
    USART2->CR1 = 0;
    SysTick->CTRL = SysTick->LOAD = SysTick->VAL = 0;
    SCB->ICSR = SCB_ICSR_PENDSTCLR_Msk | SCB_ICSR_PENDSVCLR_Msk;
    for (unsigned i = 0; i < 8; i++) {
        NVIC->ICER[i] = 0xFFFFFFFFU;
        NVIC->ICPR[i] = 0xFFFFFFFFU;
    }
    SCB->VTOR = addr;
    __DSB();
    __ISB();
    start_app(sp, rv);
}

static bool read_bytes(uint8_t *buf, uint16_t len)
{
    for (uint16_t i = 0; i < len; i++) {
        int c = uart_getc(200U);
        if (c < 0) return false;
        buf[i] = (uint8_t)c;
    }
    return true;
}

static int read_packet(uint8_t *frame, uint16_t *length)
{
    int c = uart_getc(100U);
    if (c < 0) return 0;
    if (c != 0xAA) return 0;
    if (uart_getc(200U) != 0x55) return -1;
    if (!read_bytes(frame, 3)) return -1;
    *length = (uint16_t)frame[1] | ((uint16_t)frame[2] << 8);
    if (*length > MAX_PAYLOAD) return -1;
    uint8_t checksum[4];
    if (!read_bytes(frame + 3, *length) || !read_bytes(checksum, 4)) return -1;
    return crc32(frame, 3U + *length) == read_u32(checksum) ? 1 : -1;
}

static bool update(void)
{
    update_session_t session;
    if (!update_begin(&session)) {
        uart_puts("FACTORY IMAGE REQUIRED\r\n");
        return false;
    }
    uint8_t frame[3U + MAX_PAYLOAD];
    uint32_t idle = DWT->CYCCNT;
    uart_puts("READY\r\n");

    while (!expired(idle, 10000U)) {
        uint16_t len = 0;
        int status = read_packet(frame, &len);
        if (!status) continue;
        if (status < 0) { uart_putc(NAK); continue; }
        idle = DWT->CYCCNT;

        enum update_result result = update_frame(&session, frame, len);
        uart_putc(result == UPDATE_ACK || result == UPDATE_COMMITTED ? ACK : NAK);
        if (result == UPDATE_ABORT) return false;
        if (result == UPDATE_COMMITTED) {
            uint32_t start = DWT->CYCCNT;
            while (!(USART2->ISR & USART_ISR_TC) && !expired(start, 100U)) {}
            NVIC_SystemReset();
        }
        idle = DWT->CYCCNT;
    }
    return false;
}

int main(void)
{
    time_init();
    /* Disable flash data cache during erase/program/readback. */
    FLASH->ACR &= ~FLASH_ACR_DCEN;
    FLASH->ACR |= FLASH_ACR_DCRST;
    FLASH->ACR &= ~FLASH_ACR_DCRST;
    uart_init();
    RCC->AHB2ENR |= RCC_AHB2ENR_GPIOBEN;
    GPIOB->MODER = (GPIOB->MODER & ~(3U << 6)) | (1U << 6);

    uint32_t start = DWT->CYCCNT;
    while (!expired(start, 2000U)) {
        if (uart_getc(20U) == 'U') {
            update();
            break;
        }
    }

    uint32_t target = boot_select();
    if (target) jump_to_app(target);

    uart_puts("NO VALID IMAGE - RECOVER VIA SWD\r\n");
    for (;;) {
        GPIOB->ODR ^= 1U << 3;
        start = DWT->CYCCNT;
        while (!expired(start, 500U)) {}
    }
}
