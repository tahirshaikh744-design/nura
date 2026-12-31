CC ?= cc
CFLAGS := -std=c99 -Wall -Wextra -Werror -pedantic -Wvla
RELEASE_CFLAGS := $(CFLAGS) -O2

BUILD_DIR := build
NURAC := $(BUILD_DIR)/nurac
SRCS := \
	compiler/diag.c \
	compiler/lexer.c \
	compiler/parser.c \
	compiler/ast_print.c \
	compiler/loader.c \
	compiler/sema.c \
	compiler/codegen_c.c \
	compiler/driver.c \
	compiler/fmt.c \
	compiler/main.c

.PHONY: all release test fmt-check bench package clean

all: $(NURAC)

$(NURAC): $(SRCS) compiler/nura.h
	@mkdir -p "$(BUILD_DIR)"
	"$(CC)" $(CFLAGS) -o "$(NURAC)" \
		"compiler/diag.c" \
		"compiler/lexer.c" \
		"compiler/parser.c" \
		"compiler/ast_print.c" \
		"compiler/loader.c" \
		"compiler/sema.c" \
		"compiler/codegen_c.c" \
		"compiler/driver.c" \
		"compiler/fmt.c" \
		"compiler/main.c"

release:
	sh "build.sh" --release

test:
	sh "build.sh" --test

fmt-check: $(NURAC)
	@set -- ; \
	for d in "std" "examples" "tests/std" "benchmarks"; do \
		if [ -d "$$d" ]; then \
			for f in "$$d"/*.nura; do \
				if [ -f "$$f" ]; then set -- "$$@" "$$f"; fi; \
			done; \
		fi; \
	done; \
	"$(NURAC)" fmt --check "$$@"

bench:
	sh "benchmarks/run_benchmarks.sh"

package:
	sh "build.sh" --package

clean:
	rm -rf "$(BUILD_DIR)"
