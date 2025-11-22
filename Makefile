CXX         := clang++
CC          := clang
OPT         := opt
CMAKE       := cmake
LLVM_CONFIG := llvm-config

BUILD_DIR   := build
SRC_DIR     := src
TEST_DIR    := test

PLUGIN      := $(BUILD_DIR)/DeadStorePass.so
PASS_NAME   := dead-store-pass

# Compiler Flags for Test Cases
# -O0: Disable standard optimization
# -disable-O0-optnone: Allow us to run 'opt' manually later
# -S -emit-llvm: Output human-readable LLVM IR
CLANG_FLAGS := -O0 -Xclang -disable-O0-optnone -S -emit-llvm


.PHONY: all clean build test test-basic test-branch test-pointer help

all: build

build:
	@echo "--- Configuring and Building Plugin ---"
	@mkdir -p $(BUILD_DIR)
	$(CMAKE) -S . -B $(BUILD_DIR) -G Ninja -DLLVM_DIR="$$($(LLVM_CONFIG) --cmakedir)"
	$(CMAKE) --build $(BUILD_DIR)

clean:
	@echo "--- Cleaning ---"
	rm -rf $(BUILD_DIR)
	rm -f $(TEST_DIR)/*.ll


.SECONDARY:

$(TEST_DIR)/%.ll: $(TEST_DIR)/%.c
	@echo "--- Compiling $< to LLVM IR ---"
	$(CC) $(CLANG_FLAGS) $< -o $@

$(TEST_DIR)/%_out.ll: $(TEST_DIR)/%.ll $(PLUGIN)
	@echo "--- Running DeadStorePass on $< ---"
	$(OPT) -load-pass-plugin=$(PLUGIN) -passes="$(PASS_NAME)" -S $< -o $@


test-basic: $(TEST_DIR)/test_out.ll
	@echo "--- Diffing Basic Test (Should delete store) ---"
	@diff -y $(TEST_DIR)/test.ll $(TEST_DIR)/test_out.ll --color=always || echo "Diff found (Good!)" 

test-branch: $(TEST_DIR)/branch_out.ll
	@echo "--- Diffing Branch Test (Should KEEP store) ---"
	@diff -y $(TEST_DIR)/branch.ll $(TEST_DIR)/branch_out.ll --color=always || echo "Diff found!" 

test-pointer: $(TEST_DIR)/pointer_out.ll
	@echo "--- Diffing Pointer Test (Should DELETE store with AA) ---"
	@diff -y $(TEST_DIR)/pointer.ll $(TEST_DIR)/pointer_out.ll --color=always || echo "Diff found!" 

test-esc-pointer: $(TEST_DIR)/escape_pointer_out.ll
	@echo "--- Diffing Escape Pointer Test ---"
	@diff -y $(TEST_DIR)/escape_pointer.ll $(TEST_DIR)/escape_pointer_out.ll --color=always 

test: test-basic test-branch test-pointer test-esc-pointer 

help:
	@echo "Available commands:"
	@echo "  make          - Build the LLVM Pass Plugin"
	@echo "  make clean    - Remove build directory and generated .ll files"
	@echo "  make test     - Run all test cases"
	@echo "  make test-basic   - Run the simple test.c case"
	@echo "  make test-branch  - Run the if/else control flow case"
	@echo "  make test-pointer - Run the pointer alias case"