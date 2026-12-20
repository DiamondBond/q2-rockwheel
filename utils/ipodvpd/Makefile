#             __________               __   ___.
#   Open      \______   \ ____   ____ |  | _\_ |__   _______  ___
#   Source     |       _//  _ \_/ ___\|  |/ /| __ \ /  _ \  \/  /
#   Jukebox    |    |   (  <_> )  \___|    < | \_\ (  <_> > <  <
#   Firmware   |____|_  /\____/ \___  >__|_ \|___  /\____/__/\_ \
#                     \/            \/     \/    \/            \/
#
# ipodvpd: an iPod's description (SysInfoExtended) by SCSI INQUIRY only.
# "make" builds it (macOS); "make test" runs its host test, which also
# checks the classic's description as firmware/usbstack/usb_storage.c gives
# it, and compare_template.py.

CC ?= cc
CFLAGS += -std=gnu11 -Wall -W -O2
ROOT = ../..

ifeq ($(shell uname),Darwin)
LDLIBS = -framework CoreFoundation -framework IOKit
endif

ipodvpd: ipodvpd.c vpd.c vpd.h
	$(CC) $(CFLAGS) -o $@ ipodvpd.c vpd.c $(LDLIBS)

test-build/identity_part.c: $(ROOT)/firmware/usbstack/usb_storage.c \
		extract_identity.py
	@mkdir -p test-build
	python3 extract_identity.py $< $@

TEST_DEPS = test_vpd.c vpd.c vpd.h test-build/identity_part.c
TEST_FLAGS = -Wno-unused-function -Itest-build
TEST_INC = -I$(ROOT)/firmware/usbstack -I$(ROOT)/firmware/target/arm/s5l8702 \
	-Itest-include

# with the tree's ipod_sysinfo_6g.h, provisional: no identity
test-build/test_vpd: $(TEST_DEPS) $(ROOT)/firmware/usbstack/ipod_sysinfo_6g.h
	$(CC) $(CFLAGS) $(TEST_FLAGS) $(TEST_INC) -o $@ test_vpd.c vpd.c

# with a header as the script makes it from a classic's dump (made up here
# from the tree's template): the identity given
test-build/dump/ipod_sysinfo_6g.h: $(ROOT)/firmware/usbstack/ipod_sysinfo_6g.h \
		fill_template.py $(ROOT)/tools/ipod_sysinfo_template.py
	@mkdir -p test-build/dump
	python3 fill_template.py $< test-build/dump/SysInfoExtended
	python3 $(ROOT)/tools/ipod_sysinfo_template.py --classic \
		test-build/dump/SysInfoExtended $@

test-build/test_vpd_dump: $(TEST_DEPS) test-build/dump/ipod_sysinfo_6g.h
	$(CC) $(CFLAGS) $(TEST_FLAGS) -Itest-build/dump $(TEST_INC) -o $@ \
		test_vpd.c vpd.c

test: test-build/test_vpd test-build/test_vpd_dump
	./test-build/test_vpd
	./test-build/test_vpd_dump
	./test_compare_template.sh $(ROOT)/firmware/usbstack/ipod_sysinfo_5g.h

clean:
	rm -rf ipodvpd test-build

.PHONY: test clean
