CC ?= gcc
CFLAGS ?= -O2 -Wall -Wextra -std=c11
LDFLAGS ?=

all: pibrick-installer-tui

pibrick-installer-tui: installer_tui.c
	$(CC) $(CFLAGS) -o $@ $< $(LDFLAGS)

clean:
	rm -f pibrick-installer-tui

.PHONY: all clean
