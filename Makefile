CC = gcc
CFLAGS ?= -Wall -Wextra
PROGRAMS = server worker client

.PHONY: all clean

all: $(PROGRAMS)

$(PROGRAMS): %: src/%.c src/jobrunner.h
	$(CC) $(CPPFLAGS) $(CFLAGS) $(LDFLAGS) -o $@ $< $(LDLIBS)

clean:
	$(RM) $(PROGRAMS)
