SRCDIR ?= /opt/fpp/src
include $(SRCDIR)/makefiles/common/setup.mk
include $(SRCDIR)/makefiles/platform/*.mk

all: libfpp-HinksPixSync.$(SHLIB_EXT)
debug: all

OBJECTS_fpp_HinksPixSync_so += src/FPPHinksPixSync.o
LIBS_fpp_HinksPixSync_so += -L$(SRCDIR) -lfpp -ljsoncpp
CXXFLAGS_src/FPPHinksPixSync.o += -I$(SRCDIR)

%.o: %.cpp Makefile
	$(CCACHE) $(CC) $(CFLAGS) $(CXXFLAGS) $(CXXFLAGS_$@) -c $< -o $@

libfpp-HinksPixSync.$(SHLIB_EXT): $(OBJECTS_fpp_HinksPixSync_so) $(SRCDIR)/libfpp.$(SHLIB_EXT)
	$(CCACHE) $(CC) -shared $(CFLAGS_$@) $(OBJECTS_fpp_HinksPixSync_so) $(LIBS_fpp_HinksPixSync_so) $(LDFLAGS) -o $@

clean:
	rm -f libfpp-HinksPixSync.$(SHLIB_EXT) $(OBJECTS_fpp_HinksPixSync_so)
