#include "stm32l4xx.h"
#include "boot_meta.h"

#define ACK 0x06U
#define NAK 0x15U
#define CMD_START 0x01U
#define CMD_DATA  0x02U
#define CMD_END   0x03U

static void uart_init(void) {
    RCC->AHB2ENR  |= RCC_AHB2ENR_GPIOAEN;
    RCC->APB1ENR1 |= RCC_APB1ENR1_USART2EN;
    GPIOA->MODER = (GPIOA->MODER & ~(3U<<4 | 3U<<30)) | (2U<<4 | 2U<<30);
    GPIOA->AFR[0] = (GPIOA->AFR[0] & ~(0xFU<<8))  | (7U<<8);
    GPIOA->AFR[1] = (GPIOA->AFR[1] & ~(0xFU<<28)) | (3U<<28);
    USART2->BRR  = 0x0023U;
    USART2->CR1  = USART_CR1_TE | USART_CR1_RE | USART_CR1_UE;
}
static void uart_putc(uint8_t c) { while(!(USART2->ISR & USART_ISR_TXE)); USART2->TDR = c; }
static void uart_puts(const char *s) { while(*s) uart_putc((uint8_t)*s++); }
static int  uart_getc(uint32_t spins) {
    while(spins--) { if(USART2->ISR & USART_ISR_RXNE) return (int)(USART2->RDR & 0xFFU); }
    return -1;
}

static uint32_t crc32_sw(const uint8_t *data, uint32_t length)
{
    uint32_t crc = 0xFFFFFFFFU;

    while (length--) {
        crc ^= *data++;

        for (int bit = 0; bit < 8; bit++) {
            if (crc & 1U)
                crc = (crc >> 1) ^ 0xEDB88320U;
            else
                crc = crc >> 1;
        }
    }
    return ~crc;
}

static void flash_unlock(void) {
    if(FLASH->CR & FLASH_CR_LOCK) {
        FLASH->KEYR = 0x45670123U;
        FLASH->KEYR = 0xCDEF89ABU;
    }
}
static void flash_erase_page(uint32_t page) {
    while(FLASH->SR & FLASH_SR_BSY);
    FLASH->SR = FLASH->SR;
    FLASH->CR = (FLASH->CR & ~(FLASH_CR_PNB_Msk | FLASH_CR_PG | FLASH_CR_MER1))
              | FLASH_CR_PER | ((page << FLASH_CR_PNB_Pos) & FLASH_CR_PNB_Msk);
    FLASH->CR |= FLASH_CR_STRT;
    while(FLASH->SR & FLASH_SR_BSY);
    FLASH->CR &= ~FLASH_CR_PER;
}
static int flash_write_dword(uint32_t addr, uint64_t data) {
    while(FLASH->SR & FLASH_SR_BSY);
    FLASH->SR = FLASH->SR;
    FLASH->CR |= FLASH_CR_PG;
    *(volatile uint32_t *)addr       = (uint32_t)data;
    *(volatile uint32_t *)(addr + 4U) = (uint32_t)(data >> 32);
    __DSB();
    while(FLASH->SR & FLASH_SR_BSY);
    FLASH->CR &= ~FLASH_CR_PG;
    return (*(volatile uint64_t *)addr == data) ? 0 : -1;
}

static int meta_load(boot_meta_t *m) {
    const boot_meta_t *fm = (const boot_meta_t *)META_ADDR;
    if(fm->magic != META_MAGIC) return -1;
    if(crc32_sw((const uint8_t *)fm, 36U) != fm->meta_crc) return -1;
    *m = *fm; return 0;
}
static void meta_save(const boot_meta_t *m) {
    flash_unlock();
    flash_erase_page(PAGE_OF(META_ADDR));
    const uint64_t *p = (const uint64_t *)m;
    for(uint32_t i = 0; i < (sizeof(boot_meta_t) / 8U); i++) {
        flash_write_dword(META_ADDR + i * 8U, p[i]);
    }
}

typedef void (*pFunction)(void);
static void jump_to_app(uint32_t addr) {
    uint32_t msp = *(volatile uint32_t *)addr;
    uint32_t rv  = *(volatile uint32_t *)(addr+4U);
    if(msp < 0x20000000U || msp > 0x20010000U) return;
    if(!(rv & 1U)) return;
    __disable_irq();
    SysTick->CTRL = SysTick->LOAD = SysTick->VAL = 0;
    for(int i=0;i<8;i++) { NVIC->ICER[i]=0xFFFFFFFFU; NVIC->ICPR[i]=0xFFFFFFFFU; }
    SCB->VTOR = addr; __DSB(); __ISB();
    __set_MSP(msp);
    ((pFunction)rv)();
    for(;;);
}
static void led_init(void) { RCC->AHB2ENR |= RCC_AHB2ENR_GPIOBEN; GPIOB->MODER=(GPIOB->MODER&~(3U<<6))|(1U<<6); }
static void blink_slow(void) { for(;;) { GPIOB->ODR^=(1U<<3); for(volatile int i=0;i<2000000;i++); } }

static uint32_t read_u32_le(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1]<<8) | ((uint32_t)p[2]<<16) | ((uint32_t)p[3]<<24);
}

static int read_bytes(uint8_t *buffer, uint16_t length)
{
    for (uint16_t i = 0; i < length; i++) {
        int byte = uart_getc(200000U);
        if (byte < 0)
            return 0;
        buffer[i] = (uint8_t)byte;
    }
    return 1;
}

static int read_packet(uint8_t *frame, uint16_t *length)
{
    int byte = uart_getc(100000U);
    if (byte < 0) {
        GPIOB->ODR ^= (1U << 3);
        return 0;
    }
    if (byte != 0xAA || uart_getc(200000U) != 0x55)
        return 0;

    if (!read_bytes(frame, 3U))
        return -1;

    *length = (uint16_t)frame[1] | ((uint16_t)frame[2] << 8);
    if (*length > 256U)
        return -1;

    uint8_t received_crc[4];
    if (!read_bytes(frame + 3, *length) || !read_bytes(received_crc, 4U))
        return -1;

    if (crc32_sw(frame, 3U + *length) != read_u32_le(received_crc))
        return -1;

    return 1;
}

static void ota_update_loop(void)
{
    uint8_t frame[3 + 264];
    uint32_t firmware_size = 0, image_crc = 0, write_offset = 0;
    uart_putc('R');

    for (;;) {
        uint16_t len;
        int status = read_packet(frame, &len);
        if (status < 0) {
            uart_putc(NAK);
            continue;
        }
        if (status == 0)
            continue;

        uint8_t cmd = frame[0];

        if(cmd == CMD_START && len == 8U) {
            firmware_size = read_u32_le(&frame[3]);
            image_crc    = read_u32_le(&frame[7]);
            if(firmware_size == 0U || firmware_size > (116U * 1024U)) { uart_putc(NAK); continue; }
            flash_unlock();
            uint32_t first_p = PAGE_OF(SLOT_B_ADDR);
            uint32_t last_p  = PAGE_OF(SLOT_B_ADDR + firmware_size - 1U);
            for(uint32_t p = first_p; p <= last_p; p++) flash_erase_page(p);
            write_offset = 0;
            uart_putc(ACK);
        } else if(cmd == CMD_DATA) {
            uint16_t padded = (len + 7U) & ~7U;
            for(uint16_t i = len; i < padded; i++) frame[3U + i] = 0xFFU;
            flash_unlock();
            for(uint16_t i = 0; i < padded; i += 8U) {
                uint64_t dw = (uint64_t)read_u32_le(&frame[3U + i])
                            | ((uint64_t)read_u32_le(&frame[3U + i + 4U]) << 32);
                flash_write_dword(SLOT_B_ADDR + write_offset, dw);
                write_offset += 8U;
            }
            GPIOB->ODR ^= (1U<<3);
            uart_putc(ACK);
        } else if(cmd == CMD_END) {
            if(crc32_sw((const uint8_t *)SLOT_B_ADDR, firmware_size) != image_crc) {
                uart_putc(NAK);
                continue;
            }
            boot_meta_t m = {0};
            if(meta_load(&m) != 0) {
                m.magic = META_MAGIC;
                m.slot_a_state = SLOT_EMPTY;
            }
            m.active_slot   = 1U;
            m.slot_b_size   = firmware_size;
            m.slot_b_crc    = image_crc;
            m.slot_b_state  = SLOT_CONFIRMED;
            m.boot_attempts = 0U;
            m.meta_crc      = crc32_sw((const uint8_t *)&m, 36U);
            meta_save(&m);
            uart_putc(ACK);
            while(!(USART2->ISR & USART_ISR_TC));
            NVIC_SystemReset();
        } else {
            uart_putc(NAK);
        }
    }
}

int main(void) {
    led_init();
    uart_init();
    uart_puts("\r\n[BOOT] listening 2s for 'U'...\r\n");
    if(uart_getc(2000000U)=='U') {
        uart_puts("[BOOT] UPDATE MODE\r\n");
        ota_update_loop();
    }
    boot_meta_t m;
    if(meta_load(&m)!=0) { uart_puts("[BOOT] no valid meta\r\n"); blink_slow(); }
    uint32_t addr = m.active_slot ? SLOT_B_ADDR : SLOT_A_ADDR;
    uint32_t st   = m.active_slot ? m.slot_b_state : m.slot_a_state;
    if(st!=SLOT_CONFIRMED) { uart_puts("[BOOT] not confirmed\r\n"); blink_slow(); }
    uart_puts("[BOOT] jumping to app\r\n");
    jump_to_app(addr);
    blink_slow();
}
