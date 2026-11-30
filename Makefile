CC ?= cc
CFLAGS ?= -O2
CPPFLAGS ?=
WARNINGS = -std=c99 -Wall -Wextra -Wpedantic
PREFIX ?= /usr/local
BINDIR ?= $(PREFIX)/bin
MANDIR ?= $(PREFIX)/share/man
PROGRAMS = beacon chronicle delta diffuse probe pulse relic scan seal shade signal splice trace vault
BINARIES = $(PROGRAMS:%=build/%)

.PHONY: all check clean install list-programs
all: $(BINARIES)

list-programs:
	@printf '%s\n' $(PROGRAMS)

build:
	mkdir -p $@

define program_rule
build/$(1): src/$(1)/$(1).c | build
	$$(CC) $$(CPPFLAGS) $$(CFLAGS) $$(WARNINGS) $$(LDFLAGS) $$< -o $$@ $$(LDLIBS)
endef

$(foreach program,$(filter-out seal vault,$(PROGRAMS)),$(eval $(call program_rule,$(program))))

build/seal: src/seal/seal.c | build
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARNINGS) $(LDFLAGS) $< -o $@ -lcrypto $(LDLIBS)

build/vault: src/vault/vault.c | build
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARNINGS) $(LDFLAGS) $< -o $@ -larchive -lcrypto $(LDLIBS)

build/check: tests/check.c | build
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARNINGS) $(LDFLAGS) $< -o $@ $(LDLIBS)

build/check-delta: tests/delta.c | build
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARNINGS) $(LDFLAGS) $< -o $@ $(LDLIBS)

build/check-vault: tests/vault.c | build
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARNINGS) $(LDFLAGS) $< -o $@ -larchive $(LDLIBS)

build/check-scan: tests/scan.c | build
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARNINGS) $(LDFLAGS) $< -o $@ $(LDLIBS)

build/fail-realloc.so: tests/fail_realloc.c | build
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARNINGS) $(LDFLAGS) -shared -fPIC $< -o $@ -ldl $(LDLIBS)

build/check-regressions: tests/regressions.c | build
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARNINGS) $(LDFLAGS) $< -o $@ $(LDLIBS)

build/check-install: tests/install.c | build
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARNINGS) $(LDFLAGS) $< -o $@ $(LDLIBS)

check: all build/check build/check-delta build/check-vault build/check-scan build/fail-realloc.so build/check-regressions build/check-install
	./build/check
	./build/check-delta
	./build/check-vault
	./build/check-scan
	./build/check-regressions
	./build/check-install

install: all
	install -d '$(DESTDIR)$(BINDIR)' '$(DESTDIR)$(MANDIR)/man1'
	install -m 755 $(BINARIES) '$(DESTDIR)$(BINDIR)'
	install -m 644 $(PROGRAMS:%=man/man1/%.1) '$(DESTDIR)$(MANDIR)/man1'

clean:
	rm -rf build
