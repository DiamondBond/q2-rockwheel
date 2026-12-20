#             __________               __   ___.
#   Open      \______   \ ____   ____ |  | _\_ |__   _______  ___
#   Source     |       _//  _ \_/ ___\|  |/ /| __ \ /  _ \  \/  /
#   Jukebox    |    |   (  <_> )  \___|    < | \_\ (  <_> > <  <
#   Firmware   |____|_  /\____/ \___  >__|_ \|___  /\____/__/\_ \
#                     \/            \/     \/    \/            \/
#
# Tests on the Mac: the firmware's own sources built for the host with clang,
# AddressSanitizer and UBSan, the firmware they call stubbed; and the codecs
# through warble against fixtures made by codecs/make_fixtures.sh.
#
#   make -C tests check          everything; non-zero on a failure
#   make -C tests check-keys     the sort and album keys
#   make -C tests check-itunesdb iTunesDB and ArtworkDB, whole and damaged
#   make -C tests check-covers   the prepared covers' sums and tables
#   make -C tests check-rebuild  Rebuild Synced Covers from the choice to
#                                the last sync, cuts and full disks among
#                                them
#   make -C tests check-noise    a cover or bytes that aren't one
#                                (cover_noise.c)
#   make -C tests check-codecs   the codecs through warble
#   make -C tests check-compilations
#                                the parsers' compilation marks, through
#                                warble
#   make -C tests check-genres   Listening History's genre splitter and
#                                lookup, and the table tools/genretable
#                                makes
#   make -C tests check-genres-tags
#                                the parsers' every genre value
#                                (METADATA_ALL_GENRES), through warble
#   make -C tests check-comments the comment Album Notes reads whole from
#                                the file, where the parsers place it,
#                                through warble
#   make -C tests check-tag-walks
#                                the parsers' walks over a file's atoms
#                                and chunks, nested or going back, with
#                                the iPod's lseek()
#   make -C tests check-codec-walks
#                                the codecs' own walks, nested or going
#                                back, through warble
#   make -C tests check-wheel    the click wheel's policy, and its drivers
#                                against 1be9ae95b6's (wheel/ref)
#   make -C tests check-disk     the "disk free, don't wake it" predicate
#   make -C tests check-ata      what a drive's IDENTIFY says of flash,
#                                against BASE's rules (ata/ref)
#   make -C tests check-atawait  how long the ATA drivers' waits let a
#                                thread keep the CPU, against BASE's
#   make -C tests check-mount    disk.c's mount of disk images against
#                                BASE's, on the classic, Video and photo;
#                                fat.c's of a volume by its FSInfo
#   make -C tests check-fatsearch
#                                fat.c's search for a free cluster on a
#                                large FAT, against BASE's
#   make -C tests check-lines    the playlists' readers of their lines
#                                against BASE's (lines/ref)
#   make -C tests check-panic    the crash record, its copies and their vote
#   make -C tests check-hang     the hang catcher's detectors, phases and holds
#   make -C tests check-fw       file_write.c with each operation failing or
#                                cut
#   make -C tests check-orders   the Songs orders' sort from a hint, and its
#                                proof
#   make -C tests check-bar      a bar's slider's place and the skins'
#                                percentages, against the old 32-bit maths
#   make -C tests check-iap      libiap's lingoes against a platform the
#                                test plays; a car's lists (lingo 4)
#                                through platform.c, from a database the
#                                test plays and a playlists' folder
#   make -C tests check-iap2     iAP2's link layer and control session
#                                against a car the test plays; the car
#                                table's copy on the disk
#   make -C tests check-usblog   a host's USB requests in the accessory log
#   make -C tests check-usbfallback
#                                USB Drive's fallback to a plain drive, its
#                                clock and its notes
#   make -C tests clean
#
# Built under tests/build. The sources are built with the simulator's
# configuration of the iPod Video (include/autoconf.h), as the simulator
# builds them, but with buflib's malloc backend, so that ASan sees each
# allocation on its own. include/autoconf.h is configure's output, kept: made
# again when configure's template of it changes.
#
# The references check-disk, check-ata, check-atawait, check-mount,
# check-fatsearch and check-lines take out of git at their BASE come from the
# tree's own repository. In a copy of a checkout's files, without .git,
# TESTS_GIT names a checkout to read them from, which nothing writes to:
# make -C tests check TESTS_GIT=<checkout>
#
# Needs Xcode's Command Line Tools; check-codecs also SDL2's headers and
# sdl2-config (Homebrew's sdl2), which configure asks for and warble.c
# includes. The library itself isn't linked (lib/sdl_stub.c).

ROOT    := $(abspath $(CURDIR)/..)
TESTS   := $(CURDIR)
BUILD   := $(TESTS)/build
OBJ     := $(BUILD)/obj

HOST_CC ?= clang
PYTHON  ?= python3

# Every error ends the test, but for those ubsan.supp lists: an alignment
# error is reported by a handler that can go on, which reads the list
SANITIZE := -fsanitize=address,undefined -fno-sanitize-recover=all \
            -fsanitize-recover=alignment -fno-omit-frame-pointer
export UBSAN_OPTIONS := suppressions=$(TESTS)/ubsan.supp:halt_on_error=1:print_stacktrace=1
export ASAN_OPTIONS := suppressions=$(TESTS)/asan.supp

SIM_INC := -I$(TESTS)/include -I$(TESTS)/lib \
	-I$(ROOT)/firmware/target/arm/ipod/video \
	-I$(ROOT)/firmware/target/hosted/sdl -I$(ROOT)/firmware/target/hosted \
	-I$(ROOT)/firmware/target/arm/ipod -I$(ROOT)/firmware/target/arm/pp \
	-I$(ROOT)/firmware/target/arm -I$(ROOT)/firmware \
	-I$(ROOT)/firmware/export -I$(ROOT)/firmware/drivers \
	-I$(ROOT)/firmware/include -I$(ROOT)/firmware/kernel/include \
	-I$(ROOT)/apps -I$(ROOT)/apps/gui -I$(ROOT)/apps/recorder \
	-I$(ROOT)/apps/radio -I$(ROOT)/lib/rbcodec -I$(ROOT)/lib/rbcodec/codecs \
	-I$(ROOT)/lib/rbcodec/dsp -I$(ROOT)/lib/rbcodec/metadata \
	-I$(ROOT)/lib/fixedpoint -I$(ROOT)/lib/skin_parser \
	-I$(ROOT)/lib/tlsf/src -I$(ROOT)/uisimulator/common
SIM_DEF := -DROCKBOX -DMEMORYSIZE=64 -DIPOD_VIDEO -DTARGET_ID=15 \
	-DTARGET_NAME=\"ipodvideo\" -DSIMULATOR -DHAVE_UTF8_NORMALIZE \
	-DCONFIG_BUFLIB_BACKEND=1 -D_FORTIFY_SOURCE=0

CFLAGS := -std=gnu11 -g -O1 $(SANITIZE) $(SIM_INC) $(SIM_DEF) \
	-Wno-pointer-sign -Wno-unknown-warning-option
LDFLAGS := $(SANITIZE)

# the firmware's sources the tests link, as they are
FIRMWARE_SRC := firmware/common/unicode.c firmware/common/pathfuncs.c \
	firmware/common/crc32.c firmware/common/strmemccpy.c \
	firmware/core_alloc.c firmware/buflib_malloc.c \
	lib/fixedpoint/fixedpoint.c apps/sortkey.c
FIRMWARE_OBJ := $(addprefix $(OBJ)/,$(FIRMWARE_SRC:.c=.o))
# the tests' own: the checks, and the firmware the sources call, with
# file_write.c as it is
LIB_OBJ := $(OBJ)/lib/check.o $(OBJ)/lib/stubs.o $(OBJ)/lib/simfs.o \
	$(OBJ)/apps/file_write.o

.PHONY: all check check-keys check-itunesdb check-covers check-rebuild \
	check-noise check-history-sort \
	check-codecs check-atawait check-fatsearch \
	check-wheel check-disk check-ata check-mount check-lines check-panic \
	check-hang check-fw check-orders check-bar check-iap check-iap2 \
	check-usblog check-usbfallback check-compilations check-genres \
	check-genres-tags check-comments check-tag-walks check-codec-walks clean
all: $(BUILD)/test_keys $(BUILD)/test_itunesdb $(BUILD)/test_covers \
	$(BUILD)/test_rebuild \
	$(BUILD)/test_cover_noise \
	$(BUILD)/test_wheel $(BUILD)/test_panic_record $(BUILD)/test_hang \
	$(BUILD)/test_fw $(BUILD)/test_orders $(BUILD)/test_skin_ratio \
	$(BUILD)/test_iap $(BUILD)/test_iap_db $(BUILD)/test_iap2 \
	$(BUILD)/test_iap2_copy \
	$(BUILD)/test_usb_acclog $(BUILD)/test_usb_fallback $(BUILD)/test_genres \
	$(BUILD)/test_tag_walks

check: check-keys check-itunesdb check-covers check-rebuild check-noise \
	check-wheel \
	check-codecs check-atawait check-fatsearch \
	check-compilations check-disk check-ata check-mount check-lines \
	check-panic check-hang check-fw check-orders check-bar check-iap \
	check-iap2 check-usblog check-usbfallback check-genres check-genres-tags \
	check-history-sort \
	check-comments check-tag-walks check-codec-walks

$(OBJ)/%.o: $(ROOT)/%.c
	@mkdir -p $(dir $@)
	@echo CC $(subst $(ROOT)/,,$<)
	@$(HOST_CC) $(CFLAGS) -MMD -c $< -o $@

$(OBJ)/lib/%.o: $(TESTS)/lib/%.c
	@mkdir -p $(dir $@)
	@echo CC $(subst $(ROOT)/,,$<)
	@$(HOST_CC) $(CFLAGS) -MMD -c $< -o $@

$(OBJ)/keys/%.o: $(TESTS)/keys/%.c
	@mkdir -p $(dir $@)
	@echo CC $(subst $(ROOT)/,,$<)
	@$(HOST_CC) $(CFLAGS) -MMD -c $< -o $@

$(OBJ)/covers/%.o: $(TESTS)/covers/%.c
	@mkdir -p $(dir $@)
	@echo CC $(subst $(ROOT)/,,$<)
	@$(HOST_CC) $(CFLAGS) -MMD -c $< -o $@

$(OBJ)/noise/%.o: $(TESTS)/noise/%.c
	@mkdir -p $(dir $@)
	@echo CC $(subst $(ROOT)/,,$<)
	@$(HOST_CC) $(CFLAGS) -MMD -c $< -o $@

$(OBJ)/panic/%.o: $(TESTS)/panic/%.c
	@mkdir -p $(dir $@)
	@echo CC $(subst $(ROOT)/,,$<)
	@$(HOST_CC) $(CFLAGS) -MMD -c $< -o $@

$(OBJ)/itunesdb/%.o: $(TESTS)/itunesdb/%.c
	@mkdir -p $(dir $@)
	@echo CC $(subst $(ROOT)/,,$<)
	@$(HOST_CC) $(CFLAGS) -MMD -c $< -o $@

$(OBJ)/rebuild/%.o: $(TESTS)/rebuild/%.c
	@mkdir -p $(dir $@)
	@echo CC $(subst $(ROOT)/,,$<)
	@$(HOST_CC) $(CFLAGS) -MMD -c $< -o $@

# The keys: sortkey.c, album_years.c's album_date_order() and itunesdb.c's
# itunesdb_album_key()
$(BUILD)/test_keys: $(OBJ)/keys/test_keys.o $(OBJ)/apps/album_years.o \
		$(OBJ)/apps/itunesdb.o $(OBJ)/apps/covers_table.o \
		$(OBJ)/apps/cover_noise.o $(FIRMWARE_OBJ) \
		$(LIB_OBJ)
	@echo LD $(notdir $@)
	@$(HOST_CC) $(LDFLAGS) -o $@ $^

check-keys: $(BUILD)/test_keys
	@$(BUILD)/test_keys

# iTunesDB and ArtworkDB: test_itunesdb.c builds itunesdb.c itself, to reach
# its parser's static functions
$(BUILD)/test_itunesdb: $(OBJ)/itunesdb/test_itunesdb.o \
		$(OBJ)/apps/covers_table.o $(OBJ)/apps/cover_noise.o \
		$(FIRMWARE_OBJ) $(LIB_OBJ)
	@echo LD $(notdir $@)
	@$(HOST_CC) $(LDFLAGS) -o $@ $^

# Rebuild Synced Covers: test_rebuild.c builds itunesdb.c itself, as
# test_itunesdb.c does, with synced_covers.c as it is
$(BUILD)/test_rebuild: $(OBJ)/rebuild/test_rebuild.o \
		$(OBJ)/apps/synced_covers.o $(OBJ)/firmware/common/ipod_description.o \
		$(OBJ)/apps/covers_table.o $(OBJ)/apps/cover_noise.o \
		$(FIRMWARE_OBJ) $(LIB_OBJ)
	@echo LD $(notdir $@)
	@$(HOST_CC) $(LDFLAGS) -o $@ $^

# The covers' parts that need no disk: covers_table.c
$(BUILD)/test_covers: $(OBJ)/covers/test_covers.o $(OBJ)/apps/covers_table.o \
		$(OBJ)/lib/check.o
	@echo LD $(notdir $@)
	@$(HOST_CC) $(LDFLAGS) -o $@ $^

check-covers: $(BUILD)/test_covers
	@$(BUILD)/test_covers

# A cover or bytes that aren't one: cover_noise.c, which needs nothing else
$(BUILD)/test_cover_noise: $(OBJ)/noise/test_cover_noise.o \
		$(OBJ)/apps/cover_noise.o $(OBJ)/lib/check.o
	@echo LD $(notdir $@)
	@$(HOST_CC) $(LDFLAGS) -o $@ $^

check-noise: $(BUILD)/test_cover_noise
	@$(BUILD)/test_cover_noise

# The crash record: panic_record.c, which the panic and the boot's reader use
$(BUILD)/test_panic_record: $(OBJ)/panic/test_panic_record.o \
		$(OBJ)/firmware/common/panic_record.o \
		$(OBJ)/firmware/common/crc32.o $(OBJ)/lib/check.o
	@echo LD $(notdir $@)
	@$(HOST_CC) $(LDFLAGS) -o $@ $^

check-panic: $(BUILD)/test_panic_record
	@$(BUILD)/test_panic_record

# The hang catcher: firmware/hang.c, built by test_hang.c itself with the
# catcher on, the scheduler and the record stubbed
$(OBJ)/hang/%.o: $(TESTS)/hang/%.c $(ROOT)/firmware/hang.c
	@mkdir -p $(dir $@)
	@echo CC $(subst $(ROOT)/,,$<)
	@$(HOST_CC) $(CFLAGS) -Wall -MMD -c $< -o $@

$(BUILD)/test_hang: $(OBJ)/hang/test_hang.o $(OBJ)/lib/check.o
	@echo LD $(notdir $@)
	@$(HOST_CC) $(LDFLAGS) -o $@ $^

check-hang: $(BUILD)/test_hang
	@$(BUILD)/test_hang

# skin_ratio.h: a bar's slider's place and the skins' percentages, against
# the expressions they replaced, in 32 bits as the iPod worked them out
$(OBJ)/bar/%.o: $(TESTS)/bar/%.c
	@mkdir -p $(dir $@)
	@echo CC $(subst $(ROOT)/,,$<)
	@$(HOST_CC) $(CFLAGS) -I$(ROOT)/apps/gui/skin_engine -Wall -MMD -c $< -o $@

$(BUILD)/test_skin_ratio: $(OBJ)/bar/test_skin_ratio.o $(OBJ)/lib/check.o
	@echo LD $(notdir $@)
	@$(HOST_CC) $(LDFLAGS) -o $@ $^

check-bar: $(BUILD)/test_skin_ratio
	@$(BUILD)/test_skin_ratio

# The Songs orders' sort from the order made before, and its proof:
# orders/make_src.py takes the parts out of apps/tagtree.c as they are
$(BUILD)/orders/orders_src.c: $(ROOT)/apps/tagtree.c $(TESTS)/orders/make_src.py
	@mkdir -p $(dir $@)
	@$(PYTHON) -I -B $(TESTS)/orders/make_src.py $@

$(OBJ)/orders/test_orders.o: $(TESTS)/orders/test_orders.c \
		$(BUILD)/orders/orders_src.c
	@mkdir -p $(dir $@)
	@echo CC $(subst $(ROOT)/,,$<)
	@$(HOST_CC) $(CFLAGS) -DORDERS_SRC=\"$(BUILD)/orders/orders_src.c\" \
		-MMD -c $< -o $@

$(BUILD)/test_orders: $(OBJ)/orders/test_orders.o $(FIRMWARE_OBJ) $(LIB_OBJ)
	@echo LD $(notdir $@)
	@$(HOST_CC) $(LDFLAGS) -o $@ $^

check-orders: $(BUILD)/test_orders
	@$(BUILD)/test_orders

# made again for each run: an import leaves its files in the case's folder
ITUNESDB_CASES := $(BUILD)/itunesdb-cases
check-itunesdb: $(BUILD)/test_itunesdb
	@rm -rf $(ITUNESDB_CASES)
	@$(PYTHON) -I -B $(TESTS)/itunesdb/make_itunesdb.py $(ITUNESDB_CASES)
	@$(BUILD)/test_itunesdb $(ITUNESDB_CASES)

# made again for each run, as the itunesdb cases are
REBUILD_CASES := $(BUILD)/rebuild-cases
check-rebuild: $(BUILD)/test_rebuild
	@rm -rf $(REBUILD_CASES)
	@$(PYTHON) -I -B $(TESTS)/rebuild/make_rebuild.py $(REBUILD_CASES)
	@$(BUILD)/test_rebuild $(REBUILD_CASES)

# The click wheel: wheel_policy.c as the simulator builds it; and the driver,
# 1be9ae95b6's (wheel/ref, verbatim) and today's, each built against
# wheel/stub's headers, its register at 0x7000c140 a stub's variable. The
# base's lines of button.c, list.c and wps.c are wheel/ref/apps.c, made by
# wheel/make_ref.py. Today's driver is built twice: new-driver, in step with
# the base's, with the base's stage time of 0.3 s; and real-driver, as it is,
# its names apart (wheel/real_names.h). Each copy gets an accessor of its
# wheel_config.
WHEEL     := $(TESTS)/wheel
WHEEL_OBJ := $(OBJ)/wheel
WHEEL_DRV_CFLAGS := -std=gnu11 -g -O1 $(SANITIZE) -I$(WHEEL)/stub \
	-I$(ROOT)/firmware/export -I$(ROOT)/firmware/target/arm/ipod \
	-Wall -Wno-unused-function -Wno-unknown-warning-option
WHEEL_DATA_REG := (\*(volatile unsigned long\*)(0x7000c140))

define wheel_driver_copy
	@mkdir -p $(dir $@)
	@sed -e 's/$(WHEEL_DATA_REG)/(stub_env.data)/' $< > $@.tmp
	@test "$$(grep -c 'stub_env.data' $@.tmp)" = 1 \
		|| { echo "$<: CLICKWHEEL_DATA not found once"; exit 1; }
endef
define wheel_config_accessor
	@printf '%s\n' 'const struct wheel_config *test_wheel_config(void)' \
		'{ return &wheel_config; }' >> $@.tmp
endef

$(WHEEL_OBJ)/ref-driver.c: $(WHEEL)/ref/button-clickwheel.c
	$(wheel_driver_copy)
	@mv $@.tmp $@

$(WHEEL_OBJ)/new-driver.c: $(ROOT)/firmware/target/arm/ipod/button-clickwheel.c
	$(wheel_driver_copy)
	@sed -e 's/^#define WHEEL_STAGE_USEC [0-9]*$$/#define WHEEL_STAGE_USEC 300000/' \
		$@.tmp > $@.tmp2
	@mv $@.tmp2 $@.tmp
	@test "$$(grep -c '^#define WHEEL_STAGE_USEC 300000$$' $@.tmp)" = 1 \
		|| { echo "$<: WHEEL_STAGE_USEC not found once"; exit 1; }
	$(wheel_config_accessor)
	@mv $@.tmp $@

$(WHEEL_OBJ)/real-driver.c: $(ROOT)/firmware/target/arm/ipod/button-clickwheel.c
	$(wheel_driver_copy)
	$(wheel_config_accessor)
	@mv $@.tmp $@

# its (1<<31) shifts into the sign bit, which GCC defines as the firmware
# takes it, 0x80000000
$(WHEEL_OBJ)/ref-driver.o: $(WHEEL_OBJ)/ref-driver.c $(WHEEL)/ref/names.h
	@echo CC tests/wheel/ref/button-clickwheel.c
	@$(HOST_CC) $(WHEEL_DRV_CFLAGS) -fno-sanitize=shift-base \
		-include $(WHEEL)/ref/names.h -MMD -c $< -o $@

$(WHEEL_OBJ)/new-driver.o: $(WHEEL_OBJ)/new-driver.c
	@echo CC firmware/target/arm/ipod/button-clickwheel.c, at 0.3 s
	@$(HOST_CC) $(WHEEL_DRV_CFLAGS) -MMD -c $< -o $@

$(WHEEL_OBJ)/real-driver.o: $(WHEEL_OBJ)/real-driver.c $(WHEEL)/real_names.h
	@echo CC firmware/target/arm/ipod/button-clickwheel.c
	@$(HOST_CC) $(WHEEL_DRV_CFLAGS) -include $(WHEEL)/real_names.h -MMD \
		-c $< -o $@

$(WHEEL_OBJ)/%.o: $(WHEEL)/%.c
	@mkdir -p $(dir $@)
	@echo CC $(subst $(ROOT)/,,$<)
	@$(HOST_CC) $(CFLAGS) -I$(WHEEL) -MMD -c $< -o $@

$(BUILD)/test_wheel: $(WHEEL_OBJ)/test_wheel.o $(WHEEL_OBJ)/ref/apps.o \
		$(WHEEL_OBJ)/ref-driver.o $(WHEEL_OBJ)/new-driver.o \
		$(WHEEL_OBJ)/real-driver.o \
		$(OBJ)/firmware/drivers/wheel_policy.o $(OBJ)/lib/check.o
	@echo LD $(notdir $@)
	@$(HOST_CC) $(LDFLAGS) -o $@ $^

check-wheel: $(BUILD)/test_wheel
	@$(BUILD)/test_wheel

# misc.c's disk_free_for_ui() against the copies it replaced
# (disk/ref/disk_ref.c, made by disk/make_ref.py from git), built for each
# configuration they tell apart: the functions alone, without config.h
DISK_CFLAGS := -std=gnu11 -g -O1 $(SANITIZE) -I$(TESTS)/disk/ref -I$(BUILD)/disk
DISK_CONFIGS := ipod sim flash notata
DISK_DEF_ipod   := -DHAVE_DISK_STORAGE
DISK_DEF_sim    := -DHAVE_DISK_STORAGE -DSIMULATOR
DISK_DEF_flash  := -DCONFIG_STORAGE=STORAGE_SD
DISK_DEF_notata := -DHAVE_DISK_STORAGE -DCONFIG_STORAGE=STORAGE_SD -DDISK_NOT_ATA

$(BUILD)/disk/disk_new.c: $(ROOT)/apps/misc.c $(TESTS)/disk/make_ref.py
	@mkdir -p $(dir $@)
	@$(PYTHON) -I -B $(TESTS)/disk/make_ref.py --new $@

$(BUILD)/disk/test_disk_%: $(TESTS)/disk/test_disk.c $(BUILD)/disk/disk_new.c \
		$(TESTS)/disk/ref/disk_ref.c
	@echo CC $(notdir $@)
	@$(HOST_CC) $(DISK_CFLAGS) $(DISK_DEF_$*) -DCONFIG_NAME=\"$*\" $< -o $@

check-disk: $(foreach c,$(DISK_CONFIGS),$(BUILD)/disk/test_disk_$(c))
	@$(PYTHON) -I -B $(TESTS)/disk/make_ref.py --check > /dev/null
	@$(PYTHON) -I -B $(TESTS)/disk/make_ref.py --targets
	@$(foreach c,$(DISK_CONFIGS),$(BUILD)/disk/test_disk_$(c) &&) true

# firmware/drivers/ata_flash.c's rules against ata.h's ata_identify_isssd()
# at BASE (ata/ref, made by ata/make_ref.py from git), as the Video and photo
# build them and as the classic does, over the owner's drives' IDENTIFY
# (ata/samples, the drive.txt RockWheel writes), made-up drives and random
# words
ATA_CFLAGS := -std=gnu11 -g -O1 -Wall -Wextra -Werror $(SANITIZE) \
	-I$(TESTS)/ata/ref -I$(ROOT)/firmware/drivers -I$(ROOT)/firmware/export \
	-DSAMPLES=\"$(TESTS)/ata/samples\"

$(BUILD)/ata/test_ata_flash: $(TESTS)/ata/test_ata_flash.c \
		$(ROOT)/firmware/drivers/ata_flash.c \
		$(TESTS)/ata/ref/ata_ref.c $(ROOT)/firmware/export/ata_flash.h
	@mkdir -p $(dir $@)
	@echo CC $(notdir $@)
	@$(HOST_CC) $(ATA_CFLAGS) $< -o $@

check-ata: $(BUILD)/ata/test_ata_flash
	@$(PYTHON) -I -B $(TESTS)/ata/make_ref.py --check > /dev/null
	@$(BUILD)/ata/test_ata_flash

# the ATA drivers' waits for the drive, BASE's (atawait/make_src.py takes
# them out of git) and the tree's (firmware/drivers/ata_wait.c, the waits of
# ata.c, ata-pp5020.c and storage_ata-6g.c), with what they call played by
# the test (atawait/include): how long each kind of thread's run of
# transfers keeps the CPU without a switch, on flash and on a disk
# (the classic's BIT(31) shifts into an int's sign, as its driver does)
ATAWAIT_CFLAGS := -std=gnu11 -g -O1 -Wall -Wextra -Werror $(SANITIZE) \
	-fno-sanitize=shift-base -I$(TESTS)/atawait/include \
	-I$(ROOT)/firmware/target/arm/s5l8702/ipod6g -I$(ROOT)/firmware/drivers
.SECONDARY: $(BUILD)/atawait/src_ref.c $(BUILD)/atawait/src_new.c

$(BUILD)/atawait/src_%.c: $(TESTS)/atawait/make_src.py \
		$(ROOT)/firmware/drivers/ata.c \
		$(ROOT)/firmware/target/arm/pp/ata-pp5020.c \
		$(ROOT)/firmware/target/arm/s5l8702/ipod6g/storage_ata-6g.c
	@mkdir -p $(dir $@)
	@$(PYTHON) -I -B $< $* $@

$(BUILD)/atawait/test_atawait_%: $(TESTS)/atawait/test_atawait.c \
		$(BUILD)/atawait/src_%.c $(wildcard $(TESTS)/atawait/include/*.h) \
		$(ROOT)/firmware/drivers/ata_wait.c
	@echo CC $(notdir $@)
	@$(HOST_CC) $(ATAWAIT_CFLAGS) -DATAWAIT_LABEL=\"$*\" \
		-DATAWAIT_SRC=\"$(BUILD)/atawait/src_$*.c\" $< -o $@

check-atawait: $(BUILD)/atawait/test_atawait_ref \
		$(BUILD)/atawait/test_atawait_new
	@$(BUILD)/atawait/test_atawait_ref > $(BUILD)/atawait/ref.txt; s=$$?; \
		tail -n 2 $(BUILD)/atawait/ref.txt; exit $$s
	@$(BUILD)/atawait/test_atawait_new $(BUILD)/atawait/ref.txt \
		> $(BUILD)/atawait/new.txt; s=$$?; \
		grep -e FAIL -e "^new the" -e "^atawait" $(BUILD)/atawait/new.txt; \
		exit $$s

# disk.c's disk_mount_all() against BASE's (mount/make_ref.py takes it out of
# git into the build) over disk images, in the classic's, the Video's and
# the photo's configuration, firmware and bootloader (mount/include/config.h);
# each disk.c's functions renamed, both in one test (mount/mount_unit.c)
MOUNT_CFLAGS := -std=gnu11 -g -O1 -Wall -Wextra -Werror $(SANITIZE) \
	-I$(TESTS)/mount/include -I$(TESTS)/mount -I$(ROOT)/firmware/export
MOUNT_CONFIGS := classic classic-bl video video-bl photo photo-bl
MOUNT_DEF_classic    := -DMOUNT_CLASSIC
MOUNT_DEF_classic-bl := -DMOUNT_CLASSIC -DBOOTLOADER
MOUNT_DEF_video      := -DMOUNT_VIDEO
MOUNT_DEF_video-bl   := -DMOUNT_VIDEO -DBOOTLOADER
MOUNT_DEF_photo      := -DMOUNT_PHOTO
MOUNT_DEF_photo-bl   := -DMOUNT_PHOTO -DBOOTLOADER
MOUNT_DEPS := $(TESTS)/mount/test_mount.c $(TESTS)/mount/mount_unit.c \
	$(TESTS)/mount/mount_impl.h $(wildcard $(TESTS)/mount/include/*.h) \
	$(ROOT)/firmware/common/disk.c $(ROOT)/firmware/export/disk.h \
	$(ROOT)/firmware/export/mv.h $(BUILD)/mount/disk_ref.c

$(BUILD)/mount/disk_ref.c: $(TESTS)/mount/make_ref.py
	@mkdir -p $(dir $@)
	@$(PYTHON) -I -B $< $@

$(BUILD)/mount/test_mount_%: $(MOUNT_DEPS)
	@echo CC $(notdir $@)
	@$(HOST_CC) $(MOUNT_CFLAGS) $(MOUNT_DEF_$*) -DMOUNT_PFX=ref_ \
		-DMOUNT_LABEL=\"ref\" -DDISK_SOURCE=\"$(BUILD)/mount/disk_ref.c\" \
		-c $(TESTS)/mount/mount_unit.c -o $@-ref.o
	@$(HOST_CC) $(MOUNT_CFLAGS) $(MOUNT_DEF_$*) -DMOUNT_PFX=new_ \
		-DMOUNT_LABEL=\"new\" \
		-DDISK_SOURCE=\"$(ROOT)/firmware/common/disk.c\" \
		-c $(TESTS)/mount/mount_unit.c -o $@-new.o
	@$(HOST_CC) $(MOUNT_CFLAGS) $(MOUNT_DEF_$*) -DCONFIG_NAME=\"$*\" \
		$(TESTS)/mount/test_mount.c $@-ref.o $@-new.o -o $@

# fat.c's mount of a volume by its FSInfo against BASE's (make_ref.py again)
# over FAT32 images (mount/test_fsinfo.c): each fat.c with the file system
# around it as tools/fstest builds it, in its configuration
# (fstest/stub/fstest_config.h); ref's lines are new's reference
FSTEST := $(ROOT)/tools/fstest
FSINFO_FS := disk_cache file file_internal file_watch fileobj_mgr dir \
	pathfuncs rb_namespace linked_list unicode timefuncs fdprintf \
	vuprintf strmemccpy strlcat strlcpy
FSINFO_CFLAGS := -std=gnu99 -g -O1 -U_FORTIFY_SOURCE \
	-D_FORTIFY_SOURCE=0 -DYEAR=2026 -DMONTH=11 -DDAY=09 -DMEMORYSIZE=32 \
	-include $(FSTEST)/stub/fstest_config.h -I$(FSTEST)/stub \
	-I$(ROOT)/firmware/include -I$(ROOT)/firmware/export
# the file system with ASan alone: fat_time() shifts a negative year here,
# with no clock set, which UBSan stops at; its warnings are the firmware
# build's business
FSINFO_FW := $(FSINFO_CFLAGS) -fsanitize=address -fno-omit-frame-pointer -w
FSINFO_OBJ := $(addprefix $(OBJ)/fsinfo/,$(addsuffix .o,$(FSINFO_FS))) \
	$(OBJ)/fsinfo/stubs.o $(OBJ)/fsinfo/host.o
# kept, though only pattern rules name them
.SECONDARY: $(FSINFO_OBJ) $(OBJ)/fsinfo/fat-ref.o $(OBJ)/fsinfo/fat-new.o

$(BUILD)/mount/fat_ref.c: $(TESTS)/mount/make_ref.py
	@mkdir -p $(dir $@)
	@$(PYTHON) -I -B $< $@ firmware/common/fat.c

$(OBJ)/fsinfo/%.o: $(ROOT)/firmware/common/%.c $(FSTEST)/stub/fstest_config.h
	@mkdir -p $(dir $@)
	@echo CC $(notdir $@)
	@$(HOST_CC) $(FSINFO_FW) -c $< -o $@

$(OBJ)/fsinfo/fat-new.o: $(ROOT)/firmware/common/fat.c \
		$(FSTEST)/stub/fstest_config.h
	@mkdir -p $(dir $@)
	@echo CC $(notdir $@)
	@$(HOST_CC) $(FSINFO_FW) -c $< -o $@

$(OBJ)/fsinfo/fat-ref.o: $(BUILD)/mount/fat_ref.c \
		$(FSTEST)/stub/fstest_config.h
	@mkdir -p $(dir $@)
	@echo CC $(notdir $@)
	@$(HOST_CC) $(FSINFO_FW) -c $< -o $@

$(OBJ)/fsinfo/stubs.o: $(FSTEST)/stubs.c $(FSTEST)/host.h \
		$(FSTEST)/stub/fstest_config.h
	@mkdir -p $(dir $@)
	@echo CC $(notdir $@)
	@$(HOST_CC) $(FSINFO_CFLAGS) $(SANITIZE) -Wall -I$(FSTEST) -c $< -o $@

$(OBJ)/fsinfo/host.o: $(FSTEST)/host.c $(FSTEST)/host.h
	@mkdir -p $(dir $@)
	@echo CC $(notdir $@)
	@$(HOST_CC) -std=gnu99 -g -O1 $(SANITIZE) -Wall -c $< -o $@

$(BUILD)/mount/test_fsinfo_%: $(TESTS)/mount/test_fsinfo.c \
		$(OBJ)/fsinfo/fat-%.o $(FSINFO_OBJ)
	@echo CC $(notdir $@)
	@$(HOST_CC) $(FSINFO_CFLAGS) $(SANITIZE) -Wall -Wextra -Werror \
		-I$(FSTEST) -DFSINFO_LABEL=\"$*\" $< $(OBJ)/fsinfo/fat-$*.o \
		$(FSINFO_OBJ) -o $@

check-mount: $(foreach c,$(MOUNT_CONFIGS),$(BUILD)/mount/test_mount_$(c)) \
		$(BUILD)/mount/test_fsinfo_ref $(BUILD)/mount/test_fsinfo_new
	@$(foreach c,$(MOUNT_CONFIGS),$(BUILD)/mount/test_mount_$(c) &&) true
	@$(BUILD)/mount/test_fsinfo_ref $(BUILD)/mount/fsinfo.img \
		> $(BUILD)/mount/fsinfo-ref.txt; s=$$?; \
		cat $(BUILD)/mount/fsinfo-ref.txt; exit $$s
	@$(BUILD)/mount/test_fsinfo_new $(BUILD)/mount/fsinfo.img \
		$(BUILD)/mount/fsinfo-ref.txt

# fat.c's search for a free cluster against BASE's (fatsearch/make_ref.py)
# over FAT32 images of a 256 GB card's geometry (fatsearch/test_fatsearch.c):
# the FAT's sectors the first write reads and the most between fat.c's
# yields, which fatsearch/include/thread.h has the test count, and the
# tree's mark of the search for health.log; the file system around it as
# check-mount builds it
FATSEARCH_FAT := -I$(TESTS)/fatsearch/include $(FSINFO_FW)
.SECONDARY: $(OBJ)/fatsearch/fat-ref.o $(OBJ)/fatsearch/fat-new.o

$(BUILD)/fatsearch/fat_ref.c: $(TESTS)/fatsearch/make_ref.py
	@mkdir -p $(dir $@)
	@$(PYTHON) -I -B $< $@

$(OBJ)/fatsearch/fat-new.o: $(ROOT)/firmware/common/fat.c \
		$(FSTEST)/stub/fstest_config.h $(TESTS)/fatsearch/include/thread.h
	@mkdir -p $(dir $@)
	@echo CC $(notdir $@)
	@$(HOST_CC) $(FATSEARCH_FAT) -c $< -o $@

$(OBJ)/fatsearch/fat-ref.o: $(BUILD)/fatsearch/fat_ref.c \
		$(FSTEST)/stub/fstest_config.h $(TESTS)/fatsearch/include/thread.h
	@mkdir -p $(dir $@)
	@echo CC $(notdir $@)
	@$(HOST_CC) $(FATSEARCH_FAT) -c $< -o $@

$(BUILD)/fatsearch/test_fatsearch_%: $(TESTS)/fatsearch/test_fatsearch.c \
		$(OBJ)/fatsearch/fat-%.o $(FSINFO_OBJ)
	@echo CC $(notdir $@)
	@$(HOST_CC) -I$(TESTS)/fatsearch/include $(FSINFO_CFLAGS) $(SANITIZE) \
		-Wall -Wextra -Werror -I$(FSTEST) -DFATSEARCH_LABEL=\"$*\" \
		$(if $(filter new,$*),-DFATSEARCH_MARK) $< \
		$(OBJ)/fatsearch/fat-$*.o $(FSINFO_OBJ) -o $@

check-fatsearch: $(BUILD)/fatsearch/test_fatsearch_ref \
		$(BUILD)/fatsearch/test_fatsearch_new
	@$(BUILD)/fatsearch/test_fatsearch_ref $(BUILD)/fatsearch/search.img \
		> $(BUILD)/fatsearch/ref.txt; s=$$?; \
		cat $(BUILD)/fatsearch/ref.txt; exit $$s
	@$(BUILD)/fatsearch/test_fatsearch_new $(BUILD)/fatsearch/search.img \
		$(BUILD)/fatsearch/ref.txt

# library_playlists.c's and on_the_go.c's readers of a playlist's lines:
# lines/test_lines.c built with BASE's files (lines/ref/, made by
# lines/make_ref.py from git, 73831a8bd9's) and with the tree's, both reading
# through line_reader.c; each runs the same cases, so that what the tree
# changed in them since BASE shows. The traces of the runs without a failure
# are compared between the two; that of the runs with one, where a failed
# read stops the readers, is the tree's against lines/fault-baseline.txt
# (make lines-baseline makes it again, for a change meant). The tree's build
# also fails if a failure left a playlist shorter, gone or rewritten.
# simfs.c's open, read and write go through the test's, which cut reads
# short and fail them. lines/unused.c stands in for the firmware the two
# files call from what the test doesn't run. Both halves link the tree's
# line_reader.o, today the same as 73831a8bd9's, so a later change to
# line_reader.c would not show in the comparison of the two.
LINES_DEF_ref := -DLP_SOURCE=\"$(TESTS)/lines/ref/library_playlists.c\" \
	-DOTG_SOURCE=\"$(TESTS)/lines/ref/on_the_go.c\" -DLINES_NAME=\"ref\"
LINES_DEF_new := -DLP_SOURCE=\"$(ROOT)/apps/library_playlists.c\" \
	-DOTG_SOURCE=\"$(ROOT)/apps/on_the_go.c\" -DLINES_NAME=\"new\" \
	-DLINES_STRICT -DLINES_TREE
LINES_OBJ := $(OBJ)/lines/host.o $(OBJ)/lines/simfs.o $(OBJ)/lines/unused.o \
	$(OBJ)/apps/file_write.o $(FIRMWARE_OBJ)
LINES_CFLAGS := -I$(TESTS)/lines $(CFLAGS) -Wno-format-security \
	-Wno-string-plus-int

$(OBJ)/lines/test_lines_ref.o $(OBJ)/lines/test_lines_new.o: \
		$(OBJ)/lines/test_lines_%.o: $(TESTS)/lines/test_lines.c
	@mkdir -p $(dir $@)
	@echo CC $(notdir $@)
	@$(HOST_CC) $(LINES_CFLAGS) $(LINES_DEF_$*) -MMD -c $< -o $@

$(OBJ)/lines/simfs.o: $(TESTS)/lib/simfs.c
	@mkdir -p $(dir $@)
	@echo CC lines/simfs.o
	@$(HOST_CC) $(CFLAGS) -Dsim_open=simfs_sim_open \
		-Dsim_read=simfs_sim_read -Dsim_write=simfs_sim_write -MMD -c $< -o $@

$(OBJ)/lines/host.o $(OBJ)/lines/unused.o: $(OBJ)/lines/%.o: $(TESTS)/lines/%.c
	@mkdir -p $(dir $@)
	@echo CC lines/$*.o
	@$(HOST_CC) -std=gnu11 -g -O1 $(SANITIZE) -MMD -c $< -o $@

$(BUILD)/test_lines_ref: $(OBJ)/lines/test_lines_ref.o \
		$(OBJ)/apps/line_reader.o $(LINES_OBJ)
	@echo LD $(notdir $@)
	@$(HOST_CC) $(LDFLAGS) -o $@ $^

$(BUILD)/test_lines_new: $(OBJ)/lines/test_lines_new.o \
		$(OBJ)/apps/line_reader.o $(LINES_OBJ)
	@echo LD $(notdir $@)
	@$(HOST_CC) $(LDFLAGS) -o $@ $^

# each run's disk is its own folder, which the test empties as it ends
LINES_RUN := $(BUILD)/lines
check-lines: $(BUILD)/test_lines_ref $(BUILD)/test_lines_new
	@$(PYTHON) -I -B $(TESTS)/lines/make_ref.py --check > /dev/null
	@mkdir -p $(LINES_RUN)
	@$(BUILD)/test_lines_ref $(LINES_RUN)/disk-ref \
		$(LINES_RUN)/ref-faults.txt > $(LINES_RUN)/ref.txt
	@$(BUILD)/test_lines_new $(LINES_RUN)/disk-new \
		$(LINES_RUN)/new-faults.txt > $(LINES_RUN)/new.txt
	@cmp $(LINES_RUN)/ref.txt $(LINES_RUN)/new.txt
	@echo "lines: without a failure, $$(grep -c '^case' $(LINES_RUN)/ref.txt)" \
		"playlists, $$(grep -c '^ [a-z]' $(LINES_RUN)/ref.txt) runs," \
		"$$(wc -c < $(LINES_RUN)/ref.txt | tr -d ' ') bytes of trace, the same"
	@$(PYTHON) -I -B $(TESTS)/lines/baseline.py --check \
		$(LINES_RUN)/new-faults.txt $(TESTS)/lines/fault-baseline.txt

.PHONY: lines-baseline
lines-baseline: $(BUILD)/test_lines_new
	@mkdir -p $(LINES_RUN)
	@$(BUILD)/test_lines_new $(LINES_RUN)/disk-new \
		$(LINES_RUN)/new-faults.txt > $(LINES_RUN)/new.txt
	@$(PYTHON) -I -B $(TESTS)/lines/baseline.py --write \
		$(LINES_RUN)/new-faults.txt $(TESTS)/lines/fault-baseline.txt

# file_write.c: tests/fw/test_fw.c's own open, write, close, lseek, rename
# and remove over simfs.c's, which fail each operation in turn or cut the
# power before or inside it
FW_SIMFS_DEF := -Dsim_open=simfs_sim_open -Dsim_write=simfs_sim_write \
	-Dsim_close=simfs_sim_close -Dsim_rename=simfs_sim_rename \
	-Dsim_remove=simfs_sim_remove -Dsim_lseek=simfs_sim_lseek

$(OBJ)/fw/simfs.o: $(TESTS)/lib/simfs.c
	@mkdir -p $(dir $@)
	@echo CC fw/simfs.o
	@$(HOST_CC) $(CFLAGS) $(FW_SIMFS_DEF) -MMD -c $< -o $@

$(OBJ)/fw/%.o: $(TESTS)/fw/%.c
	@mkdir -p $(dir $@)
	@echo CC $(subst $(ROOT)/,,$<)
	@$(HOST_CC) $(CFLAGS) -Wall -MMD -c $< -o $@

$(BUILD)/test_fw: $(OBJ)/fw/test_fw.o $(OBJ)/fw/simfs.o \
		$(OBJ)/apps/file_write.o $(OBJ)/lib/stubs.o $(OBJ)/lib/check.o \
		$(FIRMWARE_OBJ)
	@echo LD $(notdir $@)
	@$(HOST_CC) $(LDFLAGS) -o $@ $^

FW_RUN := $(BUILD)/fw
check-fw: $(BUILD)/test_fw
	@rm -rf $(FW_RUN)
	@$(BUILD)/test_fw $(FW_RUN)

# warble, from its own configure in build/warble, with clang and ASan; only
# the codecs the fixtures and the codec walks need, and without SDL
# (lib/sdl_stub.c). DEBUG makes its codecs copied, not stripped by an
# objcopy macOS doesn't have.
WARBLE_DIR    := $(BUILD)/warble
WARBLE        := $(WARBLE_DIR)/warble.ipodvideo
WARBLE_CODECS := mpa aac alac flac vorbis opus wavpack adx vgm raac a52_rm nsf \
                 cook atrac3_rm gbs hes kss sgc ay
WARBLE_SAN    := -fsanitize=address -fno-omit-frame-pointer
WARBLE_MAKE   := $(MAKE) -C $(WARBLE_DIR) CC=$(HOST_CC) \
	CPP="$(HOST_CC) -E" AR=ar RANLIB=ranlib DEBUG=-DDEBUG \
	EXTRA_DEFINES="-DDEBUG -DWARBLE $(WARBLE_SAN)" \
	LDOPTS="-lm -L$(OBJ)/warble -lsdlstub $(WARBLE_SAN)" \
	CODECS="$(foreach c,$(WARBLE_CODECS),$(WARBLE_DIR)/lib/rbcodec/codecs/$(c).codec)"

$(WARBLE_DIR)/Makefile:
	@echo CONFIGURE warble
	@mkdir -p $(WARBLE_DIR)
	@cd $(WARBLE_DIR) && $(ROOT)/tools/configure --target=ipodvideo --type=w \
		> configure.log 2>&1

$(OBJ)/warble/libsdlstub.a: $(TESTS)/lib/sdl_stub.c
	@mkdir -p $(dir $@)
	@$(HOST_CC) -g $(WARBLE_SAN) -c $< -o $(OBJ)/warble/sdl_stub.o
	@ar rcs $@ $(OBJ)/warble/sdl_stub.o

.PHONY: warble
warble: $(WARBLE_DIR)/Makefile $(OBJ)/warble/libsdlstub.a
	@echo MAKE warble
	@$(WARBLE_MAKE) > $(WARBLE_DIR)/make.log 2>&1 \
		|| { tail -40 $(WARBLE_DIR)/make.log; exit 1; }

check-codecs: warble
	@$(PYTHON) -I -B $(TESTS)/codecs/check_codecs.py $(WARBLE) \
		$(TESTS)/codecs/fixtures $(TESTS)/codecs/expected.txt

# the codecs' own walks over a file, where the tag reader doesn't make them,
# in codecs/make_codec_walks.py's files, through warble, which advances as
# the iPod does: what each did, against codecs/codec_walks_expected.txt
CODECWALKS_RUN := $(BUILD)/codec-walks
check-codec-walks: warble
	@rm -rf $(CODECWALKS_RUN)
	@$(PYTHON) -I -B $(TESTS)/codecs/make_codec_walks.py \
		$(TESTS)/codecs/fixtures $(CODECWALKS_RUN)
	@$(PYTHON) -I -B $(TESTS)/codecs/check_codec_walks.py $(WARBLE) \
		$(CODECWALKS_RUN) $(CODECWALKS_RUN)/did.txt; \
	status=$$?; \
	diff -u $(TESTS)/codecs/codec_walks_expected.txt \
		$(CODECWALKS_RUN)/did.txt || status=1; \
	exit $$status

# the parsers' compilation mark, through warble, in the codecs' fixtures
# tagged again (metadata/make_compilations.py)
COMPILATION_CASES := $(BUILD)/compilation-cases
check-compilations: warble
	@rm -rf $(COMPILATION_CASES)
	@$(PYTHON) -I -B $(TESTS)/metadata/make_compilations.py \
		$(TESTS)/codecs/fixtures $(COMPILATION_CASES)
	@$(PYTHON) -I -B $(TESTS)/metadata/check_compilations.py $(WARBLE) \
		$(COMPILATION_CASES)

# every genre value of a tag (METADATA_ALL_GENRES) and the first alone, as
# without it, through warble, in the codecs' fixtures tagged again
# (metadata/make_genres.py) and a WMA header made for it
GENRE_TAG_CASES := $(BUILD)/genre-tag-cases
check-genres-tags: warble
	@rm -rf $(GENRE_TAG_CASES)
	@$(PYTHON) -I -B $(TESTS)/metadata/make_genres.py \
		$(TESTS)/codecs/fixtures $(GENRE_TAG_CASES)
	@$(PYTHON) -I -B $(TESTS)/metadata/check_genres.py $(WARBLE) \
		$(GENRE_TAG_CASES)

# the comment Album Notes reads whole from the file (embedded_comment),
# through warble, in the codecs' fixtures tagged again
# (metadata/make_comments.py): ID3's COMM without a description in each of
# its encodings, not iTunes' own, an unsynchronised one or a compressed one;
# MP4's (c)cmt; FLAC's, Ogg's across their pages, and APE's
COMMENT_CASES := $(BUILD)/comment-cases
check-comments: warble
	@rm -rf $(COMMENT_CASES)
	@$(PYTHON) -I -B $(TESTS)/metadata/make_comments.py \
		$(TESTS)/codecs/fixtures $(COMMENT_CASES)
	@$(PYTHON) -I -B $(TESTS)/metadata/check_comments.py $(WARBLE) \
		$(COMMENT_CASES)

# the parsers' walks over a file's atoms, chunks, objects and frames, in
# metadata/make_tag_walks.py's files, built with the iPod's lseek()
# (metadata/test_tag_walks.c's device_lseek()) and strlcpy(), whose
# strlen() ASan sees: what each file reads, against
# metadata/tag_walks_expected.txt
TAGWALKS_SRC := mp4.c mp3.c id3tags.c mp3data.c metadata_common.c \
	replaygain.c aiff.c nsf.c ay.c rm.c smaf.c asf.c wave.c
TAGWALKS_OBJ := $(addprefix $(OBJ)/tagwalks/,$(TAGWALKS_SRC:.c=.o))
TAGWALKS_RUN := $(BUILD)/tag-walks

$(OBJ)/tagwalks/%.o: $(ROOT)/lib/rbcodec/metadata/%.c
	@mkdir -p $(dir $@)
	@echo CC $(subst $(ROOT)/,,$<) for tag walks
	@$(HOST_CC) $(CFLAGS) -Dsim_lseek=device_lseek -MMD -c $< -o $@

$(OBJ)/metadata/%.o: $(TESTS)/metadata/%.c
	@mkdir -p $(dir $@)
	@echo CC $(subst $(ROOT)/,,$<)
	@$(HOST_CC) $(CFLAGS) -Wall -MMD -c $< -o $@

$(BUILD)/test_tag_walks: $(OBJ)/metadata/test_tag_walks.o $(TAGWALKS_OBJ) \
		$(FIRMWARE_OBJ) $(OBJ)/firmware/common/strlcpy.o \
		$(OBJ)/lib/check.o $(OBJ)/lib/stubs.o $(OBJ)/lib/simfs.o
	@echo LD $(notdir $@)
	@$(HOST_CC) $(LDFLAGS) -o $@ $^ -lm

check-tag-walks: $(BUILD)/test_tag_walks
	@rm -rf $(TAGWALKS_RUN)
	@$(PYTHON) -I -B $(TESTS)/metadata/make_tag_walks.py \
		$(TESTS)/codecs/fixtures $(TAGWALKS_RUN)
	@$(BUILD)/test_tag_walks $(TAGWALKS_RUN) $(TAGWALKS_RUN)/read.txt; \
	status=$$?; \
	diff -u $(TESTS)/metadata/tag_walks_expected.txt \
		$(TAGWALKS_RUN)/read.txt || status=1; \
	exit $$status

# Listening History's genres: apps/genres.c with the table
# tools/genretable makes of tools/genres/genre-table.txt, against the cases
# the research's reference gave (genres/cases.txt); and apps/genres_fold.h
# made again by tools/genres/make_fold.py, when this Python has the
# Unicode it was made from
GENRES_DIR := $(BUILD)/genres
$(GENRES_DIR)/genretable: $(ROOT)/tools/genretable.c $(ROOT)/apps/genres.c \
		$(ROOT)/apps/genres.h $(ROOT)/apps/genres_fold.h
	@mkdir -p $(dir $@)
	@echo CC tools/genretable.c
	@$(HOST_CC) -std=gnu11 -g -O1 $(SANITIZE) -Wall -Wextra -I$(ROOT)/apps \
		-o $@ $(ROOT)/tools/genretable.c $(ROOT)/apps/genres.c

$(GENRES_DIR)/genre-table.dat: $(GENRES_DIR)/genretable \
		$(ROOT)/tools/genres/genre-table.txt
	@$(GENRES_DIR)/genretable $(ROOT)/tools/genres/genre-table.txt $@

$(OBJ)/genres/%.o: $(TESTS)/genres/%.c
	@mkdir -p $(dir $@)
	@echo CC $(subst $(ROOT)/,,$<)
	@$(HOST_CC) $(CFLAGS) -Wall -Wextra -MMD -c $< -o $@

$(BUILD)/test_genres: $(OBJ)/genres/test_genres.o $(OBJ)/apps/genres.o \
		$(OBJ)/firmware/common/crc32.o $(OBJ)/lib/check.o
	@echo LD $(notdir $@)
	@$(HOST_CC) $(LDFLAGS) -o $@ $^

# Listening History's records sorted on the disk: apps/history_sort.c, in
# memory and through its scratch files, against qsort(); a full disk and
# the files a cut leaves
$(OBJ)/historysort/%.o: $(TESTS)/historysort/%.c
	@mkdir -p $(dir $@)
	@echo CC $(subst $(ROOT)/,,$<)
	@$(HOST_CC) $(CFLAGS) -Wall -Wextra -MMD -c $< -o $@

$(BUILD)/test_history_sort: $(OBJ)/historysort/test_history_sort.o \
		$(OBJ)/apps/history_sort.o $(FIRMWARE_OBJ) $(LIB_OBJ)
	@echo LD $(notdir $@)
	@$(HOST_CC) $(LDFLAGS) -o $@ $^

check-history-sort: $(BUILD)/test_history_sort
	@$(BUILD)/test_history_sort

UNICODE_NOW = $(shell $(PYTHON) -I -B -c \
	'import unicodedata; print(unicodedata.unidata_version)')
check-genres: $(BUILD)/test_genres $(GENRES_DIR)/genre-table.dat
	@$(BUILD)/test_genres $(GENRES_DIR)/genre-table.dat \
		$(TESTS)/genres/cases.txt $(ROOT)/tools/genres/genre-table.txt \
		$(ROOT)/lib/rbcodec/metadata/id3tags.c
	@if ! grep -qF 'from Unicode $(UNICODE_NOW):' $(ROOT)/apps/genres_fold.h; \
	then echo "genres_fold.h: not made again, made from another Unicode" \
		"than $(PYTHON)'s $(UNICODE_NOW)"; \
	else $(PYTHON) -I -B $(ROOT)/tools/genres/make_fold.py \
		$(GENRES_DIR)/genres_fold.h \
	&& cmp $(GENRES_DIR)/genres_fold.h $(ROOT)/apps/genres_fold.h \
	&& echo "genres_fold.h: as make_fold.py makes it"; fi

# libiap protocol state machine, IDPS, DB browsing, and playback/skip controls
IAP_LIB_DIR := $(ROOT)/firmware/usbstack/iap/libiap
IAP_LIB_SRC := debug.c fid-token-values.c hid.c iap.c notification.c span.c
IAP_LIB_OBJ := $(addprefix $(OBJ)/iap/lib/,$(IAP_LIB_SRC:.c=.o))
IAP_CFLAGS  := -std=gnu11 -g -O1 $(SANITIZE) -I$(TESTS)/iap/host_inc \
	-I$(ROOT)/firmware/usbstack/iap -Wall -Wextra

$(OBJ)/iap/lib/%.o: $(IAP_LIB_DIR)/%.c
	@mkdir -p $(dir $@)
	@echo CC $(subst $(ROOT)/,,$<)
	@$(HOST_CC) $(IAP_CFLAGS) -MMD -c $< -o $@

$(OBJ)/iap/test_iap.o: $(TESTS)/iap/test_iap.c
	@mkdir -p $(dir $@)
	@echo CC $(subst $(ROOT)/,,$<)
	@$(HOST_CC) $(IAP_CFLAGS) -I$(TESTS)/lib -MMD -c $< -o $@

$(BUILD)/test_iap: $(OBJ)/iap/test_iap.o $(IAP_LIB_OBJ) $(OBJ)/lib/check.o
	@echo LD $(notdir $@)
	@$(HOST_CC) $(LDFLAGS) -o $@ $^

# A car's lists through platform.c as it is, with libiap, against
# db_library.c's database, whose searches keep their names given once with
# tagcache.c's own code (iap/make_uniq_src.py takes it out), and a
# playlists' folder over simfs.c. platform.c's folders and sorts counted
# (-D), and its one call of usb_drv.h the test's (iap/db_inc)
IAPDB_CFLAGS := -I$(TESTS)/iap/db_inc $(CFLAGS) -DUSB_ENABLE_IAP \
	-I$(ROOT)/firmware/usbstack/iap -I$(ROOT)/firmware/usbstack -Wall -Wextra
IAPDB_UNIQ := $(BUILD)/iapdb/uniq_src.c
IAPDB_OBJ := $(OBJ)/iapdb/platform.o $(OBJ)/iapdb/db_library.o \
	$(OBJ)/iapdb/test_iap_db.o $(IAP_LIB_OBJ) $(OBJ)/lib/check.o \
	$(OBJ)/lib/simfs.o $(OBJ)/firmware/common/pathfuncs.o \
	$(OBJ)/firmware/common/strmemccpy.o

$(IAPDB_UNIQ): $(ROOT)/apps/tagcache.c $(TESTS)/iap/make_uniq_src.py
	@mkdir -p $(dir $@)
	@$(PYTHON) -I -B $(TESTS)/iap/make_uniq_src.py $< $@

# -Wno-format: a debug dump's %X of a size_t, 32 bits on the iPod.
# PASS_SONGS: a long list's passes over fewer songs each, for more of them
$(OBJ)/iapdb/platform.o: $(ROOT)/firmware/usbstack/iap/platform.c
	@mkdir -p $(dir $@)
	@echo CC $(subst $(ROOT)/,,$<)
	@$(HOST_CC) $(IAPDB_CFLAGS) -Wno-format -Dsim_opendir=test_opendir \
		-Dsim_readdir=test_readdir -Dqsort=test_qsort -DPASS_SONGS=2048 \
		-MMD -c $< -o $@

$(OBJ)/iapdb/db_library.o: $(TESTS)/iap/db_library.c $(IAPDB_UNIQ)
	@mkdir -p $(dir $@)
	@echo CC $(subst $(ROOT)/,,$<)
	@$(HOST_CC) $(IAPDB_CFLAGS) -DUNIQ_SRC=\"$(IAPDB_UNIQ)\" -MMD -c $< -o $@

$(OBJ)/iapdb/test_iap_db.o: $(TESTS)/iap/test_iap_db.c
	@mkdir -p $(dir $@)
	@echo CC $(subst $(ROOT)/,,$<)
	@$(HOST_CC) $(IAPDB_CFLAGS) -MMD -c $< -o $@

$(BUILD)/test_iap_db: $(IAPDB_OBJ)
	@echo LD $(notdir $@)
	@$(HOST_CC) $(LDFLAGS) -o $@ $^

IAPDB_RUN := $(BUILD)/iapdb/run
check-iap: $(BUILD)/test_iap $(BUILD)/test_iap_db
	@$(BUILD)/test_iap
	@rm -rf $(IAPDB_RUN)
	@$(BUILD)/test_iap_db $(IAPDB_RUN)

# iAP2 without a car: the link layer, the control session and the covers
# against a car the test plays, through HID reports; the playback buffer,
# ArtworkDB and the covers' reader stand-ins (host_inc)
IAP2_DIR    := $(ROOT)/firmware/usbstack/iap2
IAP2_SRC    := link.c control.c artwork.c
IAP2_OBJ    := $(addprefix $(OBJ)/iap2/,$(IAP2_SRC:.c=.o))
IAP2_CFLAGS := -std=gnu11 -g -O1 $(SANITIZE) -I$(TESTS)/iap2/host_inc \
	-I$(IAP2_DIR) -Wall -Wextra

$(OBJ)/iap2/%.o: $(IAP2_DIR)/%.c
	@mkdir -p $(dir $@)
	@echo CC $(subst $(ROOT)/,,$<)
	@$(HOST_CC) $(IAP2_CFLAGS) -MMD -c $< -o $@

$(OBJ)/iap2/test_iap2.o: $(TESTS)/iap2/test_iap2.c
	@mkdir -p $(dir $@)
	@echo CC $(subst $(ROOT)/,,$<)
	@$(HOST_CC) $(IAP2_CFLAGS) -I$(TESTS)/lib -MMD -c $< -o $@

$(BUILD)/test_iap2: $(OBJ)/iap2/test_iap2.o $(IAP2_OBJ) $(OBJ)/lib/check.o
	@echo LD $(notdir $@)
	@$(HOST_CC) $(LDFLAGS) -o $@ $^

# The car table's copy (iap2/copy.c), written and read over simfs.c with
# file_write.c as they are: whole, damaged, cut short, of another stamp
$(OBJ)/iap2copy/copy.o: $(IAP2_DIR)/copy.c
	@mkdir -p $(dir $@)
	@echo CC $(subst $(ROOT)/,,$<)
	@$(HOST_CC) $(CFLAGS) -I$(IAP2_DIR) -Wall -Wextra -MMD -c $< -o $@

$(OBJ)/iap2copy/test_iap2_copy.o: $(TESTS)/iap2/test_iap2_copy.c
	@mkdir -p $(dir $@)
	@echo CC $(subst $(ROOT)/,,$<)
	@$(HOST_CC) $(CFLAGS) -I$(IAP2_DIR) -Wall -Wextra -MMD -c $< -o $@

$(BUILD)/test_iap2_copy: $(OBJ)/iap2copy/test_iap2_copy.o \
		$(OBJ)/iap2copy/copy.o $(LIB_OBJ) $(FIRMWARE_OBJ)
	@echo LD $(notdir $@)
	@$(HOST_CC) $(LDFLAGS) -o $@ $^

IAP2COPY_RUN := $(BUILD)/iap2copy
check-iap2: $(BUILD)/test_iap2 $(BUILD)/test_iap2_copy
	@$(BUILD)/test_iap2
	@rm -rf $(IAP2COPY_RUN)
	@$(BUILD)/test_iap2_copy $(IAP2COPY_RUN)

# A host's USB requests in the accessory log: usb_acclog.c and acclog.c as
# they are, built as the iPod builds them (HAVE_ACCLOG, HAVE_USB_ACCLOG and
# HAVE_USB_FALLBACK, which the simulator's configuration lacks), the log
# written over simfs.c
USBLOG_CFLAGS := $(CFLAGS) -DHAVE_ACCLOG -DHAVE_USB_ACCLOG \
	-DHAVE_USB_FALLBACK -I$(ROOT)/firmware/usbstack -Wall -Wextra
USBLOG_OBJ := $(OBJ)/usblog/usb_acclog.o $(OBJ)/usblog/acclog.o \
	$(OBJ)/usblog/test_usb_acclog.o

$(OBJ)/usblog/usb_acclog.o: $(ROOT)/firmware/usbstack/usb_acclog.c
	@mkdir -p $(dir $@)
	@echo CC $(subst $(ROOT)/,,$<)
	@$(HOST_CC) $(USBLOG_CFLAGS) -MMD -c $< -o $@

$(OBJ)/usblog/acclog.o: $(ROOT)/firmware/common/acclog.c
	@mkdir -p $(dir $@)
	@echo CC $(subst $(ROOT)/,,$<)
	@$(HOST_CC) $(USBLOG_CFLAGS) -MMD -c $< -o $@

$(OBJ)/usblog/test_usb_acclog.o: $(TESTS)/usblog/test_usb_acclog.c
	@mkdir -p $(dir $@)
	@echo CC $(subst $(ROOT)/,,$<)
	@$(HOST_CC) $(USBLOG_CFLAGS) -MMD -c $< -o $@

$(BUILD)/test_usb_acclog: $(USBLOG_OBJ) $(OBJ)/lib/simfs.o $(OBJ)/lib/stubs.o \
		$(OBJ)/lib/check.o $(FIRMWARE_OBJ)
	@echo LD $(notdir $@)
	@$(HOST_CC) $(LDFLAGS) -o $@ $^

USBLOG_RUN := $(BUILD)/usblog
check-usblog: $(BUILD)/test_usb_acclog
	@rm -rf $(USBLOG_RUN)
	@$(BUILD)/test_usb_acclog $(USBLOG_RUN)

# USB Drive's fallback: usb_fallback.c as the iPod builds it
# (HAVE_USB_FALLBACK), with usb_acclog.c and acclog.c, the stack's calls
# played by the test
USBFALLBACK_OBJ := $(OBJ)/usblog/usb_fallback.o $(OBJ)/usblog/usb_acclog.o \
	$(OBJ)/usblog/acclog.o $(OBJ)/usblog/test_usb_fallback.o

$(OBJ)/usblog/usb_fallback.o: $(ROOT)/firmware/usbstack/usb_fallback.c
	@mkdir -p $(dir $@)
	@echo CC $(subst $(ROOT)/,,$<)
	@$(HOST_CC) $(USBLOG_CFLAGS) -MMD -c $< -o $@

$(OBJ)/usblog/test_usb_fallback.o: $(TESTS)/usblog/test_usb_fallback.c
	@mkdir -p $(dir $@)
	@echo CC $(subst $(ROOT)/,,$<)
	@$(HOST_CC) $(USBLOG_CFLAGS) -MMD -c $< -o $@

$(BUILD)/test_usb_fallback: $(USBFALLBACK_OBJ) $(OBJ)/lib/simfs.o \
		$(OBJ)/lib/stubs.o $(OBJ)/lib/check.o $(FIRMWARE_OBJ)
	@echo LD $(notdir $@)
	@$(HOST_CC) $(LDFLAGS) -o $@ $^

USBFALLBACK_RUN := $(BUILD)/usbfallback
check-usbfallback: $(BUILD)/test_usb_fallback
	@rm -rf $(USBFALLBACK_RUN)
	@$(BUILD)/test_usb_fallback $(USBFALLBACK_RUN)

clean:
	rm -rf $(BUILD)

-include $(shell find $(OBJ) -name '*.d' 2>/dev/null)

$(OBJ)/apps/album_years.o: CFLAGS += -I$(TESTS)/lines
