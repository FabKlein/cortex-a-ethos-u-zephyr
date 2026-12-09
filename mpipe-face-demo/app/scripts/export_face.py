#!/usr/bin/env python3
# Copyright 2026 Arm Limited and/or its affiliates.
# SPDX-License-Identifier: Apache-2.0
"""Export pinned YOLO26n face weights for matching ExecuTorch / Alif U85."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import struct
import sys
import urllib.request

from check_executorch_source import source_identity

ROOT = Path(__file__).resolve().parents[1]
REVISION = "1.0.0"
WEIGHTS_SHA256 = "c6a5405127a2e351292315a6a8084ea3e790dbec25b9d16a8e80d1e3f866efe1"


def sha256(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def scratch_bytes(data):
    """Read the pinned backend's 32-byte Vela block headers, not byte guesses."""
    offset = 0
    scratch = None
    while offset < len(data):
        name, size = struct.unpack_from("<16sI", data, offset)
        if name.rstrip(b"\0") == b"scratch_size":
            scratch = struct.unpack_from("<I", data, offset + 32)[0]
        offset += 32 + ((size + 15) & ~15)
    if scratch is None or offset != len(data):
        raise ValueError("Unexpected Vela stream; cannot size SRAM safely")
    return scratch


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output", type=Path)
    parser.add_argument("--profile", choices=("alif", "fvp"), default="alif")
    parser.add_argument("--executorch-source", type=Path,
                        default=Path(os.environ.get("EXECUTORCH_SOURCE", ROOT.parent / "modules/lib/executorch")))
    args = parser.parse_args()
    source = ROOT / "models/face"
    if args.profile == "fvp":
        ini = ROOT.parent / "platforms/fvp-common/vela.ini"
        system_config, memory_mode = "Corstone1000_FVP", "Sram_Only"
        default_output = source / "generated-fvp"
    else:
        ini = ROOT / "config/ensemble_vela.ini"
        system_config, memory_mode = "Ethos_U85_SRAM_MRAM", "Shared_Sram"
        default_output = source / "generated"
    if args.output is None:
        args.output = default_output
    weights = source / "yolo26n-face.pt"
    if not weights.exists():
        import certifi
        import ssl
        url = f"https://github.com/akanametov/yolo-face/releases/download/{REVISION}/{weights.name}"
        with urllib.request.urlopen(url, context=ssl.create_default_context(cafile=certifi.where())) as response:
            weights.write_bytes(response.read())
    if sha256(weights) != WEIGHTS_SHA256:
        raise ValueError("Face weights do not match the pinned release")
    os.environ["YOLO_IMGSZ"] = "416"
    os.environ.setdefault("YOLO_CONFIG_DIR", str(ROOT / ".cache/ultralytics"))
    Path(os.environ["YOLO_CONFIG_DIR"]).mkdir(parents=True, exist_ok=True)
    sys.path.insert(0, str(source))
    # An editable package in a cached environment may point at an older tree.
    # Resolve Python export code from the same source used by the firmware.
    et_source = args.executorch_source.resolve()
    sys.path.insert(0, str(et_source / "src"))

    import numpy as np
    import torch
    from calibration import get_method, decode
    from executorch.backends.arm.ethosu import EthosUCompileSpec, EthosUPartitioner
    from executorch.backends.arm.quantizer import EthosUQuantizer, get_symmetric_quantization_config
    from executorch.exir import EdgeCompileConfig, ExecutorchBackendConfig, to_edge_transform_and_lower
    from executorch.exir.lowered_backend_module import get_lowered_submodules
    from executorch.exir.passes import MemoryPlanningPass
    from executorch.exir.passes.quantize_io_pass import quantize_input, quantize_output
    from torchao.quantization.pt2e.quantize_pt2e import convert_pt2e, prepare_pt2e
    import executorch.exir
    if not Path(executorch.exir.__file__).resolve().is_relative_to(et_source):
        raise ValueError("Install the matching ExecuTorch source before exporting")
    et_identity = source_identity(et_source)

    torch.set_num_threads(4)
    spec = EthosUCompileSpec("ethos-u85-256", config_ini=str(ini),
                            system_config=system_config, memory_mode=memory_mode)
    print(f"Target: U85-256, {ini}, {system_config}, {memory_mode}", flush=True)
    method = get_method(weights)
    # Keep input shape checks in a pre-hook so Arm PT2E sees no guard submodule.
    graph = torch.export.export(method.module, method.example).module(check_guards=False)
    quantizer = EthosUQuantizer(spec).set_global(get_symmetric_quantization_config(is_per_channel=True))
    prepared = prepare_pt2e(graph, quantizer)
    with torch.no_grad():
        for i, sample in enumerate(method.samples):
            prepared(*sample)
            if i % 16 == 0:
                print(f"Calibrated {i + 1}/{len(method.samples)}", flush=True)
    quantized = convert_pt2e(prepared)
    fixture = None
    with torch.no_grad():
        for fixture_index, sample in enumerate(method.samples):
            ref_box, ref_score = quantized(*sample)
            reference = decode(ref_box[0].numpy(), ref_score[0].numpy(), 0.50, 416)
            if len(reference):
                fixture = sample[0]
                break
    if fixture is None:
        raise ValueError("No calibrated fixture has a confident reference face")
    reference = reference[np.argsort(-reference[:, 4])][:16]
    program = torch.export.export(quantized, method.example)
    edge = to_edge_transform_and_lower({"detect": program}, partitioner=[EthosUPartitioner(spec)],
                                      compile_config=EdgeCompileConfig(_check_ir_validity=False))
    lowered = get_lowered_submodules(edge.exported_program("detect").graph_module)
    if len(lowered) != 1 or lowered[0][1].backend_id != "EthosUBackend":
        raise ValueError("Expected one full U85 partition")
    scratch = scratch_bytes(lowered[0][1].processed_bytes)
    ep = edge.exported_program("detect")
    shapes = [list(node.meta["val"].shape) for node in ep.graph.output_node().args[0]]
    if shapes != [[1, 3549, 4], [1, 3549, 1]]:
        raise ValueError(f"Unexpected face head shapes: {shapes}")
    qp_in = quantize_input(ep, 0)
    qp_out = [quantize_output(ep, i) for i in range(2)]
    if any(q[-1] != torch.int8 for q in [qp_in] + qp_out):
        raise ValueError("Expected signed int8 I/O")
    pte = edge.to_executorch(ExecutorchBackendConfig(extract_delegate_segments=False,
                           memory_planning_pass=MemoryPlanningPass(alloc_graph_input=False)))
    plan = pte.executorch_program.execution_plan[0]
    if plan.operators or len(plan.delegates) != 1:
        raise ValueError(f"CPU fallback operators are not supported by this port: {plan.operators}")
    planned = plan.non_const_buffer_sizes[1:]
    if len(planned) > 1:
        raise ValueError("Expected at most one planned buffer")
    if source_identity(et_source) != et_identity:
        raise ValueError("ExecuTorch source changed during export; rerun the exporter")
    args.output.mkdir(parents=True, exist_ok=True)
    pte_path = args.output / "face_u85_256.pte"
    pte_path.write_bytes(pte.buffer)
    metadata = {"upstream_revision": REVISION, "weights_sha256": WEIGHTS_SHA256,
                "pte_sha256": sha256(pte_path), "ini_sha256": sha256(ini),
                "target": "ethos-u85-256", "system_config": system_config, "memory_mode": memory_mode,
                "input_shape": list(method.example[0].shape), "output_shapes": shapes,
                "input_scale": float(qp_in[0]), "input_zero_point": int(qp_in[1]),
                "output_scales": [float(q[0]) for q in qp_out], "output_zero_points": [int(q[1]) for q in qp_out],
                "scratch_bytes": scratch, "planned_bytes": sum(planned), "reference": reference.tolist(),
                "torch_version": torch.__version__, "calibration_images": len(method.samples),
                "fixture_index": fixture_index, **et_identity}
    header = ["// Generated by scripts/export_face.py; do not edit.", "#pragma once",
              "#define FACE_INPUT_SIZE 416", "#define FACE_ANCHORS 3549",
              f"#define FACE_SCRATCH_BYTES {scratch + 64}", f"#define FACE_PLANNED_BYTES {max(sum(planned), 64)}"]
    for name, q in [("INPUT", qp_in), ("BOX", qp_out[0]), ("SCORE", qp_out[1])]:
        header += [f"#define FACE_{name}_SCALE {float(q[0]):.12e}f", f"#define FACE_{name}_ZP {int(q[1])}"]
    (args.output / "face_model.h").write_text("\n".join(header) + "\n")
    rgb = np.clip(np.rint(fixture[0].numpy() * 255), 0, 255).astype(np.uint8)
    (args.output / "fixture.rgb").write_bytes(rgb.tobytes())
    best = reference[0]
    (args.output / "face_fixture.h").write_text(
        "// Generated reference from the calibrated host model.\n#pragma once\n"
        + "static const float face_reference_box[] = {" + ", ".join(f"{v:.8e}f" for v in best[:4]) + "};\n")
    metadata["artifact_sha256"] = {
        name: sha256(args.output / name)
        for name in ("face_model.h", "face_fixture.h", "fixture.rgb")
    }
    # Publish metadata last so an incomplete export cannot validate.
    (args.output / "metadata.json").write_text(json.dumps(metadata, indent=2) + "\n")
    print(json.dumps(metadata, indent=2), flush=True)


if __name__ == "__main__":
    main()
