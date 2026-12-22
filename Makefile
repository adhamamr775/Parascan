CC     = gcc
CFLAGS = -Wall -Wextra

all: parascan fcount

parascan: src/parascan.c
	$(CC) $(CFLAGS) -o parascan src/parascan.c

fcount: src/fcount.c
	$(CC) $(CFLAGS) -pthread -o fcount src/fcount.c

clean:
	rm -f parascan fcount

.PHONY: all clean