CC = gcc
CFLAGS = -std=c11 -Wall -Wextra -Werror -O2 -Iinclude
LDFLAGS =

SRCS = src/main.c \
       src/common.c \
       src/sha256.c \
       src/hashtable.c \
       src/store.c \
       src/index.c \
       src/tree.c \
       src/dag.c \
       src/refs.c \
       src/commands.c \
       src/json_export.c

OBJS = $(SRCS:.c=.o)

CORE_OBJS = src/common.o \
            src/sha256.o \
            src/hashtable.o \
            src/store.o \
            src/index.o \
            src/tree.o \
            src/dag.o \
            src/refs.o \
            src/commands.o \
            src/json_export.o

TARGET = minigit.exe
TEST_BIN = test_core.exe

.PHONY: all clean test

all: $(TARGET)

$(TARGET): $(OBJS)
	$(CC) $(CFLAGS) -o $@ $^ $(LDFLAGS)

$(TEST_BIN): $(CORE_OBJS) tests/test_core.c
	$(CC) $(CFLAGS) -o $@ $^ $(LDFLAGS)

%.o: %.c
	$(CC) $(CFLAGS) -c -o $@ $<

test: $(TARGET) $(TEST_BIN)
	./$(TEST_BIN)

clean:
	rm -f src/*.o $(TARGET) $(TEST_BIN)
