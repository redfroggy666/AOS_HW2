CC = cc
CPPFLAGS = -D_POSIX_C_SOURCE=200809L -D_DARWIN_C_SOURCE
CFLAGS = -std=c11 -Wall -Wextra -Wpedantic -O2 -pthread
LDLIBS = -pthread
.PHONY: all clean test
all: server client
server: server.o common.o capability.o synchronization.o
client: client.o common.o
server.o: server.c common.h capability.h synchronization.h
client.o: client.c common.h
common.o: common.c common.h
capability.o: capability.c capability.h common.h
synchronization.o: synchronization.c synchronization.h common.h
clean:
	rm -f server client *.o
test: all
	python3 tests/run_tests.py

# This host's preview macOS 27 SDK is incompatible with its installed TAPI linker.
# Prefer the installed stable SDK when available; other macOS/Linux hosts use defaults.
ifeq ($(shell uname -s),Darwin)
ifneq ($(wildcard /Library/Developer/CommandLineTools/SDKs/MacOSX26.5.sdk),)
export SDKROOT ?= /Library/Developer/CommandLineTools/SDKs/MacOSX26.5.sdk
endif
endif
