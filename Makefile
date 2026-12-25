CFLAGS += -I./inc -Wall
LDFLAGS += -lpthread -lrt

sources := $(wildcard src/*.c)
objects := $(sources:src/%.c=obj/%.o)

ops_sources := $(wildcard src/mtp_operations/*.c)
ops_objects := $(ops_sources:src/mtp_operations/%.c=obj/%.o)

ifeq ($(DEBUG), 1)
	CFLAGS += -O0 -g -DDEBUG
else
	CFLAGS += -O3
	LDFLAGS += -s
endif

ifeq ($(SYSTEMD), 1)
	CFLAGS += -DSYSTEMD_NOTIFY
	LDFLAGS += -lsystemd
endif

ifeq ($(USE_SYSLOG), 1)
	CFLAGS += -DUSE_SYSLOG
endif

ifeq ($(OLD_FUNCTIONFS_DESCRIPTORS), 1)
	CFLAGS += -DOLD_FUNCTIONFS_DESCRIPTORS
endif

all: umtprd

umtprd: $(objects) $(ops_objects)
	${CC} -o $@    $^ $(LDFLAGS)

$(objects): obj/%.o: src/%.c | output_dir
	${CC} -o $@ $^ -c $(CPPFLAGS) $(CFLAGS)

$(ops_objects): obj/%.o: src/mtp_operations/%.c | output_dir
	${CC} -o $@ $^ -c $(CPPFLAGS) $(CFLAGS)

output_dir:
	@mkdir -p obj

# Run the tests : no USB hardware or root access needed, only Python 3.
# One test only : make test TESTS="test_mtp.Files.test_rename"
PYTHON ?= python3
TESTS ?= discover

test: umtprd obj/fake_ffs.so
	PYTHONPATH=tests ${PYTHON} -B -m unittest $(if $(filter discover,$(TESTS)),discover -v -s tests,-v $(TESTS))

# Built without CFLAGS : this library is loaded in umtprd, it must not be instrumented.
obj/fake_ffs.so: tests/fake_ffs.c | output_dir
	${CC} -Wall -O2 -shared -fPIC -o $@ $^ -ldl

.PHONY: all test clean help

clean:
	rm -Rf  *.o  .*.o  .*.o.* *.ko  .*.ko  *.mod.* .*.mod.* .*.cmd umtprd obj

help:
	@echo uMTP-Responder build help :
	@echo
	@echo Normal build :
	@echo "make"
	@echo
	@echo Cross compiled build :
	@echo "make CC=armv6j-hardfloat-linux-gnueabi-gcc"
	@echo
	@echo Syslog support enabled build :
	@echo "make USE_SYSLOG=1"
	@echo
	@echo systemd notify support enabled build :
	@echo "make SYSTEMD=1"
	@echo
	@echo build with old-style FunctionFS descriptors support for old 3.15 kernels :
	@echo "make OLD_FUNCTIONFS_DESCRIPTORS=1"
	@echo
	@echo Debug build :
	@echo "make DEBUG=1"
	@echo
	@echo "Run the tests (native build only) :"
	@echo "make test"
	@echo
	@echo You can combine most of these options.
