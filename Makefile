SOURCES=\
cmsgpack.c

CPPFLAGS = -D_DEFAULT_SOURCE
CFLAGS   = -Wall -std=c99 -fms-extensions -O3
LDFLAGS  = -lm

%.o: %.c
	@echo "[CC] $@"
	@$(CC) $(CPPFLAGS) $(CFLAGS) -c $< -o $@ 

OBJECTS=$(SOURCES:%.c=%.o)

all: libcmsgpack.a

libcmsgpack.a: $(OBJECTS)
	$(AR) rcs $@ $(OBJECTS)

clean:
	@echo "[CLEAN]"
	@$(RM) *.o *.a

indent:
	clang-format -style=LLVM -i *.c *.h


