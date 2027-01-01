# SPDX-License-Identifier: MPL-2.0
# brcm-emmc.device.kmod for AmigaOS 4. "make docker" builds it in Marlon Beijer's cross compiler image,
# "make test" runs the card code on the PC.
NAME = brcm-emmc.device
VERSION = 0
REVISION = 2
DATE = 1.1.2027
IMAGE = amigadev/crosstools:ppc-amigaos

CC = ppc-amigaos-gcc
CFLAGS = -std=gnu17 -O2 -mcpu=750 -ffreestanding -fno-common -fno-pic -msdata=none -fno-unwind-tables \
	-fno-asynchronous-unwind-tables -Wall -Wextra -Werror -Iinclude -DLIBRARY_NAME='"$(NAME)"' \
	-DLIBRARY_VERSION=$(VERSION) -DLIBRARY_REVISION=$(REVISION) \
	-DVERSION_STRING='"$(NAME) $(VERSION).$(REVISION) ($(DATE))\r\n"'
LDFLAGS = -nostdlib -nostartfiles -Wl,--emit-relocs,--strip-debug,-e,0 -Wl,-Tsrc/os4/module.lds

OBJECTS = $(addprefix build/,resident.o device.o disks.o registers.o io.o scsi.o sdcard.o partition.o config.o memory.o)
HEADERS = $(wildcard include/*.h)

build/$(NAME).kmod: $(OBJECTS) src/os4/module.lds
	$(CC) $(LDFLAGS) -o $@ $(OBJECTS) -lgcc

build/%.o: src/os4/%.c $(HEADERS) Makefile | build
	$(CC) $(CFLAGS) -c -o $@ $<

build/%.o: src/%.c $(HEADERS) Makefile | build
	$(CC) $(CFLAGS) -c -o $@ $<

build:
	mkdir -p build

docker:
	docker run --rm --network none -u "$$(id -u):$$(id -g)" -v "$(CURDIR):/w" -w /w $(IMAGE) make

test: | build
	gcc -std=gnu17 -g -fsanitize=address,undefined -Wall -Wextra -DSD_TEST -Iinclude -o build/test tests/sdcard.c src/sdcard.c
	gcc -std=gnu17 -g -fsanitize=address,undefined -Wall -Wextra -Iinclude -o build/test_config tests/config.c src/config.c
	build/test
	build/test_config

.PHONY: docker test
