# Multilevel message exchange over a noisy channel.
#
#   make            build ./start and ./proc
#   make ipcclean   remove IPC objects left behind by a killed ./start
#                   (only when no ./start is running)
#   make clean      remove build outputs

CC      = gcc
SRCDIR  = src
INCDIR  = include
OBJDIR  = build
CFLAGS  = -std=gnu11 -Wall -Wextra -O2 -pthread -I$(INCDIR)
LDFLAGS = -pthread

HEADERS    = $(wildcard $(INCDIR)/*.h)
START_OBJS = $(addprefix $(OBJDIR)/,start.o enc.o chan.o ipc.o hash.o)
PROC_OBJS  = $(addprefix $(OBJDIR)/,proc.o ipc.o)

.PHONY: all clean ipcclean

all: start proc

start: $(START_OBJS)
	$(CC) $(LDFLAGS) -o $@ $^

proc: $(PROC_OBJS)
	$(CC) $(LDFLAGS) -o $@ $^

$(OBJDIR)/%.o: $(SRCDIR)/%.c $(HEADERS) | $(OBJDIR)
	$(CC) $(CFLAGS) -c -o $@ $<

$(OBJDIR):
	mkdir -p $@

# The keys are ftok(".", 'A'..'D') for the shared memory segments and
# ftok(".", 'a'..'d') for the semaphore sets (see src/ipc.c), computed here the
# way glibc's ftok() does: proj_id << 24 | (st_dev & 0xff) << 16 | (st_ino & 0xffff).
ipcclean:
	@dev=$$(stat -c %d .); ino=$$(stat -c %i .); found=0; \
	for proj in 65 66 67 68 97 98 99 100; do \
		key=$$(printf '0x%08x' $$(( (proj << 24) | ((dev & 0xff) << 16) | (ino & 0xffff) ))); \
		if [ $$proj -lt 97 ]; then kind=-M; else kind=-S; fi; \
		if ipcrm $$kind $$key 2>/dev/null; then \
			echo "removed $$( [ $$kind = -M ] && echo 'shared memory' || echo 'semaphore set') $$key"; \
			found=1; \
		fi; \
	done; \
	[ $$found = 1 ] || echo "no IPC objects of this project found"

clean:
	rm -rf start proc $(OBJDIR)
