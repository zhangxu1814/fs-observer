# fs-observer Makefile

ARCH ?= $(shell uname -m)
BPF_ARCH := $(subst x86_64,x86,$(ARCH))
BPF_CC = clang
CC = gcc

BPF_CFLAGS = -g -O2 -target bpf -D__TARGET_ARCH_$(BPF_ARCH) \
             -I./bpf -I./include

USER_CFLAGS = -g -O2 -Wall -Werror -I./include -I./src
USER_LDFLAGS = -lbpf -lelf -lz

BPF_SRC = bpf/fs_observer.bpf.c
BPF_OBJ = fs_observer.bpf.o
SKEL_H = src/fs_observer.skel.h

USER_SRCS = $(wildcard src/*.c)
USER_OBJ = fs-observer

.PHONY: all clean vmlinux skeleton test

all: $(USER_OBJ)

# Generate vmlinux.h from kernel BTF
vmlinux:
	bpftool btf dump file /sys/kernel/btf/vmlinux format c > bpf/vmlinux.h

# Compile eBPF program
$(BPF_OBJ): $(BPF_SRC) bpf/vmlinux.h bpf/fs_observer.h
	$(BPF_CC) $(BPF_CFLAGS) -c $< -o $@

# Generate libbpf skeleton
skeleton: $(BPF_OBJ)
	bpftool gen skeleton $< > $(SKEL_H)

# Compile user-space
$(USER_OBJ): $(USER_SRCS) $(SKEL_H)
	$(CC) $(USER_CFLAGS) -o $@ $(USER_SRCS) $(USER_LDFLAGS)

clean:
	rm -f $(BPF_OBJ) $(SKEL_H) $(USER_OBJ) bpf/vmlinux.h

test:
	cd tests && $(MAKE) && $(MAKE) check
	@echo "Running integration tests (requires root)..."
	@sudo ./tests/integration_test.sh
