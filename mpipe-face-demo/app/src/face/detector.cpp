/*
 * Copyright 2026 Arm Limited and/or its affiliates.
 * SPDX-License-Identifier: Apache-2.0
 * Modified for E8 Cortex-A32/Zephyr: direct matching ExecuTorch runtime,
 * scalar int8 conversion, U85 completion checks and Zephyr timing.
 * Box decode derives from the pinned traffic demo; see models/face/README.md.
 */
#include "face.h"
#include "face_fixture.h"
#include "face_model.h"
#include "image.h"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <executorch/extension/data_loader/buffer_data_loader.h>
#include <executorch/runtime/executor/program.h>
#include <executorch/runtime/platform/runtime.h>
#include <new>
#include <utility>
#include <zephyr/device.h>
#include <zephyr/kernel.h>
#include <zephyr/sys/printk.h>

namespace et = executorch::runtime;
namespace aten = executorch::aten;
namespace {
alignas(64) const uint8_t model[] = {
#include "face_model.inc"
};
/* CPU-only method metadata; constants stay in MRAM and NPU scratch in SRAM1. */
alignas(64) uint8_t method_pool[65536];
#ifdef CONFIG_FACE_FVP_MEMORY
#define FACE_NPU_BUFFER alignas(64)
#else
#define FACE_NPU_BUFFER __attribute__((section(".npu_arena"), aligned(64)))
#endif
FACE_NPU_BUFFER uint8_t planned_pool[FACE_PLANNED_BYTES];
FACE_NPU_BUFFER uint8_t temp_pool[FACE_SCRATCH_BYTES];
/* CPU staging is cacheable SRAM0; the delegate copies it to shared scratch. */
alignas(64) int8_t input[FACE_INPUT_SIZE * FACE_INPUT_SIZE * 3];
int8_t lut[256];
alignas(64) const uint8_t fixture[] = {
#include "face_fixture.inc"
};
static_assert(sizeof(fixture) == sizeof(input), "Fixture must match the model input size");
static_assert(FACE_SIDE == FACE_INPUT_SIZE, "Camera crop must match the model input size");
et::MemoryAllocator method_allocator(sizeof(method_pool), method_pool);
et::MemoryAllocator temp_allocator(sizeof(temp_pool), temp_pool);
et::Span<uint8_t> planned_spans[] = {{planned_pool, sizeof(planned_pool)}};
et::HierarchicalAllocator planned_memory({planned_spans, 1});
et::MemoryManager memory(&method_allocator, &planned_memory, &temp_allocator);
executorch::extension::BufferDataLoader loader(model, sizeof(model));
alignas(et::Program) uint8_t program_storage[sizeof(et::Program)];
alignas(et::Method) uint8_t method_storage[sizeof(et::Method)];
et::Program *program;
et::Method *method;
aten::TensorImpl::SizesType input_sizes[] = {1, FACE_INPUT_SIZE, FACE_INPUT_SIZE, 3};
aten::TensorImpl::DimOrderType order[] = {0, 1, 2, 3};
aten::TensorImpl input_impl(aten::ScalarType::Char, 4, input_sizes, input, order);

float iou(const face_box &a, const face_box &b)
{
    const float w = std::min(a.x2, b.x2) - std::max(a.x1, b.x1);
    const float h = std::min(a.y2, b.y2) - std::max(a.y1, b.y1);
    if (w <= 0 || h <= 0)
    {
        return 0;
    }
    const float area = w * h;
    return area / ((a.x2 - a.x1) * (a.y2 - a.y1) + (b.x2 - b.x1) * (b.y2 - b.y1) - area);
}

uint32_t decode(const int8_t *box, const int8_t *score, face_box *out)
{
    face_box found[FACE_MAX * 2];
    unsigned count = 0;
    int base = 0;
    const int threshold = static_cast<int>(std::ceil(0.35f / FACE_SCORE_SCALE)) + FACE_SCORE_ZP;
    for (int stride : {8, 16, 32})
    {
        const int cells = FACE_INPUT_SIZE / stride;
        for (int a = base; a < base + cells * cells; ++a)
        {
            if (score[a] < threshold)
            {
                continue;
            }
            const int cell = a - base;
            const float cx = cell % cells + 0.5f, cy = cell / cells + 0.5f;
            const int8_t *b = box + a * 4;
            face_box d = {(cx - (b[0] - FACE_BOX_ZP) * FACE_BOX_SCALE) * stride,
                          (cy - (b[1] - FACE_BOX_ZP) * FACE_BOX_SCALE) * stride,
                          (cx + (b[2] - FACE_BOX_ZP) * FACE_BOX_SCALE) * stride,
                          (cy + (b[3] - FACE_BOX_ZP) * FACE_BOX_SCALE) * stride,
                          (score[a] - FACE_SCORE_ZP) * FACE_SCORE_SCALE};
            if (!std::isfinite(d.score) || d.x2 <= d.x1 || d.y2 <= d.y1)
            {
                continue;
            }
            if (count < ARRAY_SIZE(found))
            {
                found[count++] = d;
            }
            else
            {
                unsigned weakest = 0;
                for (unsigned k = 1; k < count; ++k)
                {
                    if (found[k].score < found[weakest].score)
                    {
                        weakest = k;
                    }
                }
                if (d.score > found[weakest].score)
                {
                    found[weakest] = d;
                }
            }
        }
        base += cells * cells;
    }
    std::sort(found, found + count, [](const face_box &a, const face_box &b) { return a.score > b.score; });
    uint32_t kept = 0;
    for (unsigned i = 0; i < count && kept < FACE_MAX; ++i)
    {
        bool duplicate = false;
        for (unsigned k = 0; k < kept; ++k)
        {
            duplicate |= iou(found[i], out[k]) > 0.70f;
        }
        if (!duplicate)
        {
            out[kept++] = found[i];
        }
    }
    return kept;
}
} // namespace
extern "C" int32_t face_detector_init(void)
{
    if (!device_is_ready(DEVICE_DT_GET(DT_NODELABEL(ethosu1))))
    {
        printk("FAIL: U85 device is not ready\n");
        return -ENODEV;
    }
    et::runtime_init();
    std::memset(method_pool, 0, sizeof(method_pool));
    std::memset(planned_pool, 0, sizeof(planned_pool));
    std::memset(temp_pool, 0, sizeof(temp_pool));
    auto loaded = et::Program::load(&loader);
    if (!loaded.ok())
    {
        return static_cast<int>(loaded.error());
    }
    program = new (program_storage) et::Program(std::move(*loaded));
    auto meta = program->method_meta("detect");
    if (!meta.ok() || !meta->uses_backend("EthosUBackend") || meta->num_inputs() != 1 || meta->num_outputs() != 2 ||
        meta->num_memory_planned_buffers() > 1)
    {
        return -EINVAL;
    }
    if (meta->num_memory_planned_buffers())
    {
        auto size = meta->memory_planned_buffer_size(0);
        if (!size.ok() || *size > sizeof(planned_pool))
        {
            return -ENOMEM;
        }
    }
    auto loaded_method = program->load_method("detect", &memory);
    if (!loaded_method.ok())
    {
        return static_cast<int>(loaded_method.error());
    }
    method = new (method_storage) et::Method(std::move(*loaded_method));
    for (unsigned v = 0; v < 256; ++v)
    {
        int q = static_cast<int>(std::lround((v / 255.0f) / FACE_INPUT_SCALE)) + FACE_INPUT_ZP;
        lut[v] = static_cast<int8_t>(std::clamp(q, -128, 127));
    }
    return static_cast<int32_t>(method->set_input(aten::Tensor(&input_impl), 0));
}

extern "C" int32_t face_detector_run(const uint8_t *rgb, face_result *out)
{
    if (!method || !rgb || !out)
    {
        return -EINVAL;
    }
#ifdef CONFIG_TIMER_HAS_64BIT_CYCLE_COUNTER
    const uint64_t quantize_start = k_cycle_get_64();
#else
    const uint32_t quantize_start = k_cycle_get_32();
#endif
    for (size_t i = 0; i < sizeof(input); ++i)
    {
        input[i] = lut[rgb[i]];
    }
    const uint32_t before = app_npu_completed();
    const auto error = method->execute();
    const uint32_t after = app_npu_completed();
    if (error != et::Error::Ok)
    {
        return static_cast<int32_t>(error);
    }
    if (after == before)
    {
        return -EIO;
    }
    auto bv = method->get_output(0), sv = method->get_output(1);
    if (!bv.isTensor() || !sv.isTensor())
    {
        return -EINVAL;
    }
    auto b = bv.toTensor(), s = sv.toTensor();
    if (b.scalar_type() != aten::ScalarType::Char || s.scalar_type() != aten::ScalarType::Char ||
        b.numel() != FACE_ANCHORS * 4 || s.numel() != FACE_ANCHORS * 1)
    {
        return -EINVAL;
    }
    out->count = decode(b.const_data_ptr<int8_t>(), s.const_data_ptr<int8_t>(), out->boxes);
#ifdef CONFIG_TIMER_HAS_64BIT_CYCLE_COUNTER
    out->elapsed_us = static_cast<uint32_t>(k_cyc_to_us_floor64(k_cycle_get_64() - quantize_start));
#else
    const uint32_t elapsed_cycles = k_cycle_get_32() - quantize_start;
    out->elapsed_us = k_cyc_to_us_floor32(elapsed_cycles);
#endif
    return 0;
}
extern "C" int face_detector_selftest(void)
{
    face_result result{};
    int ret = face_detector_run(fixture, &result);
    if (ret)
    {
        return ret;
    }
    face_box reference{
        face_reference_box[0], face_reference_box[1], face_reference_box[2], face_reference_box[3], 1.0f};
    float best = 0;
    for (unsigned i = 0; i < result.count; ++i)
    {
        best = std::max(best, iou(reference, result.boxes[i]));
    }
    printk("face fixture: faces=%u IoU=%.3f U85 completions=%u %s\n",
           result.count,
           static_cast<double>(best),
           app_npu_completed(),
           best >= 0.5f ? "PASS" : "FAIL");
    return best >= 0.5f ? 0 : -EIO;
}
