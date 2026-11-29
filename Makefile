## Makefile
## Summary: Cross-compiles embdex with its source dependencies.
##
## Author:  KaisarCode
## Website: https://kaisarcode.com
## License: https://www.gnu.org/licenses/lgpl-3.0.html

BIN_DIR := bin
BUILD_DIR := .build
WINE ?= wine
WINE_X86_64_CC ?= x86_64-w64-mingw32-gcc
WINE_X86_64_CXX ?= x86_64-w64-mingw32-g++
WASM_EMCC ?= emcc
WASM_EMCXX ?= em++
WASM_EMAR ?= emar
WASM_NODE ?= node
KC_VERSION := $(shell sed -n 's/.*"version"[[:space:]]*:[[:space:]]*"\([^"]*\)".*/\1/p' manifest.json)
ifeq ($(strip $(KC_VERSION)),)
$(error Missing version in manifest.json)
endif
OSXCROSS_ROOT ?= $(HOME)/.local/share/osxcross/target
OSXCROSS_X86_64_AR := $(shell ls "$(OSXCROSS_ROOT)"/bin/x86_64-apple-darwin*-ar 2>/dev/null | sort -V | tail -n 1)
OSXCROSS_AARCH64_AR := $(shell ls "$(OSXCROSS_ROOT)"/bin/aarch64-apple-darwin*-ar 2>/dev/null | sort -V | tail -n 1)
IOS_DEPLOYMENT_TARGET ?= 13.0
IPHONEOS_SDK ?= $(shell ls -d "$(OSXCROSS_ROOT)"/SDK/iPhoneOS*.sdk 2>/dev/null | sort -V | tail -n 1)
IPHONESIMULATOR_SDK ?= $(shell ls -d "$(OSXCROSS_ROOT)"/SDK/iPhoneSimulator*.sdk 2>/dev/null | sort -V | tail -n 1)
OSXCROSS_IOS_AARCH64_CC := $(OSXCROSS_ROOT)/bin/ios64-clang
OSXCROSS_IOSSIM_AARCH64_CC := $(OSXCROSS_ROOT)/bin/iossim64-clang
OSXCROSS_IOSSIM_X86_64_CC := $(OSXCROSS_ROOT)/bin/iossimx64-clang

ANDROID_HOME ?= $(HOME)/.local/share/android-sdk
NDK_VERSION ?= 27.2.12479018
NDK_BIN ?= $(ANDROID_HOME)/ndk/$(NDK_VERSION)/toolchains/llvm/prebuilt/linux-x86_64/bin
ANDROID_API ?= 21

NATIVE_ARCH := $(shell uname -m)
NATIVE_SYSTEM := $(shell uname -s)
ifeq ($(NATIVE_ARCH),amd64)
NATIVE_ARCH := x86_64
endif
ifeq ($(NATIVE_ARCH),arm64)
NATIVE_ARCH := aarch64
endif
ifeq ($(NATIVE_ARCH),armv7l)
NATIVE_ARCH := armv7
endif
NATIVE_PLATFORM := linux
NATIVE_EXT := so
ifeq ($(NATIVE_SYSTEM),Darwin)
NATIVE_PLATFORM := macos
NATIVE_EXT := dylib
endif
ifneq ($(filter MINGW% MSYS% CYGWIN%,$(NATIVE_SYSTEM)),)
NATIVE_PLATFORM := windows
NATIVE_EXT := dll
endif
NATIVE_TARGET := $(NATIVE_PLATFORM)/$(NATIVE_ARCH)

LINUX_TARGETS := linux/x86_64 linux/i686 linux/aarch64 linux/armv7 \
    linux/armv7hf linux/riscv64 linux/powerpc64le linux/mips \
    linux/mipsel linux/mips64el linux/s390x linux/loongarch64
WINDOWS_TARGETS := windows/x86_64 windows/i686
MACOS_TARGETS := macos/x86_64 macos/aarch64
IOS_TARGETS := ios/aarch64 iossim/aarch64 iossim/x86_64
ANDROID_TARGETS := android/aarch64 android/armv7
WASM_TARGETS := wasm/wasm32
SUPPORTED_TARGETS := $(LINUX_TARGETS) $(WINDOWS_TARGETS) \
    $(MACOS_TARGETS) $(IOS_TARGETS) $(ANDROID_TARGETS) $(WASM_TARGETS)

.DEFAULT_GOAL := $(NATIVE_TARGET)
.PHONY: all test wine wasm clean build-target check-deps kclibs deps $(SUPPORTED_TARGETS)

all: $(SUPPORTED_TARGETS)

define linux_target
linux/$(1):
	@$(MAKE) -s --no-print-directory build-target TARGET=linux/$(1) \
		TARGET_CC="$(2)" TARGET_CXX="$(3)" TARGET_AR="$(4)" TARGET_EXT=so \
		TARGET_CFLAGS="-fPIC" TARGET_SHARED="-shared" \
		TARGET_SYSTEM_LIBS="-pthread -ldl -lm $(if $(filter armv7 armv7hf mips mipsel mips64el,$(1)),-latomic)"
endef

$(eval $(call linux_target,x86_64,gcc,g++,ar))
$(eval $(call linux_target,i686,i686-linux-gnu-gcc,i686-linux-gnu-g++,i686-linux-gnu-ar))
$(eval $(call linux_target,aarch64,aarch64-linux-gnu-gcc,aarch64-linux-gnu-g++,aarch64-linux-gnu-ar))
$(eval $(call linux_target,armv7,arm-linux-gnueabi-gcc,arm-linux-gnueabi-g++,arm-linux-gnueabi-ar))
$(eval $(call linux_target,armv7hf,arm-linux-gnueabihf-gcc,arm-linux-gnueabihf-g++,arm-linux-gnueabihf-ar))
$(eval $(call linux_target,riscv64,riscv64-linux-gnu-gcc,riscv64-linux-gnu-g++,riscv64-linux-gnu-ar))
$(eval $(call linux_target,powerpc64le,powerpc64le-linux-gnu-gcc,powerpc64le-linux-gnu-g++,powerpc64le-linux-gnu-ar))
$(eval $(call linux_target,mips,mips-linux-gnu-gcc,mips-linux-gnu-g++,mips-linux-gnu-ar))
$(eval $(call linux_target,mipsel,mipsel-linux-gnu-gcc-13,mipsel-linux-gnu-g++-13,mipsel-linux-gnu-ar))
$(eval $(call linux_target,mips64el,mips64el-linux-gnuabi64-gcc,mips64el-linux-gnuabi64-g++,mips64el-linux-gnuabi64-ar))
$(eval $(call linux_target,s390x,s390x-linux-gnu-gcc,s390x-linux-gnu-g++,s390x-linux-gnu-ar))
$(eval $(call linux_target,loongarch64,loongarch64-linux-gnu-gcc,loongarch64-linux-gnu-g++,loongarch64-linux-gnu-ar))

define windows_target
windows/$(1):
	@$(MAKE) -s --no-print-directory build-target TARGET=windows/$(1) \
		TARGET_CC="$(2)" TARGET_CXX="$(3)" TARGET_AR="$(4)" TARGET_EXT=dll TARGET_CFLAGS="" \
		TARGET_SHARED="-shared -Wl,--out-implib,$(BIN_DIR)/windows/$(1)/libembdex.dll.a" \
		TARGET_CLI_EXT=.exe TARGET_SYSTEM_LIBS="-lm"
endef

$(eval $(call windows_target,x86_64,x86_64-w64-mingw32-gcc,x86_64-w64-mingw32-g++,x86_64-w64-mingw32-ar))
$(eval $(call windows_target,i686,i686-w64-mingw32-gcc,i686-w64-mingw32-g++,i686-w64-mingw32-ar))

define macos_target
macos/$(1):
	@$(MAKE) -s --no-print-directory build-target TARGET=macos/$(1) \
		TARGET_CC="$(OSXCROSS_ROOT)/bin/$(2)" \
		TARGET_CXX="$(OSXCROSS_ROOT)/bin/$(3)" TARGET_AR="$(4)" TARGET_EXT=dylib \
		TARGET_CFLAGS="-fPIC" TARGET_SYSTEM_LIBS="-lm" \
		TARGET_SHARED="-dynamiclib -Wl,-install_name,@rpath/libembdex.dylib"
endef

$(eval $(call macos_target,x86_64,o64-clang,o64-clang++,$(OSXCROSS_X86_64_AR)))
$(eval $(call macos_target,aarch64,oa64-clang,oa64-clang++,$(OSXCROSS_AARCH64_AR)))

## iOS device and simulator targets produce static libraries for embedding.
## $(1)=platform  $(2)=arch  $(3)=compiler  $(4)=archiver  $(5)=sysroot  $(6)=minimum flag

define ios_target
$(1)/$(2):
	@test -d "$(5)" || { echo "embdex: missing iOS SDK: $(5)" >&2; exit 1; }
	@$(MAKE) -s --no-print-directory build-target TARGET=$(1)/$(2) \
		TARGET_CC="$(3)" TARGET_CXX="$(3)++" TARGET_AR="$(4)" \
		TARGET_EXT=dylib TARGET_CFLAGS="-fPIC -isysroot $(5) $(6) -Wno-unused-command-line-argument" TARGET_SDK="$(5)" TARGET_LIBRARY_ONLY=1 \
		TARGET_SYSTEM_LIBS="-lm"
endef

$(eval $(call ios_target,ios,aarch64,$(OSXCROSS_IOS_AARCH64_CC),$(OSXCROSS_AARCH64_AR),$(IPHONEOS_SDK),-miphoneos-version-min=$(IOS_DEPLOYMENT_TARGET)))
$(eval $(call ios_target,iossim,aarch64,$(OSXCROSS_IOSSIM_AARCH64_CC),$(OSXCROSS_AARCH64_AR),$(IPHONESIMULATOR_SDK),-mios-simulator-version-min=$(IOS_DEPLOYMENT_TARGET)))
$(eval $(call ios_target,iossim,x86_64,$(OSXCROSS_IOSSIM_X86_64_CC),$(OSXCROSS_X86_64_AR),$(IPHONESIMULATOR_SDK),-mios-simulator-version-min=$(IOS_DEPLOYMENT_TARGET)))

define android_target
android/$(1):
	@$(MAKE) -s --no-print-directory build-target TARGET=android/$(1) \
		TARGET_CC="$(NDK_BIN)/$(2)$(ANDROID_API)-clang" \
		TARGET_CXX="$(NDK_BIN)/$(2)$(ANDROID_API)-clang++" \
		TARGET_AR="$(NDK_BIN)/llvm-ar" \
		TARGET_EXT=so TARGET_CFLAGS="-fPIC" TARGET_SHARED="-shared" \
		TARGET_SYSTEM_LIBS="-ldl -lm"
endef

$(eval $(call android_target,aarch64,aarch64-linux-android))
$(eval $(call android_target,armv7,armv7a-linux-androideabi))

wasm/wasm32:
	@$(MAKE) -s --no-print-directory build-target TARGET=wasm/wasm32 \
		TARGET_CC="$(WASM_EMCC)" TARGET_CXX="$(WASM_EMCXX)" \
		TARGET_AR="$(WASM_EMAR)" \
		TARGET_EXT=mjs TARGET_CFLAGS="-msimd128" TARGET_SYSTEM_LIBS="-lm" \
		TARGET_SHARED="--no-entry -msimd128 -sMODULARIZE=1 -sEXPORT_ES6=1 -sALLOW_MEMORY_GROWTH=1 -sALLOW_TABLE_GROWTH=1 -sFORCE_FILESYSTEM=1 -sEXPORTED_RUNTIME_METHODS=UTF8ToString,stringToUTF8,lengthBytesUTF8,getValue,setValue,HEAPU8,HEAPF32,addFunction,removeFunction,FS -sINITIAL_MEMORY=268435456 -sSTACK_SIZE=4194304 -sEXPORTED_FUNCTIONS=_kc_embdex_strerror,_kc_embdex_version,_kc_embdex_db_open,_kc_embdex_db_collection,_kc_embdex_db_collection_count,_kc_embdex_db_collection_name,_kc_embdex_db_set,_kc_embdex_db_del,_kc_embdex_db_get,_kc_embdex_db_meta_set,_kc_embdex_db_meta_get,_kc_embdex_db_records,_kc_embdex_db_search,_kc_embdex_db_export,_kc_embdex_db_close,_kc_embdex_db_dimension,_kc_embdex_db_metric,_kc_embdex_db_open_file,_kc_embdex_db_save,_malloc,_free"
DEP_ROOT := lib/kaisarcode
DEP_NAMES := hnsw mmap kv
DEP_PATHS := $(foreach dep,$(DEP_NAMES),$(DEP_ROOT)/lib$(dep).c)
DEP_LIB_DIR = $(BUILD_DIR)/deps/$(TARGET)
DEP_LIBS = $(foreach dep,$(DEP_NAMES),$(DEP_LIB_DIR)/lib$(dep).a)
DEP_HEADERS := $(foreach dep,$(DEP_NAMES),$(DEP_ROOT)/lib$(dep).c/src/lib$(dep).h)
DEP_INCLUDES := $(foreach dep,$(DEP_NAMES),-I$(DEP_ROOT)/lib$(dep).c/src)
DEP_LINKS = $(DEP_LIBS) $(TARGET_SYSTEM_LIBS)

KCLIB_BRANCH ?= master
KCLIB_REMOTE ?= https://gitlab.com/kaisarcode

define fetch_kclib
$(DEP_ROOT)/lib$(1).c/src/lib$(1).h:
	@mkdir -p "$(DEP_ROOT)"
	@if [ ! -f "$(DEP_ROOT)/lib$(1).c/src/lib$(1).h" ]; then \
		rm -rf "$(DEP_ROOT)/.lib$(1).c.stage" || exit 1; \
		git clone --quiet --depth 1 --branch "$(KCLIB_BRANCH)" \
			"$(KCLIB_REMOTE)/lib$(1).c.git" "$(DEP_ROOT)/.lib$(1).c.stage" || \
			{ echo "$(2): cannot fetch lib$(1).c" >&2; rm -rf "$(DEP_ROOT)/.lib$(1).c.stage"; exit 1; }; \
		mkdir -p "$(DEP_ROOT)/lib$(1).c" || \
			{ rm -rf "$(DEP_ROOT)/.lib$(1).c.stage"; exit 1; }; \
		rm -rf "$(DEP_ROOT)/lib$(1).c/.git" || exit 1; \
		cp -a "$(DEP_ROOT)/.lib$(1).c.stage/." "$(DEP_ROOT)/lib$(1).c/" || \
			{ echo "$(2): cannot install lib$(1).c" >&2; rm -rf "$(DEP_ROOT)/.lib$(1).c.stage"; exit 1; }; \
		rm -rf "$(DEP_ROOT)/.lib$(1).c.stage" || exit 1; \
	fi
	@test -f "$$@" || { echo "$(2): missing dependency header $$@" >&2; exit 1; }
endef

$(foreach dep,$(DEP_NAMES),$(eval $(call fetch_kclib,$(dep),embdex)))

kclibs: $(DEP_HEADERS)

deps: kclibs
	@mkdir -p "$(DEP_LIB_DIR)"
	@for name in $(DEP_NAMES); do \
		log=$$(mktemp) || exit 1; \
		printf '==> lib%s $(TARGET)\n' "$$name"; \
		$(MAKE) -s --no-print-directory -C "$(DEP_ROOT)/lib$$name.c" "$(TARGET)" > "$$log" 2>&1; \
		status=$$?; \
		sed -e '/^emcmake: cmake -S /d' \
			-e "s|^OK $(TARGET)$$|OK lib$$name $(TARGET)|" "$$log"; \
		rm -f "$$log"; \
		[ "$$status" -eq 0 ] || exit "$$status"; \
		source="$(DEP_ROOT)/lib$$name.c/bin/$(TARGET)/lib$$name.a"; \
		target="$(DEP_LIB_DIR)/lib$$name.a"; \
		test -f "$$source" || { echo "embdex: missing dependency for $(TARGET): $$source" >&2; exit 1; }; \
		if ! cmp -s "$$source" "$$target"; then \
			cp "$$source" "$$target" || exit 1; \
		fi; \
	done

OUT_DIR = $(BIN_DIR)/$(TARGET)
OUT_SHARED = $(OUT_DIR)/libembdex.$(TARGET_EXT)
OUT_STATIC = $(OUT_DIR)/libembdex.a
OUT_CLI = $(OUT_DIR)/embdex$(TARGET_CLI_EXT)
OUT_OBJECT = $(BUILD_DIR)/$(TARGET)/libembdex.o
PARSON_OBJECT = $(BUILD_DIR)/$(TARGET)/parson.o
TARGET_PRODUCT = $(if $(filter ios/% iossim/%,$(TARGET)),$(OUT_STATIC),$(if $(filter wasm/%,$(TARGET)),$(OUT_SHARED),$(OUT_CLI)))

check-deps: deps
	@command -v "$(TARGET_CC)" >/dev/null 2>&1 || { echo "embdex: missing target compiler $(TARGET_CC)" >&2; exit 1; }
	@command -v "$(TARGET_CXX)" >/dev/null 2>&1 || { echo "embdex: missing target C++ linker $(TARGET_CXX)" >&2; exit 1; }
	@command -v "$(TARGET_AR)" >/dev/null 2>&1 || { echo "embdex: missing target archiver $(TARGET_AR)" >&2; exit 1; }
	@for path in $(DEP_LIBS) $(DEP_HEADERS); do \
		test -f "$$path" || { echo "embdex: missing dependency for $(TARGET): $$path" >&2; exit 1; }; \
	done

build-target: check-deps
	@echo "==> embdex $(TARGET)"
	@mkdir -p "$(OUT_DIR)"
	@case "$(TARGET)" in \
		linux/*) system=Linux ;; \
		windows/*) system=Windows ;; \
		macos/*) system=Darwin ;; \
		ios/*|iossim/*) system=iOS ;; \
		android/*) system=Android ;; \
		wasm/*) system=Emscripten ;; \
		*) echo "Unsupported target: $(TARGET)" >&2; exit 1 ;; \
	esac; \
	extra=""; \
	library_only=""; \
	case "$(TARGET)" in \
		android/*) \
			case "$(TARGET)" in \
				android/aarch64) abi=arm64-v8a ;; \
				android/armv7) abi=armeabi-v7a ;; \
			esac; \
			extra="-DCMAKE_TOOLCHAIN_FILE=$(ANDROID_HOME)/ndk/$(NDK_VERSION)/build/cmake/android.toolchain.cmake -DANDROID_ABI=$$abi -DANDROID_PLATFORM=android-21" ;; \
		ios/*|iossim/*) \
			extra="-DCMAKE_OSX_SYSROOT=$(TARGET_SDK) -DCMAKE_OSX_DEPLOYMENT_TARGET=$(IOS_DEPLOYMENT_TARGET)"; \
			library_only="-DKC_LIBRARY_ONLY=1" ;; \
	esac; \
	case "$(TARGET)" in \
		macos/*|ios/*|iossim/*) \
			PATH="$(OSXCROSS_ROOT)/bin:$$PATH"; \
			LD_LIBRARY_PATH="$(OSXCROSS_ROOT)/lib:$${LD_LIBRARY_PATH:-}"; \
			export PATH LD_LIBRARY_PATH ;; \
	esac; \
	compiler_args="-DCMAKE_C_COMPILER=$(TARGET_CC) -DCMAKE_CXX_COMPILER=$(TARGET_CXX)"; \
	if [ "$$system" = Android ]; then compiler_args=""; fi; \
	cmake_command=cmake; \
	if [ "$$system" = Emscripten ]; then cmake_command="emcmake cmake"; fi; \
	mkdir -p "$(BUILD_DIR)/$(TARGET)" || exit 1; \
	configure_errors="$(BUILD_DIR)/$(TARGET)/configure.stderr"; \
	configure() { \
		$$cmake_command -S . -B "$(BUILD_DIR)/$(TARGET)" -G Ninja -Wno-dev \
			--no-warn-unused-cli \
			-DCMAKE_BUILD_TYPE=Release -DCMAKE_SYSTEM_NAME="$$system" \
			$$compiler_args \
			-DCMAKE_AR="$$(command -v "$(TARGET_AR)")" \
			-DCMAKE_C_FLAGS="$(TARGET_CFLAGS)" \
			-DCMAKE_CXX_FLAGS="$(TARGET_CFLAGS)" \
			-DKC_TARGET="$(TARGET)" \
			$$library_only \
			-DKC_SHARED_FLAGS="$(TARGET_SHARED)" \
			-DKC_SYSTEM_LIBS="$(TARGET_SYSTEM_LIBS)" \
			$$extra > /dev/null 2> "$$configure_errors"; \
	}; \
	configure; \
	configure_status=$$?; \
	if [ "$$configure_status" -ne 0 ]; then \
		cat "$$configure_errors" >&2; \
		exit "$$configure_status"; \
	fi; \
	if [ "$$system" = Emscripten ]; then \
		sed '/^emcmake: cmake -S /d' "$$configure_errors" >&2; \
	else \
		cat "$$configure_errors" >&2; \
	fi; \
	rm -f "$$configure_errors"; \
	cmake --build "$(BUILD_DIR)/$(TARGET)" || exit 1
	@if [ "$(TARGET)" = "wasm/wasm32" ]; then \
		cp "src/libembdex.js" "$(OUT_DIR)/libembdex.js" && \
		printf '%s\n' '{"type":"module"}' > "$(OUT_DIR)/package.json"; \
	fi
	@echo "OK embdex $(TARGET)"

$(BUILD_DIR)/test/embdex-test: src/test.c src/libembdex.h $(BIN_DIR)/$(NATIVE_TARGET)/libembdex.$(NATIVE_EXT)
	@mkdir -p "$(BUILD_DIR)/test"
	@$(CC) -std=c11 -O2 -Wall -Wextra -Werror -DKC_TEST_VERSION=\"$(KC_VERSION)\" -Isrc \
		$(DEP_INCLUDES) \
		-o "$@" src/test.c -L"$(BIN_DIR)/$(NATIVE_TARGET)" \
		-lembdex

test:
	@if [ -n "$(filter wasm,$(MAKECMDGOALS))" ]; then \
		if ! command -v "$(WASM_EMCC)" >/dev/null 2>&1 || \
			! command -v "$(WASM_EMCXX)" >/dev/null 2>&1; then \
			echo "Missing Emscripten compiler or linker" >&2; exit 1; \
		fi; \
		node="$(WASM_NODE)"; \
		if [ -n "$(EMSDK_NODE)" ]; then node="$(EMSDK_NODE)"; fi; \
		if ! command -v "$$node" >/dev/null 2>&1; then \
			echo "Missing Emscripten test runtime: $$node" >&2; exit 1; \
		fi; \
		$(MAKE) -s --no-print-directory wasm/wasm32 || exit 1; \
		mkdir -p "$(BUILD_DIR)/test-wasm" || exit 1; \
		"$(WASM_EMCC)" -std=c11 -O2 -msimd128 -Wall -Wextra -Werror -DKC_TEST_VERSION=\"$(KC_VERSION)\" -Isrc \
			$(DEP_INCLUDES) -c -o "$(BUILD_DIR)/test-wasm/embdex-test.o" src/test.c || exit 1; \
		"$(WASM_EMCXX)" -msimd128 -o "$(BUILD_DIR)/test-wasm/embdex-test.js" \
			"$(BUILD_DIR)/test-wasm/embdex-test.o" \
			"$(BIN_DIR)/wasm/wasm32/libembdex.a" \
			"$(BUILD_DIR)/deps/wasm/wasm32/libhnsw.a" \
			"$(BUILD_DIR)/deps/wasm/wasm32/libmmap.a" \
			"$(BUILD_DIR)/deps/wasm/wasm32/libkv.a" \
			-lm -sINITIAL_MEMORY=268435456 -sSTACK_SIZE=4194304 || exit 1; \
		"$(if $(EMSDK_NODE),$(EMSDK_NODE),$(WASM_NODE))" src/testjs.mjs; \
	elif [ -n "$(filter wine,$(MAKECMDGOALS))" ]; then \
		if ! command -v "$(WINE)" >/dev/null 2>&1; then \
			echo "Missing Wine runtime: $(WINE)" >&2; exit 1; \
		fi; \
		if ! command -v "$(WINE_X86_64_CC)" >/dev/null 2>&1 || \
			! command -v "$(WINE_X86_64_CXX)" >/dev/null 2>&1; then \
			echo "Missing Windows cross-compilers" >&2; exit 1; \
		fi; \
		$(MAKE) -s --no-print-directory windows/x86_64 || exit 1; \
		for file in libembdex.dll libembdex.dll.a embdex.exe; do \
			if [ ! -f "$(BIN_DIR)/windows/x86_64/$$file" ]; then \
				echo "Missing Windows artifact: $$file; run make windows/x86_64" >&2; \
				exit 1; \
			fi; \
		done; \
		mkdir -p "$(BUILD_DIR)/test-wine" || exit 1; \
		"$(WINE_X86_64_CC)" -std=c11 -O2 -Wall -Wextra -Werror -DKC_TEST_VERSION=\"$(KC_VERSION)\" -Isrc \
			$(DEP_INCLUDES) -o "$(BUILD_DIR)/test-wine/embdex-test.exe" src/test.c \
			-L"$(BIN_DIR)/windows/x86_64" -lembdex \
			|| exit 1; \
		cp "$(BIN_DIR)/windows/x86_64/libembdex.dll" \
			"$(BIN_DIR)/windows/x86_64/embdex.exe" \
			"$(BUILD_DIR)/test-wine/" || exit 1; \
		for dll in \
			"$$($(WINE_X86_64_CC) -print-file-name=libgcc_s_seh-1.dll)" \
			"$$($(WINE_X86_64_CXX) -print-file-name=libstdc++-6.dll)" \
			"$$($(WINE_X86_64_CXX) -print-file-name=libwinpthread-1.dll)"; do \
			if [ -f "$$dll" ]; then \
				cp "$$dll" "$(BUILD_DIR)/test-wine/" || exit 1; \
			fi; \
		done; \
		(cd "$(BUILD_DIR)/test-wine" && \
			EGL_LOG_LEVEL=fatal WINEDEBUG=-all "$(WINE)" embdex-test.exe all); \
	else \
		$(MAKE) -s --no-print-directory $(NATIVE_TARGET) || exit 1; \
		$(MAKE) -s --no-print-directory "$(BUILD_DIR)/test/embdex-test" || exit 1; \
		cp "$(BIN_DIR)/$(NATIVE_TARGET)/embdex$(TARGET_CLI_EXT)" \
			"$(BUILD_DIR)/test/" || exit 1; \
		(cd "$(BUILD_DIR)/test" && \
			LD_LIBRARY_PATH="$(CURDIR)/$(BIN_DIR)/$(NATIVE_TARGET):$$LD_LIBRARY_PATH" \
			DYLD_LIBRARY_PATH="$(CURDIR)/$(BIN_DIR)/$(NATIVE_TARGET):$$DYLD_LIBRARY_PATH" \
			./embdex-test combined || exit 1; \
			if ./embdex --help | grep -q '^Commands:' && \
			./embdex --version | grep -Fxq "$(KC_VERSION)" && \
			rm -f cli-test.bin && \
			./embdex new cli-test.bin && \
			./embdex new cli-test.bin --collection products --dimension 2 && \
			./embdex set cli-test.bin --collection products --id shoes \
				--reference "Running shoes" --vector 1,0 \
				--metadata '{"category":"sport"}' && \
			./embdex set cli-test.bin --collection products --id boots \
				--reference "Hiking boots" --vector 0,1 \
				--metadata '{"category":"outdoor"}' && \
			./embdex get cli-test.bin | grep -q '"products"' && \
			./embdex get cli-test.bin --collection products --limit 1 \
				--offset 1 | grep -q '"id":"shoes"' && \
			./embdex get cli-test.bin --collection products --filter \
				'{"category":"sport"}' | grep -q '"total":1' && \
			./embdex get cli-test.bin --collection products --id shoes \
				| grep -q '"category":"sport"' && \
			./embdex search cli-test.bin --collection products --vector 1,0 \
				--filter '{"category":"sport"}' | grep -q '"id":"shoes"' && \
			! ./embdex search cli-test.bin --collection products \
				--vector 1,0 --limit 0 >/dev/null 2>&1 && \
			! ./embdex set cli-test.bin --collection products --id shoes \
				--reference "Invalid" --vector 1 >/dev/null 2>&1 && \
			! ./embdex get cli-test.bin --collection products \
				--filter 'invalid' >/dev/null 2>&1 && \
			! ./embdex new cli-test.bin products --dimension 2 \
				>/dev/null 2>&1 && \
			./embdex del cli-test.bin --collection products --id shoes \
				--metadata && \
			./embdex get cli-test.bin --collection products --id shoes \
				| grep -q '"metadata":null' && \
			./embdex del cli-test.bin --collection products --id shoes && \
			./embdex get cli-test.bin --collection products \
				| grep -q '"total":1' && \
			rm -f cli-test.bin; then \
				echo '[25/25] [PASS] cli_commands: CLI commands, named options and invalid arguments'; \
				echo '25 passed, 0 failed'; \
			else \
				rm -f cli-test.bin; \
				echo '[25/25] [FAIL] cli_commands: CLI commands, named options and invalid arguments' >&2; \
				echo '24 passed, 1 failed'; \
				exit 1; \
			fi); \
	fi

wine:
	@if [ -z "$(filter test,$(MAKECMDGOALS))" ]; then \
		echo "Use 'make test wine' to run tests through Wine." >&2; \
		exit 1; \
	fi
	@:

wasm:
	@if [ -z "$(filter test,$(MAKECMDGOALS))" ]; then \
		echo "Use 'make test wasm' to run tests through Emscripten and Node.js." >&2; \
		exit 1; \
	fi
	@:

clean:
	@rm -rf "$(BIN_DIR)" "$(BUILD_DIR)"
	@echo "OK clean"
