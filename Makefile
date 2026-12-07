CC = gcc
CFLAGS = -Wall -Wextra -Werror -pthread -O2
TARGET = proxy
SRCS = main.c http.c proxy.c cache.c
OBJS = $(SRCS:.c=.o)

all: $(TARGET)

$(TARGET): $(OBJS)
	$(CC) $(CFLAGS) -o $(TARGET) $(OBJS)

%.o: %.c
	$(CC) $(CFLAGS) -c $< -o $@

clean:
	rm -f $(OBJS) $(TARGET)

.PHONY: all clean
