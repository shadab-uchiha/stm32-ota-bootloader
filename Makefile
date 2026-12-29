# STM32CubeL4 distribution or separate CMSIS core and device checkouts.
CORE ?= $(CUBE)/Drivers/CMSIS
DEVICE ?= $(CUBE)/Drivers/CMSIS/Device/ST/STM32L4xx
TEMPLATES = $(DEVICE)/Source/Templates
STARTUP = $(TEMPLATES)/gcc/startup_stm32l432xx.s $(TEMPLATES)/system_stm32l4xx.c
ARCH = -mcpu=cortex-m4 -mthumb -mfpu=fpv4-sp-d16 -mfloat-abi=hard
FLAGS = $(ARCH) -DSTM32L432xx -Os -ffunction-sections -fdata-sections -I$(CORE)/Include -I$(DEVICE)/Include
LINK = --specs=nano.specs --specs=nosys.specs -Wl,--gc-sections
FLAGS += -Ibootloader/Inc

.PHONY: all boot factory update
all: boot factory update

build:
	mkdir build

boot: | build
	arm-none-eabi-gcc $(FLAGS) $(LINK) -Tbootloader/LinkerScript.ld -Wl,-Map=build/boot.map $(STARTUP) $(wildcard bootloader/Src/*.c) $(LIBS) -o build/boot.elf
	arm-none-eabi-objcopy -O binary build/boot.elf build/boot.bin
	arm-none-eabi-size build/boot.elf

factory: | build
	arm-none-eabi-gcc $(FLAGS) $(LINK) -Tapp/LinkerScript_SlotA.ld -Wl,-Map=build/factory.map $(STARTUP) app/Src/main.c bootloader/Src/boot_core.c bootloader/Src/flash_driver.c $(LIBS) -o build/factory.elf
	arm-none-eabi-objcopy -O binary build/factory.elf build/factory.bin
	arm-none-eabi-size build/factory.elf

update: | build
	arm-none-eabi-gcc $(FLAGS) $(LINK) -Tapp/LinkerScript_SlotB.ld -Wl,-Map=build/update.map $(STARTUP) app/Src/main.c bootloader/Src/boot_core.c bootloader/Src/flash_driver.c $(LIBS) -o build/update.elf
	arm-none-eabi-objcopy -O binary build/update.elf build/update.bin
	arm-none-eabi-size build/update.elf
