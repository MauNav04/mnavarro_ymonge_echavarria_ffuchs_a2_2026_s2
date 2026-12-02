# ============================================================
# Proyecto Grupal 2 - Framework Experimental DLP (Sobel RGBA32)
# CE 4302 - Arquitectura de Computadores II
# Compatible con GNU Make (Linux) y MinGW Make (Windows)
# ============================================================

CXX      ?= g++
CXXFLAGS := -std=c++17 -O3 -DNDEBUG -Wall -Wextra -Wpedantic -Iinclude

OUT_DIR := bin
ifeq ($(OS),Windows_NT)
	EXE       := .exe
	LDFLAGS   := -static
	MKDIR_P    = if not exist "$(subst /,\,$(1))" mkdir "$(subst /,\,$(1))"
	RM_F       = if exist "$(subst /,\,$(1))" del /Q "$(subst /,\,$(1))"
	RUN_BIN    = $(subst /,\,$(1))
	DL_FLAGS  :=
	IMG_FLAGS := -lole32 -lwindowscodecs
	NET_FLAGS := -lws2_32
else
	EXE       :=
	LDFLAGS   :=
	MKDIR_P    = mkdir -p $(1)
	RM_F       = rm -f $(1)
	RUN_BIN    = ./$(1)
	DL_FLAGS  := -ldl
	IMG_FLAGS :=
	NET_FLAGS :=
endif

ifeq ($(OS),Windows_NT)
	ARCH := $(PROCESSOR_ARCHITECTURE)
else
	ARCH := $(shell uname -m)
endif

ifneq (,$(filter $(ARCH),AMD64 x86_64 amd64 i686))
	SIMD_FLAGS ?= -mavx2
else
	SIMD_FLAGS ?=
endif

CORE_OBJS := $(OUT_DIR)/image_rgba.o $(OUT_DIR)/sobel_sequential.o
GPU_OBJS  := $(OUT_DIR)/opencl_loader.o $(OUT_DIR)/sobel_gpu.o
SIMD_OBJS := $(OUT_DIR)/sobel_simd.o
FPGA_OBJS := $(OUT_DIR)/sobel_fpga.o

SEQ_BIN       := $(OUT_DIR)/sobel_seq$(EXE)
GPU_BIN       := $(OUT_DIR)/sobel_gpu$(EXE)
SIMD_BIN      := $(OUT_DIR)/sobel_simd$(EXE)
FPGA_BIN      := $(OUT_DIR)/sobel_fpga$(EXE)
TEST_BIN      := $(OUT_DIR)/test_sobel_sequential$(EXE)
TEST_GPU_BIN  := $(OUT_DIR)/test_sobel_gpu$(EXE)
TEST_SIMD_BIN := $(OUT_DIR)/test_sobel_simd$(EXE)

.PHONY: all build seq seq-save gpu gpu-save validate benchmark simd simd-save fpga fpga-validate fpga-benchmark fpga-mock fpga-save test test-gpu test-simd clean help

all: build

build: $(SEQ_BIN) $(GPU_BIN) $(SIMD_BIN) $(FPGA_BIN) $(TEST_BIN) $(TEST_GPU_BIN) $(TEST_SIMD_BIN)

$(OUT_DIR):
	$(call MKDIR_P,$(OUT_DIR))

$(OUT_DIR)/image_rgba.o: src/image_rgba.cpp include/image_rgba.hpp | $(OUT_DIR)
	$(CXX) $(CXXFLAGS) -c $< -o $@

$(OUT_DIR)/sobel_sequential.o: src/secuencial/sobel_sequential.cpp include/sobel_sequential.hpp include/image_rgba.hpp | $(OUT_DIR)
	$(CXX) $(CXXFLAGS) -c $< -o $@

$(OUT_DIR)/sobel_simd.o: src/simd/sobel_simd.cpp include/sobel_simd.hpp include/image_rgba.hpp | $(OUT_DIR)
	$(CXX) $(CXXFLAGS) $(SIMD_FLAGS) -c $< -o $@

$(SEQ_BIN): src/secuencial/main.cpp $(CORE_OBJS) | $(OUT_DIR)
	$(CXX) $(CXXFLAGS) $< $(CORE_OBJS) $(LDFLAGS) -o $@ $(IMG_FLAGS)

$(SIMD_BIN): src/simd/main_simd.cpp $(CORE_OBJS) $(SIMD_OBJS) | $(OUT_DIR)
	$(CXX) $(CXXFLAGS) $(SIMD_FLAGS) $< $(CORE_OBJS) $(SIMD_OBJS) $(LDFLAGS) -o $@ $(IMG_FLAGS)

$(TEST_BIN): tests/test_sobel_sequential.cpp $(CORE_OBJS) | $(OUT_DIR)
	$(CXX) $(CXXFLAGS) $< $(CORE_OBJS) $(LDFLAGS) -o $@ $(IMG_FLAGS)

$(TEST_SIMD_BIN): tests/test_sobel_simd.cpp $(CORE_OBJS) $(SIMD_OBJS) | $(OUT_DIR)
	$(CXX) $(CXXFLAGS) $(SIMD_FLAGS) $< $(CORE_OBJS) $(SIMD_OBJS) $(LDFLAGS) -o $@ $(IMG_FLAGS)

$(OUT_DIR)/opencl_loader.o: src/gpu/opencl_loader.cpp src/gpu/opencl_loader.hpp | $(OUT_DIR)
	$(CXX) $(CXXFLAGS) -c $< -o $@

$(OUT_DIR)/sobel_gpu.o: src/gpu/sobel_gpu.cpp include/sobel_gpu.hpp include/image_rgba.hpp src/gpu/opencl_loader.hpp | $(OUT_DIR)
	$(CXX) $(CXXFLAGS) -Isrc/gpu -c $< -o $@

$(GPU_BIN): src/gpu/main_gpu.cpp $(GPU_OBJS) $(SIMD_OBJS) $(CORE_OBJS) | $(OUT_DIR)
	$(CXX) $(CXXFLAGS) -Isrc/gpu $< $(GPU_OBJS) $(SIMD_OBJS) $(CORE_OBJS) -o $@ $(DL_FLAGS) $(IMG_FLAGS)

$(TEST_GPU_BIN): tests/test_sobel_gpu.cpp $(GPU_OBJS) $(CORE_OBJS) | $(OUT_DIR)
	$(CXX) $(CXXFLAGS) -Isrc/gpu $< $(GPU_OBJS) $(CORE_OBJS) -o $@ $(DL_FLAGS) $(IMG_FLAGS)

$(OUT_DIR)/sobel_fpga.o: src/fpga/sobel_fpga.cpp include/sobel_fpga.hpp include/image_rgba.hpp | $(OUT_DIR)
	$(CXX) $(CXXFLAGS) -c $< -o $@

$(FPGA_BIN): src/fpga/main_fpga.cpp $(FPGA_OBJS) $(SIMD_OBJS) $(CORE_OBJS) | $(OUT_DIR)
	$(CXX) $(CXXFLAGS) $< $(FPGA_OBJS) $(SIMD_OBJS) $(CORE_OBJS) $(LDFLAGS) -o $@ $(NET_FLAGS) $(IMG_FLAGS)

test: $(TEST_BIN)
test: $(TEST_BIN) $(TEST_SIMD_BIN)
	$(call RUN_BIN,$(TEST_BIN))
	$(call RUN_BIN,$(TEST_SIMD_BIN))

test-simd: $(TEST_SIMD_BIN)
	$(call RUN_BIN,$(TEST_SIMD_BIN))

test-gpu: $(TEST_GPU_BIN)
	$(call RUN_BIN,$(TEST_GPU_BIN))

seq: $(SEQ_BIN)
	$(call RUN_BIN,$(SEQ_BIN))

seq-save: $(SEQ_BIN)
	$(call RUN_BIN,$(SEQ_BIN)) --width 512 --height 512 --runs 5 --save $(OUT_DIR)/demo

gpu: $(GPU_BIN)
	$(call RUN_BIN,$(GPU_BIN))

gpu-save: $(GPU_BIN)
	$(call RUN_BIN,$(GPU_BIN)) --save $(OUT_DIR)/demo_gpu

validate: $(GPU_BIN)
	$(call RUN_BIN,$(GPU_BIN)) --validate

benchmark: $(GPU_BIN)
	$(call RUN_BIN,$(GPU_BIN)) --benchmark --csv metricas/gpu/benchmark_gpu

simd: $(SIMD_BIN)
	$(call RUN_BIN,$(SIMD_BIN))

simd-save: $(SIMD_BIN)
	$(call RUN_BIN,$(SIMD_BIN)) --width 512 --height 512 --runs 5 --save $(OUT_DIR)/demo

fpga: $(FPGA_BIN)
	$(call RUN_BIN,$(FPGA_BIN)) --width 64 --height 64

fpga-validate: $(FPGA_BIN)
	$(call RUN_BIN,$(FPGA_BIN)) --validate

fpga-benchmark: $(FPGA_BIN)
	$(call RUN_BIN,$(FPGA_BIN)) --benchmark --csv metricas/fpga/benchmark_fpga.csv

fpga-mock: $(FPGA_BIN)
	$(call RUN_BIN,$(FPGA_BIN)) --mock-tile-test

fpga-save: $(FPGA_BIN)
	$(call RUN_BIN,$(FPGA_BIN)) --width 512 --height 512 --save $(OUT_DIR)/demo_512x512

clean:
	$(call RM_F,$(OUT_DIR)/*.o)
	$(call RM_F,$(SEQ_BIN))
	$(call RM_F,$(GPU_BIN))
	$(call RM_F,$(SIMD_BIN))
	$(call RM_F,$(FPGA_BIN))
	$(call RM_F,$(TEST_BIN))
	$(call RM_F,$(TEST_GPU_BIN))
	$(call RM_F,$(TEST_SIMD_BIN))
	$(call RM_F,$(OUT_DIR)/demo_*.png)

help:
	@echo Reglas disponibles (desde proyecto_2/):
	@echo   make all            - Compila ejecutables (secuencial + SIMD + GPU + FPGA) y pruebas
	@echo   make test           - Ejecuta las pruebas unitarias (secuencial + SIMD)
	@echo   make test-simd      - Ejecuta las pruebas unitarias SIMD
	@echo   make test-gpu       - Ejecuta las pruebas unitarias GPU (OpenCL vs secuencial)
	@echo   make seq            - Ejecuta el baseline secuencial (512x512, 1920x1080, 3840x2160)
	@echo   make seq-save       - Ejecuta secuencial 512x512 y guarda PNGs en bin/demo_*
	@echo   make simd           - Ejecuta el benchmark SIMD y compara speedup vs secuencial
	@echo   make simd-save      - Ejecuta SIMD 512x512 y guarda PNGs en bin/demo_*
	@echo   make gpu            - Ejecuta GPU (Naive vs Tiled 18x18) y valida contra secuencial
	@echo   make gpu-save       - Ejecuta GPU y guarda PNGs en bin/demo_gpu_*
	@echo   make validate       - Ejecuta la bateria --validate (Seq vs SIMD, GPU Naive y GPU Tiled)
	@echo   make benchmark      - Ejecuta --benchmark (512x512, 1080p, 4K) y exporta CSVs en bin/
	@echo   make fpga           - Ejecuta Sobel 64x64 en la DE1-SoC fisica via Virtual JTAG
	@echo   make fpga-validate  - Ejecuta 14 pruebas bit a bit en la DE1-SoC fisica
	@echo   make fpga-benchmark - Benchmark Seq vs SIMD vs FPGA + CSV en bin/benchmark_fpga.csv
	@echo   make fpga-mock      - Valida el motor de tiling con halo (hasta 4K) sin placa fisica
	@echo   make fpga-save      - Ejecuta 512x512 en FPGA y guarda PNGs en bin/demo_512x512_*
	@echo   Nota VTune          - Usar bin/sobel_gpu --profile (seq/simd/gpu_naive/gpu_tiled) W H iters
	@echo   make clean          - Limpia binarios e imagenes generadas
