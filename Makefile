MCU ?= atmega32a
F_CPU ?= 1000000UL
CC = avr-gcc
OBJCOPY = avr-objcopy
CFLAGS = -mmcu=$(MCU) -DF_CPU=$(F_CPU) -Os -std=gnu99 -Wall -Wextra

.PHONY: all servo clean
all: elevator.hex
servo: elevator-servo.hex

elevator.elf: main.c
	$(CC) $(CFLAGS) -o $@ $<
elevator-servo.elf: servo_variant.c
	$(CC) $(CFLAGS) -o $@ $<
%.hex: %.elf
	$(OBJCOPY) -O ihex -R .eeprom $< $@
clean:
	rm -f elevator.elf elevator.hex elevator-servo.elf elevator-servo.hex
