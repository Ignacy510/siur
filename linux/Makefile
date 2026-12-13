CC = gcc
CFLAGS = -Wall -Wextra -O2 -std=c11 -D_POSIX_C_SOURCE=200809L -I../common

all: ine io_node

ine: ine.c ../common/proto_lip.h ../common/proto_alp.h
	$(CC) $(CFLAGS) -o ine ine.c

io_node: io_node.c alp_linux.c lip_linux.c alp_linux.h lip_linux.h ../common/proto_lip.h ../common/proto_alp.h
	$(CC) $(CFLAGS) -o io_node io_node.c alp_linux.c lip_linux.c

clean:
	rm -f ine io_node

.PHONY: all clean
