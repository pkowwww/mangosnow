BUILDDIR = build
PREFIX = /usr/local

all: $(BUILDDIR)/build.ninja
	ninja -C $(BUILDDIR)

$(BUILDDIR)/build.ninja:
	meson setup $(BUILDDIR) --prefix=$(PREFIX)

test: all
	meson test -C $(BUILDDIR)

run: all
	./$(BUILDDIR)/mangosnow

install: all
	meson install -C $(BUILDDIR)

clean:
	rm -rf $(BUILDDIR)

.PHONY: all test run install clean
