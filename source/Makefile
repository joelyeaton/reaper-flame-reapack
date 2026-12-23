# MP3 (FLAME) render format for REAPER on macOS (universal: Apple silicon and Intel).
#   make deps     fetch FLAME (pinned), the REAPER SDK and WDL into build/
#   make          build build/out/reaper_flame.dylib and build/out/FLAME/libflame.dylib
#   make install  copy both into REAPER's UserPlugins (restart REAPER to load)
#   make release  Developer ID signed and notarized copies in build/release (for reapack/publish.sh)

FLAME_COMMIT := 7f495df1fab3872e51bdd28ddcdc6dec3a5777c1
SDK_COMMIT   := 61cc0d4ada1e4d8438186ed8ba5e5f9d72b148b9
WDL_COMMIT   := 5b46da575f5c35f022b56df36deffa8809a130ce

USERPLUGINS := $(HOME)/Library/Application Support/REAPER/UserPlugins
OUT := build/out
PLUGIN := $(OUT)/reaper_flame.dylib
REL := build/release
SIGN_ID := Developer ID Application: Yeaton Studios LLC (45SSJ94C2W)
NOTARY_PROFILE := yeaton-notary
FLAMELIB := $(OUT)/FLAME/libflame.dylib

CXX := clang++
CXXFLAGS := -std=c++17 -O2 -arch arm64 -arch x86_64 -mmacosx-version-min=11.0 -DSWELL_PROVIDED_BY_APP \
            -fvisibility=hidden -Wall -Wno-unused-function -Wno-deprecated-declarations

all: $(PLUGIN) $(FLAMELIB)

$(PLUGIN): src/reaper_flame.cpp | build/WDL build/reaper-sdk
	mkdir -p $(OUT)
	ln -sfn ../WDL/WDL build/reaper-sdk/WDL
	$(CXX) $(CXXFLAGS) -dynamiclib -o $@ src/reaper_flame.cpp build/WDL/WDL/swell/swell-modstub.mm \
		-framework Cocoa -framework Carbon
	codesign --force -s - $@

# FLAME's own build script, renamed so it can't be mistaken for REAPER's libmp3lame.dylib.
$(FLAMELIB): | build/src
	mkdir -p $(OUT)/FLAME
	LAME_OUT="$(CURDIR)/$@" bash build/src/build-dylib.sh
	install_name_tool -id @loader_path/libflame.dylib $@
	codesign --force -s - $@
	cp build/src/COPYING $(OUT)/FLAME/COPYING
	echo "$(FLAME_COMMIT)" > $(OUT)/FLAME/COMMIT

deps: build/src build/reaper-sdk build/WDL

build/src:
	mkdir -p $@ && cd $@ && git init -q . && git fetch -q --depth 1 https://github.com/marcoarment/flame.git $(FLAME_COMMIT) && git checkout -q FETCH_HEAD
build/reaper-sdk:
	mkdir -p $@ && cd $@ && git init -q . && git fetch -q --depth 1 https://github.com/justinfrankel/reaper-sdk.git $(SDK_COMMIT) && git checkout -q FETCH_HEAD
build/WDL:
	mkdir -p $@ && cd $@ && git init -q . && git fetch -q --depth 1 https://github.com/justinfrankel/WDL.git $(WDL_COMMIT) && git checkout -q FETCH_HEAD

install: all
	mkdir -p "$(USERPLUGINS)/FLAME"
	# Remove, then copy: overwriting a signed library in place makes macOS kill any process that loads it,
	# including a REAPER that already has it open. A new file leaves a running REAPER on the old one.
	# reaper_flame-arm64.dylib is the name builds before 1.0.0 used.
	rm -f "$(USERPLUGINS)/reaper_flame.dylib" "$(USERPLUGINS)/reaper_flame-arm64.dylib" "$(USERPLUGINS)/FLAME/libflame.dylib"
	cp $(PLUGIN) "$(USERPLUGINS)/"
	cp $(FLAMELIB) $(OUT)/FLAME/COPYING $(OUT)/FLAME/COMMIT "$(USERPLUGINS)/FLAME/"
	@echo "Installed. Restart REAPER, then pick 'MP3 (FLAME)' as the render format."

uninstall:
	rm -f "$(USERPLUGINS)/reaper_flame.dylib" "$(USERPLUGINS)/reaper_flame-arm64.dylib"
	rm -rf "$(USERPLUGINS)/FLAME"

# Signed with the Developer ID and a secure timestamp, then notarized. A bare library can't be
# stapled, so Gatekeeper looks the ticket up online if it ever checks (ReaPack's downloads carry
# no quarantine flag, so it normally doesn't).
release: all
	rm -rf $(REL) && mkdir -p $(REL)/FLAME
	cp $(PLUGIN) $(REL)/
	cp $(FLAMELIB) $(OUT)/FLAME/COPYING $(OUT)/FLAME/COMMIT $(REL)/FLAME/
	codesign --force --timestamp --options runtime -s "$(SIGN_ID)" $(REL)/reaper_flame.dylib $(REL)/FLAME/libflame.dylib
	codesign --verify --strict -v $(REL)/reaper_flame.dylib $(REL)/FLAME/libflame.dylib
	ditto -c -k --keepParent $(REL) build/release-notarize.zip
	xcrun notarytool submit build/release-notarize.zip --keychain-profile "$(NOTARY_PROFILE)" --wait
	rm -f build/release-notarize.zip
	git -C build/src archive --format=tar.gz --prefix=flame-$(shell echo $(FLAME_COMMIT) | cut -c1-7)/ -o "$(CURDIR)/$(REL)/flame-source-$(shell echo $(FLAME_COMMIT) | cut -c1-7).tar.gz" HEAD

clean:
	rm -rf $(OUT) $(REL)

.PHONY: all deps install uninstall release clean
