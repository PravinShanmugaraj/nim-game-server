CC = gcc
CFLAGS = -g -std=c99 -Wall -fsanitize=address,undefined

all: nimd

nimd: nimd.c
	$(CC) $(CFLAGS) nimd.c -o nimd

clean:
	rm -f nimd