SOURCES=\
cmsgpack.c

CPPFLAGS = -D_DEFAULT_SOURCE
CFLAGS   = -Wall -Wextra -std=c99 -O3
LDFLAGS  = -lm
TEST_CFLAGS = -Wall -Wextra -Werror -std=c99 -O2

%.o: %.c
	@echo "[CC] $@"
	@$(CC) $(CPPFLAGS) $(CFLAGS) -c $< -o $@ 

OBJECTS=$(SOURCES:%.c=%.o)

all: libcmsgpack.a

test: tests/test_cmsgpack
	./tests/test_cmsgpack

tests/test_cmsgpack: tests/test_cmsgpack.c cmsgpack.c cmsgpack.h
	$(CC) $(CPPFLAGS) $(TEST_CFLAGS) -I. tests/test_cmsgpack.c cmsgpack.c $(LDFLAGS) -o $@

sanitize: tests/test_cmsgpack.c cmsgpack.c cmsgpack.h
	$(CC) $(CPPFLAGS) -std=c99 -g -O1 -fno-omit-frame-pointer \
		-fsanitize=address,undefined -I. tests/test_cmsgpack.c cmsgpack.c \
		$(LDFLAGS) -o tests/test_cmsgpack_sanitize
	ASAN_OPTIONS=detect_leaks=0:abort_on_error=1 \
		UBSAN_OPTIONS=print_stacktrace=1:halt_on_error=1 \
		./tests/test_cmsgpack_sanitize

libcmsgpack.a: $(OBJECTS)
	$(AR) rcs $@ $(OBJECTS)

clean:
	@echo "[CLEAN]"
	@$(RM) *.o *.a tests/test_cmsgpack tests/test_cmsgpack_sanitize

indent:
	clang-format -style=LLVM -i *.c *.h

.PHONY: all clean indent test sanitize
