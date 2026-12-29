#include "stm32l4xx.h"
#include "boot_meta.h"
#include <stddef.h>
#include <string.h>
#include <stdbool.h>

#define ACK 0x06U
#define NAK 0x15U
#define CMD_START 1U
#define CMD_DATA  2U
#define CMD_END   3U
#define CHUNK_SIZE 256U
#define MAX_PAYLOAD (CHUNK_SIZE + 4U)
#define CLOCK_HZ 4000000U
#define FLASH_ERRORS (FLASH_SR_OPERR | FLASH_SR_PROGERR | FLASH_SR_WRPERR | \
                      FLASH_SR_PGAERR | FLASH_SR_SIZERR | FLASH_SR_PGSERR | \
                      FLASH_SR_MISERR | FLASH_SR_FASTERR | FLASH_SR_RDERR | FLASH_SR_OPTVERR)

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

static uint32_t crc32(const uint8_t *data, uint32_t len)
{
    uint32_t crc = 0xFFFFFFFFU;
    while (len--) {
        crc ^= *data++;
        for (unsigned bit = 0; bit < 8; ++bit)
            crc = (crc >> 1) ^ ((crc & 1U) ? 0xEDB88320U : 0U);
    }
    return ~crc;
}

static uint32_t read_u32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1]<<8) |
           ((uint32_t)p[2]<<16) | ((uint32_t)p[3]<<24);
}

static bool flash_wait(void)
{
    uint32_t start = DWT->CYCCNT;
    while (FLASH->SR & FLASH_SR_BSY)
        if (expired(start, 1000U)) return false;
    return true;
}

static bool flash_unlock(void)
{
    if (FLASH->CR & FLASH_CR_LOCK) {
        FLASH->KEYR = 0x45670123U;
        FLASH->KEYR = 0xCDEF89ABU;
    }
    return !(FLASH->CR & FLASH_CR_LOCK);
}

static bool flash_erase_page(uint32_t page)
{
    if (page >= 128U || !flash_wait()) return false;
    FLASH->SR = FLASH_ERRORS | FLASH_SR_EOP;
    FLASH->CR = (FLASH->CR & ~(FLASH_CR_PNB_Msk | FLASH_CR_PG | FLASH_CR_MER1))
                | FLASH_CR_PER | (page << FLASH_CR_PNB_Pos);
    FLASH->CR |= FLASH_CR_STRT;
    bool ok = flash_wait() && !(FLASH->SR & FLASH_ERRORS);
    FLASH->CR &= ~FLASH_CR_PER;
    return ok;
}

/* STM32L4 flash is programmed in 8-byte double-words; write both halves,
 * wait for completion, check error flags, and verify by readback. */
static bool flash_write(uint32_t addr, const uint8_t data[8])
{
    if ((addr & 7U) || !flash_wait()) return false;
    FLASH->SR = FLASH_ERRORS | FLASH_SR_EOP;
    FLASH->CR |= FLASH_CR_PG;
    *(volatile uint32_t *)addr = read_u32(data);
    __ISB();
    *(volatile uint32_t *)(addr + 4U) = read_u32(data + 4);
    __DSB();
    bool ok = flash_wait() && !(FLASH->SR & FLASH_ERRORS);
    FLASH->CR &= ~FLASH_CR_PG;
    return ok && *(volatile uint32_t *)addr == read_u32(data) &&
           *(volatile uint32_t *)(addr + 4U) == read_u32(data + 4);
}

static bool meta_valid(const boot_meta_t *m)
{
    return m->magic == META_MAGIC && m->active_slot <= 1U &&
           m->slot_a_state == SLOT_CONFIRMED &&
           m->slot_a_size >= 8U && m->slot_a_size <= SLOT_A_SIZE &&
           (m->active_slot == 0U ||
            (m->slot_b_state == SLOT_CONFIRMED && m->slot_b_size >= 8U &&
             m->slot_b_size <= SLOT_B_SIZE)) &&
           crc32((const uint8_t *)m, offsetof(boot_meta_t, meta_crc)) == m->meta_crc;
}

/* Pick the newer valid metadata copy using wrap-safe unsigned generation diff. */
static bool meta_load(boot_meta_t *m, uint32_t *page)
{
    const boot_meta_t *a = (const boot_meta_t *)META_ADDR;
    const boot_meta_t *b = (const boot_meta_t *)META_BACKUP_ADDR;
    bool va = meta_valid(a), vb = meta_valid(b);
    if (!va && !vb) return false;
    uint32_t diff = vb && va ? b->generation - a->generation : 0U;
    bool use_b = vb && (!va || (diff != 0U && diff < 0x80000000U));
    *page = use_b ? META_BACKUP_ADDR : META_ADDR;
    *m = use_b ? *b : *a;
    return true;
}

static bool meta_save(boot_meta_t *m, uint32_t *current_page)
{
    uint32_t dest = *current_page == META_ADDR ? META_BACKUP_ADDR : META_ADDR;
    m->generation++;
    m->meta_crc = crc32((const uint8_t *)m, offsetof(boot_meta_t, meta_crc));
    if (!flash_unlock()) return false;
    bool ok = flash_erase_page(PAGE_OF(dest));
    const uint8_t *bytes = (const uint8_t *)m;
    for (uint32_t i = 0; ok && i < sizeof(*m); i += 8U)
        ok = flash_write(dest + i, bytes + i);
    FLASH->CR |= FLASH_CR_LOCK;
    if (!ok || !meta_valid((const boot_meta_t *)dest)) return false;
    *current_page = dest;
    return true;
}

static bool image_valid(uint32_t addr, uint32_t size, uint32_t max_size, uint32_t expected_crc)
{
    if (size < 8U || size > max_size) return false;
    uint32_t sp = *(const uint32_t *)addr;
    uint32_t rv = *(const uint32_t *)(addr + 4U);
    uint32_t entry = rv & ~1U;
    return sp > 0x20000000U && sp <= 0x20010000U && !(sp & 7U) &&
           (rv & 1U) && entry >= addr && entry < addr + size &&
           crc32((const uint8_t *)addr, size) == expected_crc;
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
    boot_meta_t m;
    uint32_t page;
    if (!meta_load(&m, &page) ||
        !image_valid(SLOT_A_ADDR, m.slot_a_size, SLOT_A_SIZE, m.slot_a_crc)) {
        uart_puts("FACTORY IMAGE REQUIRED\r\n");
        return false;
    }

    uint8_t frame[3U + MAX_PAYLOAD], dword[8];
    uint32_t size = 0, image_crc = 0, received = 0;
    uint32_t idle = DWT->CYCCNT;
    uart_puts("READY\r\n");

    while (!expired(idle, 10000U)) {
        uint16_t len = 0;
        int status = read_packet(frame, &len);
        if (!status) continue;
        if (status < 0) { uart_putc(NAK); continue; }
        idle = DWT->CYCCNT;

        if (frame[0] == CMD_START && len == 8U) {
            uint32_t requested = read_u32(frame + 3);
            uint32_t checksum = read_u32(frame + 7);
            if (requested < 8U || requested > SLOT_B_SIZE) {
                uart_putc(NAK); continue;
            }
            if (size) {
                uart_putc(received == 0 && size == requested && image_crc == checksum ? ACK : NAK);
                continue;
            }
            m.active_slot = 0;
            m.slot_b_state = SLOT_INVALID;
            m.slot_b_size = m.slot_b_crc = 0;
            if (!meta_save(&m, &page) || !flash_unlock()) {
                uart_putc(NAK); return false;
            }
            bool ok = true;
            uint32_t last = PAGE_OF(SLOT_B_ADDR + requested - 1U);
            for (uint32_t p = PAGE_OF(SLOT_B_ADDR); ok && p <= last; p++)
                ok = flash_erase_page(p);
            FLASH->CR |= FLASH_CR_LOCK;
            if (!ok) { uart_putc(NAK); return false; }
            size = requested;
            image_crc = checksum;
            idle = DWT->CYCCNT;
            uart_putc(ACK);
        } else if (frame[0] == CMD_DATA && size && len > 4U) {
            uint32_t offset = read_u32(frame + 3);
            uint32_t count = len - 4U;
            if (offset > size || count > size - offset || (offset & 7U) ||
                ((count & 7U) && offset + count != size)) {
                uart_putc(NAK); continue;
            }
            if (offset < received) {
                bool same = count <= received - offset &&
                            memcmp((const void *)(SLOT_B_ADDR + offset), frame + 7, count) == 0;
                uart_putc(same ? ACK : NAK);
                continue;
            }
            if (offset != received || !flash_unlock()) {
                uart_putc(NAK); continue;
            }
            bool ok = true;
            for (uint32_t i = 0; i < count && ok; i += 8U) {
                memset(dword, 0xFF, sizeof(dword));
                uint32_t n = count - i < 8U ? count - i : 8U;
                memcpy(dword, frame + 7 + i, n);
                ok = flash_write(SLOT_B_ADDR + offset + i, dword);
            }
            FLASH->CR |= FLASH_CR_LOCK;
            if (!ok) { uart_putc(NAK); return false; }
            received += count;
            uart_putc(ACK);
        } else if (frame[0] == CMD_END && len == 0 && size && received == size) {
            if (!image_valid(SLOT_B_ADDR, size, SLOT_B_SIZE, image_crc)) {
                uart_putc(NAK); return false;
            }
            m.active_slot = 1;
            m.slot_b_size = size;
            m.slot_b_crc = image_crc;
            m.slot_b_state = SLOT_CONFIRMED;
            if (!meta_save(&m, &page)) { uart_putc(NAK); return false; }
            uart_putc(ACK);
            uint32_t start = DWT->CYCCNT;
            while (!(USART2->ISR & USART_ISR_TC) && !expired(start, 100U)) {}
            NVIC_SystemReset();
        } else {
            uart_putc(NAK);
        }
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

    boot_meta_t m;
    uint32_t page;
    if (meta_load(&m, &page)) {
        if (m.active_slot == 1U &&
            image_valid(SLOT_B_ADDR, m.slot_b_size, SLOT_B_SIZE, m.slot_b_crc))
            jump_to_app(SLOT_B_ADDR);
        if (image_valid(SLOT_A_ADDR, m.slot_a_size, SLOT_A_SIZE, m.slot_a_crc))
            jump_to_app(SLOT_A_ADDR);
    }

    uart_puts("NO VALID IMAGE - RECOVER VIA SWD\r\n");
    for (;;) {
        GPIOB->ODR ^= 1U << 3;
        start = DWT->CYCCNT;
        while (!expired(start, 500U)) {}
    }
}

