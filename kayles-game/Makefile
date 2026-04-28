CC      = gcc
CFLAGS  = -Wall -Wextra -O2 -std=gnu17 -Isrc
LDFLAGS =

.PHONY: all clean

TARGET1 = kayles_client
TARGET2 = kayles_server

OBJDIR  = build

all: $(TARGET1) $(TARGET2)

$(OBJDIR):
	mkdir -p $(OBJDIR)

$(OBJDIR)/%.o: src/%.c | $(OBJDIR)
	$(CC) $(CFLAGS) -c $< -o $@

$(TARGET1): $(OBJDIR)/kayles_client.o $(OBJDIR)/kayles_common.o $(OBJDIR)/common.o $(OBJDIR)/err.o
	$(CC) $(LDFLAGS) $^ -o $@

$(TARGET2): $(OBJDIR)/kayles_server.o $(OBJDIR)/kayles_common.o $(OBJDIR)/common.o $(OBJDIR)/err.o
	$(CC) $(LDFLAGS) $^ -o $@

$(OBJDIR)/err.o:           src/err.c src/err.h | $(OBJDIR)
$(OBJDIR)/common.o:        src/common.c src/err.h src/common.h | $(OBJDIR)
$(OBJDIR)/kayles_common.o: src/kayles_common.c src/kayles_common.h | $(OBJDIR)
$(OBJDIR)/kayles_client.o: src/kayles_client.c src/kayles_common.h src/err.h src/common.h | $(OBJDIR)
$(OBJDIR)/kayles_server.o: src/kayles_server.c src/kayles_common.h src/err.h src/common.h | $(OBJDIR)

clean:
	rm -rf $(OBJDIR) $(TARGET1) $(TARGET2) *~
